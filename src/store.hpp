#pragma once
// The key-value store.
//
// Sharding: keys are split into N shards by hash. Each shard has its own mutex,
// so two threads working on different shards never wait for each other.
//
// Log: if a log file is given, every change is written to it as one text line
// before memory is changed. On startup the file is read back to rebuild the data.
//
// Rules: keys must not contain spaces or newlines, values must not contain newlines
// (the log is one line per change).
#include "eviction.hpp"

#include <atomic>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct Config {
    int shards = 16;
    int maxKeysPerShard = 100000;
    std::string policy = "lru";   // "lru" or "lfu"
    std::string logFile = "";     // empty = memory only, nothing saved
    bool cleanerThread = true;    // background thread that deletes expired keys
};

class Store {
public:
    explicit Store(const Config& config);
    ~Store();
    Store(const Store&) = delete;             // a store owns threads and a file,
    Store& operator=(const Store&) = delete;  // so copying it makes no sense

    // ttlMs = 0 means the key never expires.
    void set(const std::string& key, const std::string& value, long long ttlMs = 0);
    bool get(const std::string& key, std::string& value);  // false if missing
    bool del(const std::string& key);                      // false if missing
    bool expire(const std::string& key, long long ttlMs);  // ttlMs <= 0 deletes the key
    long long ttl(const std::string& key);                 // ms left; -1 = no expiry, -2 = missing
    int size();
    int removeExpired();                                   // returns how many keys were removed

    // Simple counters, readable from any thread.
    std::atomic<long long> hits{0}, misses{0}, evictions{0};

private:
    struct Entry {
        std::string value;
        long long expiresAt;  // time in ms since 1970; 0 = never
    };
    struct Shard {
        std::mutex lock;
        std::unordered_map<std::string, Entry> data;
        std::unique_ptr<EvictionPolicy> policy;
    };
    using EntryIt = std::unordered_map<std::string, Entry>::iterator;

    Shard& shardFor(const std::string& key);
    EntryIt findLive(Shard& shard, const std::string& key);
    void removeKey(Shard& shard, const std::string& key);
    void writeLog(const std::string& line);
    void loadLog();
    void applyLogLine(const std::string& line);
    void cleanerLoop();

    Config config_;
    std::vector<std::unique_ptr<Shard>> shards_;

    std::ofstream log_;
    std::mutex logLock_;  // many shards write to one file

    std::thread cleaner_;
    std::atomic<bool> stopCleaner_{false};
};
