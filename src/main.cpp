// emberkv-server: runs the store behind a TCP port.
//   ./build/emberkv-server --port 7379 --policy lfu --log data.log
// Then connect with:  nc localhost 7379
#include "server.hpp"

#include <csignal>
#include <iostream>
#include <string>

Server* g_server = nullptr;

void onCtrlC(int) {
    if (g_server) g_server->stop();
}

int main(int argc, char** argv) {
    Config config;
    int port = 7379;

    for (int i = 1; i + 1 < argc; i += 2) {
        std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--port") port = std::stoi(value);
        else if (flag == "--shards") config.shards = std::stoi(value);
        else if (flag == "--max-keys") config.maxKeysPerShard = std::stoi(value);
        else if (flag == "--policy") config.policy = value;
        else if (flag == "--log") config.logFile = value;
        else {
            std::cout << "usage: emberkv-server [--port P] [--shards N] [--max-keys N] [--policy lru|lfu] [--log FILE]\n";
            return 1;
        }
    }

    try {
        Store store(config);
        Server server(store);
        int realPort = server.start(port);

        g_server = &server;
        std::signal(SIGINT, onCtrlC);
        std::signal(SIGTERM, onCtrlC);
        // Writing to a client that already disconnected raises SIGPIPE, which
        // would kill the whole server. Ignore it; send() then just returns an error.
        std::signal(SIGPIPE, SIG_IGN);

        std::cout << "EmberKV listening on 127.0.0.1:" << realPort << " (" << config.policy << ", "
                  << config.shards << " shards, " << store.size() << " keys loaded)" << std::endl;
        server.run();
        std::cout << "bye" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
