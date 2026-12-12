#include "server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

#include "protocol.hpp"

namespace kv {

Server::Server(Store& store, uint16_t port, size_t threads)
    : store_(store), port_(port), pool_(threads) {
    listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) throw std::runtime_error("socket() failed");
    int yes = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);  // quick restarts

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port_);
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0)
        throw std::runtime_error("bind() failed on port " + std::to_string(port_));
    if (listen(listen_fd_, 512) < 0) throw std::runtime_error("listen() failed");

    if (port_ == 0) {  // port 0 = let the OS pick (used by tests)
        socklen_t len = sizeof addr;
        getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
    }
}

void Server::run() {
    running_ = true;
    while (running_) {
        int fd = accept(listen_fd_, nullptr, nullptr);
        if (fd < 0) {
            if (!running_) break;
            continue;
        }
        int yes = 1;
        // Disable Nagle's algorithm: send small replies immediately instead of batching.
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
        pool_.submit([this, fd] { serve_client(fd); });
    }
}

void Server::stop() {
    running_ = false;
    shutdown(listen_fd_, SHUT_RDWR);   // unblocks accept()
    close(listen_fd_);
}

void Server::serve_client(int fd) {
    // TCP is a byte stream, not messages: one recv() may hold half a command or
    // several commands. Buffer bytes and cut on '\n'.
    std::string buf, out;
    char chunk[4096];
    for (;;) {
        ssize_t n = recv(fd, chunk, sizeof chunk, 0);
        if (n <= 0) break;   // 0 = client closed, <0 = error
        buf.append(chunk, n);
        size_t start = 0, nl;
        out.clear();
        while ((nl = buf.find('\n', start)) != std::string::npos) {
            out += handle_command(store_, buf.substr(start, nl - start));
            out += '\n';
            start = nl + 1;
        }
        buf.erase(0, start);
        // Reply to every complete command in one send() (supports pipelining).
        size_t sent = 0;
        while (sent < out.size()) {
            ssize_t m = send(fd, out.data() + sent, out.size() - sent, MSG_NOSIGNAL);
            if (m <= 0) { close(fd); return; }
            sent += m;
        }
    }
    close(fd);
}

}  // namespace kv
