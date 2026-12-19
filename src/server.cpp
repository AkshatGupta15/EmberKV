#include "server.hpp"
#include "commands.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {
// send() may write only part of the data, so keep going until all of it is sent.
bool sendAll(int fd, const std::string& text) {
    size_t sent = 0;
    while (sent < text.size()) {
        ssize_t n = send(fd, text.data() + sent, text.size() - sent, 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}
}  // namespace

int Server::start(int port) {
    listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) throw std::runtime_error("socket() failed");

    // Lets us restart the server right away on the same port.
    int yes = 1;
    setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 127.0.0.1: only this machine can connect

    if (bind(listenFd_, (sockaddr*)&addr, sizeof(addr)) < 0) throw std::runtime_error("bind() failed: is the port in use?");
    if (listen(listenFd_, 64) < 0) throw std::runtime_error("listen() failed");

    socklen_t len = sizeof(addr);
    getsockname(listenFd_, (sockaddr*)&addr, &len);  // find out which port we got
    running_ = true;
    return ntohs(addr.sin_port);
}

void Server::run() {
    while (running_) {
        // Wait at most 200 ms for a new client, so we notice stop() quickly.
        pollfd p{listenFd_, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0) continue;

        int fd = accept(listenFd_, nullptr, nullptr);
        if (fd < 0) continue;

        std::lock_guard<std::mutex> guard(clientsLock_);
        clientFds_.insert(fd);
        std::thread([this, fd] { handleClient(fd); }).detach();
    }

    // Shutting down: shutdown() makes each client thread's recv() return 0,
    // so the threads finish. Then wait until they have all removed themselves.
    {
        std::lock_guard<std::mutex> guard(clientsLock_);
        for (int fd : clientFds_) shutdown(fd, SHUT_RDWR);
    }
    while (true) {
        {
            std::lock_guard<std::mutex> guard(clientsLock_);
            if (clientFds_.empty()) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    close(listenFd_);
    listenFd_ = -1;
}

void Server::stop() { running_ = false; }

void Server::handleClient(int fd) {
    std::string buffer;
    char chunk[1024];
    bool done = false;

    while (!done) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) break;  // client disconnected (or server is shutting down)
        buffer.append(chunk, (size_t)n);

        // TCP is a stream: one recv() can hold half a line or several lines.
        size_t newline;
        while ((newline = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, newline);
            buffer.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();  // telnet sends \r\n

            if (toUpper(line) == "QUIT") {
                sendAll(fd, "BYE\n");
                done = true;
                break;
            }
            if (!sendAll(fd, handleCommand(store_, line) + "\n")) {
                done = true;
                break;
            }
        }
        if (buffer.size() > 1024 * 1024) break;  // a 1 MB line with no newline: give up on this client
    }

    std::lock_guard<std::mutex> guard(clientsLock_);
    close(fd);
    clientFds_.erase(fd);
}
