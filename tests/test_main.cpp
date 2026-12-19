// Minimal test runner (no external framework): each TEST registers a function;
// CHECK records a failure with file:line instead of aborting.
#include <arpa/inet.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../src/protocol.hpp"
#include "../src/server.hpp"
#include "../src/store.hpp"

static std::vector<std::pair<std::string, std::function<void()>>> g_tests;
static int g_failures = 0;
#define TEST(name) \
    static void name(); \
    static bool name##_reg = (g_tests.push_back({#name, name}), true); \
    static void name()
#define CHECK(cond) \
    do { if (!(cond)) { ++g_failures; std::cerr << "  FAIL " << __FILE__ << ":" << __LINE__ << "  " #cond "\n"; } } while (0)

static std::string tmp_wal(const std::string& tag) {
    std::string p = "/tmp/kvtest_" + tag + "_" + std::to_string(getpid()) + ".wal";
    std::remove(p.c_str());
    return p;
}

TEST(set_get_del) {
    kv::Store s;
    s.set("a", "1");
    CHECK(s.get("a") == "1");
    s.set("a", "2");
    CHECK(s.get("a") == "2");
    CHECK(s.del("a"));
    CHECK(!s.get("a"));
    CHECK(!s.del("a"));
}

TEST(wal_survives_restart) {
    auto p = tmp_wal("restart");
    {
        kv::Store s(p);
        s.set("user:1", "bereket");
        s.set("user:2", "temp");
        s.del("user:2");
        s.set("song", "value with spaces");
    }  // destructor closes the file, like a process exiting
    kv::Store s(p);
    CHECK(s.get("user:1") == "bereket");
    CHECK(!s.get("user:2"));
    CHECK(s.get("song") == "value with spaces");
    CHECK(s.size() == 2);
}

TEST(truncated_wal_record_is_ignored) {
    auto p = tmp_wal("trunc");
    { kv::Store s(p); s.set("good", "yes"); }
    { std::ofstream f(p, std::ios::binary | std::ios::app); f.write("S\x05\0\0", 4); }  // half a record
    kv::Store s(p);
    CHECK(s.get("good") == "yes");
    CHECK(s.size() == 1);
}

TEST(writes_after_torn_record_survive_restart) {
    // Regression: new records used to be appended after the torn bytes, so the next
    // replay stopped at the garbage and lost them.
    auto p = tmp_wal("torn_then_write");
    { kv::Store s(p); s.set("a", "1"); }
    { std::ofstream f(p, std::ios::binary | std::ios::app); f.write("S\x05\0\0", 4); }  // torn header
    { kv::Store s(p); s.set("c", "3"); }
    kv::Store s(p);
    CHECK(s.get("a") == "1");
    CHECK(s.get("c") == "3");
    CHECK(s.size() == 2);
}

TEST(garbage_lengths_in_torn_header_do_not_allocate) {
    auto p = tmp_wal("garbage_len");
    { kv::Store s(p); s.set("a", "1"); }
    { std::ofstream f(p, std::ios::binary | std::ios::app); f.write("S\xff\xff\xff\xff\xff\xff\xff\xff", 9); }
    kv::Store s(p);  // would try to allocate ~8 GB without the length check
    CHECK(s.get("a") == "1");
    CHECK(s.size() == 1);
}

TEST(compaction_shrinks_log_and_keeps_data) {
    auto p = tmp_wal("compact");
    {
        kv::Store s(p);
        for (int i = 0; i < 1000; ++i) s.set("k", std::to_string(i));  // 1000 records, 1 live key
        s.set("other", "x");
        CHECK(s.compact() == 2);
    }
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    CHECK(f.tellg() < 100);
    kv::Store s(p);
    CHECK(s.get("k") == "999");
    CHECK(s.get("other") == "x");
}

TEST(concurrent_writers_no_lost_updates) {
    kv::Store s;
    const int T = 8, N = 5000;
    std::vector<std::thread> ts;
    for (int t = 0; t < T; ++t)
        ts.emplace_back([&, t] {
            for (int i = 0; i < N; ++i) {
                s.set("t" + std::to_string(t) + ":" + std::to_string(i), "v");
                s.get("t0:0");
            }
        });
    for (auto& t : ts) t.join();
    CHECK(s.size() == static_cast<size_t>(T * N));
}

TEST(protocol_commands) {
    kv::Store s;
    CHECK(kv::handle_command(s, "PING") == "+PONG");
    CHECK(kv::handle_command(s, "set name Bereket Woldemichael") == "+OK");
    CHECK(kv::handle_command(s, "GET name") == "$Bereket Woldemichael");
    CHECK(kv::handle_command(s, "GET nope") == "NIL");
    CHECK(kv::handle_command(s, "SIZE") == ":1");
    CHECK(kv::handle_command(s, "DEL name\r") == ":1");
    CHECK(kv::handle_command(s, "DEL name") == ":0");
    CHECK(kv::handle_command(s, "SET onlykey") == "-ERR missing value");
    CHECK(kv::handle_command(s, "GET") == "-ERR missing key");
    CHECK(kv::handle_command(s, "FLY") == "-ERR unknown command 'FLY'");
}

TEST(server_roundtrip_with_pipelining) {
    kv::Store s;
    kv::Server server(s, 0, 4);
    std::thread t([&] { server.run(); });

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(server.port());
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    CHECK(connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);

    // three commands in one write: the server must split them correctly
    std::string req = "SET x 42\nGET x\nPING\n";
    send(fd, req.data(), req.size(), 0);
    std::string got;
    char buf[256];
    while (std::count(got.begin(), got.end(), '\n') < 3) {
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        got.append(buf, n);
    }
    CHECK(got == "+OK\n$42\n+PONG\n");
    close(fd);
    server.stop();
    t.join();
}

int main() {
    for (auto& [name, fn] : g_tests) {
        int before = g_failures;
        fn();
        std::cout << (g_failures == before ? "PASS  " : "FAIL  ") << name << "\n";
    }
    std::cout << (g_failures ? "\nFAILED\n" : "\nall tests passed\n");
    return g_failures ? 1 : 0;
}
