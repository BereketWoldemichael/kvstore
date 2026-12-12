#pragma once

#include <atomic>
#include <cstdint>

#include "store.hpp"
#include "thread_pool.hpp"

namespace kv {

// Blocking TCP server. The main thread accept()s connections and hands each one to the
// thread pool; a worker owns that connection until the client disconnects.
// Limit: at most `threads` clients are served at once (others wait in the queue).
// See docs/WALKTHROUGH.md for how an epoll event loop would remove that limit.
class Server {
public:
    Server(Store& store, uint16_t port, size_t threads);
    void run();      // blocks until stop()
    void stop();
    uint16_t port() const { return port_; }

private:
    void serve_client(int fd);

    Store& store_;
    uint16_t port_;
    int listen_fd_ = -1;
    ThreadPool pool_;
    std::atomic<bool> running_{false};
};

}  // namespace kv
