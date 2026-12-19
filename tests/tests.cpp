// All tests in one file. No test framework: each test is a function, and
// CHECK prints the line number when something is wrong.
#include "commands.hpp"
#include "server.hpp"
#include "store.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

int failures = 0;
#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            failures++;                                                           \
            std::cout << "  FAILED at line " << __LINE__ << ": " #condition "\n"; \
        }                                                                         \
    } while (0)

// A small, single-shard store so eviction is easy to predict.
Config smallConfig(int maxKeys = 100, const std::string& policy = "lru") {
    Config c;
    c.shards = 1;
    c.maxKeysPerShard = maxKeys;
    c.policy = policy;
    c.cleanerThread = false;
    return c;
}

std::string freshLogFile() {
    std::string path = (std::filesystem::temp_directory_path() / "emberkv_test.log").string();
    std::filesystem::remove(path);
    return path;
}

bool has(Store& s, const std::string& key) {
    std::string v;
    return s.get(key, v);
}

void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// ---------- eviction policies ----------

void test_lru_evicts_least_recently_used() {
    LruPolicy p;
    p.keyAdded("a");
    p.keyAdded("b");
    p.keyAdded("c");
    p.keyUsed("a");  // order of use is now b, c, a
    CHECK(p.pickVictim() == "b");
    p.keyRemoved("b");
    CHECK(p.pickVictim() == "c");
}

void test_lfu_evicts_least_frequently_used() {
    LfuPolicy p;
    p.keyAdded("a");
    p.keyAdded("b");
    p.keyUsed("a");
    p.keyUsed("a");  // a used 3 times, b once
    CHECK(p.pickVictim() == "b");
    p.keyRemoved("b");
    CHECK(p.pickVictim() == "a");
    p.keyRemoved("a");
    CHECK(p.pickVictim() == "");
}

void test_lfu_tie_goes_to_oldest() {
    LfuPolicy p;
    p.keyAdded("old");
    p.keyAdded("new");  // both used once
    CHECK(p.pickVictim() == "old");
}

// ---------- store ----------

void test_set_get_del() {
    Store s(smallConfig());
    std::string v;
    s.set("name", "Ada");
    CHECK(s.get("name", v) && v == "Ada");
    s.set("name", "Grace");
    CHECK(s.get("name", v) && v == "Grace");
    CHECK(s.del("name"));
    CHECK(!s.del("name"));
    CHECK(!s.get("name", v));
}

void test_store_evicts_when_full() {
    Store s(smallConfig(2));
    s.set("a", "1");
    s.set("b", "2");
    std::string v;
    s.get("a", v);   // a was used more recently than b
    s.set("c", "3");  // full: b must go
    CHECK(has(s, "a"));
    CHECK(!has(s, "b"));
    CHECK(has(s, "c"));
    CHECK(s.evictions == 1);
}

void test_keys_expire() {
    Store s(smallConfig());
    s.set("temp", "x", 50);
    s.set("forever", "y");
    CHECK(s.ttl("temp") > 0);
    CHECK(s.ttl("forever") == -1);
    CHECK(s.ttl("missing") == -2);
    sleepMs(80);
    CHECK(!has(s, "temp"));
    CHECK(s.ttl("temp") == -2);
}

void test_expire_with_zero_or_negative_deletes() {
    Store s(smallConfig());
    s.set("a", "1");
    s.set("b", "2", 60000);
    CHECK(s.expire("a", 0));
    CHECK(s.expire("b", -5000));
    CHECK(!has(s, "a"));
    CHECK(!has(s, "b"));
}

void test_cleaner_thread_removes_expired_keys() {
    Config c = smallConfig();
    c.cleanerThread = true;
    Store s(c);
    for (int i = 0; i < 10; i++) s.set("k" + std::to_string(i), "v", 30);
    sleepMs(300);  // nobody reads the keys, so only the cleaner can remove them
    CHECK(s.size() == 0);
}

void test_many_threads_at_once() {
    Config c;
    c.cleanerThread = false;
    Store s(c);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; t++) {
        threads.emplace_back([&s, t] {
            std::string v;
            for (int i = 0; i < 2000; i++) {
                std::string key = "t" + std::to_string(t) + ":" + std::to_string(i);
                s.set(key, "v");
                s.get(key, v);
            }
        });
    }
    for (auto& t : threads) t.join();
    CHECK(s.size() == 8 * 2000);
}

// ---------- log and recovery ----------

void test_log_restores_data_after_restart() {
    Config c = smallConfig();
    c.logFile = freshLogFile();
    {
        Store s(c);
        s.set("a", "hello world");
        s.set("b", "2");
        s.set("gone", "3");
        s.del("gone");
        s.set("empty", "");
    }  // the store is destroyed here, like a server stopping
    Store s(c);
    std::string v;
    CHECK(s.get("a", v) && v == "hello world");
    CHECK(s.get("b", v) && v == "2");
    CHECK(s.get("empty", v) && v.empty());
    CHECK(!has(s, "gone"));
    CHECK(s.size() == 3);
}

void test_recovery_after_eviction_keeps_same_keys() {
    Config c = smallConfig(2);
    c.logFile = freshLogFile();
    {
        Store s(c);
        s.set("a", "1");
        s.set("b", "2");
        std::string v;
        s.get("a", v);
        s.set("c", "3");  // evicts b
    }
    Store s(c);
    CHECK(has(s, "a"));
    CHECK(!has(s, "b"));
    CHECK(has(s, "c"));
}

void test_half_written_line_is_skipped() {
    Config c = smallConfig();
    c.logFile = freshLogFile();
    {
        Store s(c);
        s.set("good", "1");
    }
    {
        std::ofstream f(c.logFile, std::ios::app);
        f << "SET broken 0 half-writ";  // no '\n': like a crash in the middle of a write
    }
    {
        Store s(c);
        CHECK(has(s, "good"));
        CHECK(!has(s, "broken"));
        s.set("after", "2");  // must start on a fresh line, not glued to the broken one
    }
    Store s(c);
    CHECK(has(s, "after"));
    CHECK(!has(s, "broken"));
}

void test_expired_keys_are_not_restored() {
    Config c = smallConfig();
    c.logFile = freshLogFile();
    {
        Store s(c);
        s.set("short", "x", 30);
        s.set("long", "y", 60000);
    }
    sleepMs(60);
    Store s(c);
    CHECK(!has(s, "short"));
    CHECK(has(s, "long"));
}

// ---------- commands ----------

void test_split_words_handles_quotes() {
    auto w = splitWords("SET user \"Ada Lovelace\"");
    CHECK(w.size() == 3);
    CHECK(w[2] == "Ada Lovelace");
}

void test_commands() {
    Store s(smallConfig());
    CHECK(handleCommand(s, "PING") == "PONG");
    CHECK(handleCommand(s, "set name \"Ada Lovelace\"") == "OK");
    CHECK(handleCommand(s, "GET name") == "Ada Lovelace");
    CHECK(handleCommand(s, "GET nobody") == "(nil)");
    CHECK(handleCommand(s, "SET t 1 EX 100") == "OK");
    CHECK(handleCommand(s, "TTL t") == "(integer) 100");
    CHECK(handleCommand(s, "EXPIRE t abc") == "ERR seconds must be a number");
    CHECK(handleCommand(s, "DEL name") == "(integer) 1");
    CHECK(handleCommand(s, "DBSIZE") == "(integer) 1");
    CHECK(handleCommand(s, "SET \"two words\" x") == "ERR key must be one word");
    CHECK(handleCommand(s, "FLY") == "ERR unknown command 'FLY'");
}

// ---------- server ----------

std::string readLine(int fd) {
    std::string line;
    char c;
    while (recv(fd, &c, 1, 0) == 1 && c != '\n') line += c;
    return line;
}

void test_server_end_to_end() {
    Store store(smallConfig());
    Server server(store);
    int port = server.start(0);
    std::thread serverThread([&server] { server.run(); });

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(fd, (sockaddr*)&addr, sizeof(addr)) == 0);

    std::string request = "SET city Paris\nGET city\nPING\n";  // three commands in one send
    send(fd, request.data(), request.size(), 0);
    CHECK(readLine(fd) == "OK");
    CHECK(readLine(fd) == "Paris");
    CHECK(readLine(fd) == "PONG");

    server.stop();  // the client is still connected: stop() must still finish
    serverThread.join();
    close(fd);
}

int main() {
    std::signal(SIGPIPE, SIG_IGN);
    struct Test {
        const char* name;
        void (*run)();
    };
    Test tests[] = {
        {"lru_evicts_least_recently_used", test_lru_evicts_least_recently_used},
        {"lfu_evicts_least_frequently_used", test_lfu_evicts_least_frequently_used},
        {"lfu_tie_goes_to_oldest", test_lfu_tie_goes_to_oldest},
        {"set_get_del", test_set_get_del},
        {"store_evicts_when_full", test_store_evicts_when_full},
        {"keys_expire", test_keys_expire},
        {"expire_with_zero_or_negative_deletes", test_expire_with_zero_or_negative_deletes},
        {"cleaner_thread_removes_expired_keys", test_cleaner_thread_removes_expired_keys},
        {"many_threads_at_once", test_many_threads_at_once},
        {"log_restores_data_after_restart", test_log_restores_data_after_restart},
        {"recovery_after_eviction_keeps_same_keys", test_recovery_after_eviction_keeps_same_keys},
        {"half_written_line_is_skipped", test_half_written_line_is_skipped},
        {"expired_keys_are_not_restored", test_expired_keys_are_not_restored},
        {"split_words_handles_quotes", test_split_words_handles_quotes},
        {"commands", test_commands},
        {"server_end_to_end", test_server_end_to_end},
    };

    for (const Test& t : tests) {
        int before = failures;
        t.run();
        std::cout << (failures == before ? "PASS " : "FAIL ") << t.name << "\n";
    }
    int total = sizeof(tests) / sizeof(tests[0]);
    std::cout << total << " tests, " << failures << " failed checks\n";
    return failures == 0 ? 0 : 1;
}
