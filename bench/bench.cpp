// Load generator: C client threads, each with its own connection, send a mix of GET/SET.
// Reports throughput (ops/sec) and latency percentiles. Usage:
//   ./kvbench [--port 6380] [--clients 8] [--ops 20000] [--read-ratio 0.8] [--pipeline 1]
// --pipeline P sends P commands per round trip (like Redis pipelining).
#include <arpa/inet.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <random>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
    int port = 6380, clients = 8, ops = 20000, pipeline = 1, keys = 10000;
    double read_ratio = 0.8;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string a = argv[i], v = argv[i + 1];
        if (a == "--port") port = std::stoi(v);
        else if (a == "--clients") clients = std::stoi(v);
        else if (a == "--ops") ops = std::stoi(v);
        else if (a == "--read-ratio") read_ratio = std::stod(v);
        else if (a == "--pipeline") pipeline = std::stoi(v);
        else if (a == "--keys") keys = std::stoi(v);
    }

    std::vector<double> all_lat;   // microseconds per round trip
    std::mutex lat_mu;
    std::vector<std::thread> threads;
    auto t0 = Clock::now();

    for (int c = 0; c < clients; ++c) {
        threads.emplace_back([&, c] {
            int fd = socket(AF_INET, SOCK_STREAM, 0);
            int yes = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(port);
            inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
            if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                std::perror("connect");
                return;
            }
            std::mt19937 rng(c);
            std::uniform_int_distribution<int> key(0, keys - 1);
            std::uniform_real_distribution<double> coin(0, 1);
            std::vector<double> lat;
            lat.reserve(ops / pipeline + 1);
            std::string req, resp;
            char buf[65536];

            for (int done = 0; done < ops; done += pipeline) {
                req.clear();
                for (int p = 0; p < pipeline; ++p) {
                    std::string k = "key:" + std::to_string(key(rng));
                    req += coin(rng) < read_ratio ? "GET " + k + "\n" : "SET " + k + " value-" + k + "\n";
                }
                auto s = Clock::now();
                send(fd, req.data(), req.size(), 0);
                int lines = 0;
                resp.clear();
                while (lines < pipeline) {
                    ssize_t n = recv(fd, buf, sizeof buf, 0);
                    if (n <= 0) return;
                    lines += std::count(buf, buf + n, '\n');
                }
                lat.push_back(std::chrono::duration<double, std::micro>(Clock::now() - s).count());
            }
            close(fd);
            std::lock_guard<std::mutex> l(lat_mu);
            all_lat.insert(all_lat.end(), lat.begin(), lat.end());
        });
    }
    for (auto& t : threads) t.join();
    double secs = std::chrono::duration<double>(Clock::now() - t0).count();

    std::sort(all_lat.begin(), all_lat.end());
    auto pct = [&](double p) { return all_lat.empty() ? 0 : all_lat[size_t(p * (all_lat.size() - 1))]; };
    long total = static_cast<long>(clients) * ops;
    std::printf("clients=%d ops/client=%d read_ratio=%.2f pipeline=%d\n", clients, ops, read_ratio, pipeline);
    std::printf("throughput: %.0f ops/sec  (%ld ops in %.2fs)\n", total / secs, total, secs);
    std::printf("latency per round trip (us): p50=%.1f  p99=%.1f  max=%.1f\n", pct(0.50), pct(0.99),
                all_lat.empty() ? 0 : all_lat.back());
}
