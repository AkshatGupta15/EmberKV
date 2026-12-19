#pragma once
// A TCP server. Each client gets its own thread. The client sends one command
// per line and gets one reply line back.
#include "store.hpp"

#include <atomic>
#include <mutex>
#include <set>

class Server {
public:
    explicit Server(Store& store) : store_(store) {}

    int start(int port);  // opens the socket; returns the real port (pass 0 to let the OS pick one)
    void run();           // accepts clients until stop() is called, then waits for them to finish
    void stop();          // safe to call from another thread or a signal handler

private:
    void handleClient(int fd);

    Store& store_;
    int listenFd_ = -1;
    std::atomic<bool> running_{false};

    std::mutex clientsLock_;
    std::set<int> clientFds_;  // sockets of connected clients, so stop() can close them
};
