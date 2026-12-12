#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include "server.hpp"
#include "store.hpp"

namespace {
kv::Server* g_server = nullptr;
void on_signal(int) {
    if (g_server) g_server->stop();
}
}  // namespace

int main(int argc, char** argv) {
    uint16_t port = 6380;
    size_t threads = std::max(4u, std::thread::hardware_concurrency() * 2);
    std::string wal = "kvstore.wal";
    bool sync = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto val = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--port") port = static_cast<uint16_t>(std::stoi(val()));
        else if (a == "--threads") threads = std::stoul(val());
        else if (a == "--wal") wal = val();
        else if (a == "--no-wal") wal = "";
        else if (a == "--sync") sync = true;
        else {
            std::cerr << "usage: kvstore [--port N] [--threads N] [--wal FILE | --no-wal] [--sync]\n";
            return 1;
        }
    }

    kv::Store store(wal, sync);
    kv::Server server(store, port, threads);
    g_server = &server;
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::cout << "kvstore listening on :" << server.port() << " with " << threads
              << " threads, " << store.size() << " keys loaded"
              << (wal.empty() ? " (no WAL)" : " (WAL: " + wal + ")") << std::endl;
    server.run();
    std::cout << "shutting down" << std::endl;
}
