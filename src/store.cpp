#include "store.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace {
long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}
}  // namespace

Store::Store(const Config& config) : config_(config) {
    if (config_.shards < 1 || config_.maxKeysPerShard < 1) throw std::invalid_argument("shards and maxKeysPerShard must be at least 1");

    for (int i = 0; i < config_.shards; i++) {
        auto shard = std::make_unique<Shard>();
        shard->policy = makePolicy(config_.policy);
        shards_.push_back(std::move(shard));
    }

    if (!config_.logFile.empty()) {
        loadLog();  // rebuild the data first, then keep appending to the same file
        log_.open(config_.logFile, std::ios::app);
        if (!log_) throw std::runtime_error("cannot open log file " + config_.logFile);
    }

    if (config_.cleanerThread) cleaner_ = std::thread([this] { cleanerLoop(); });
}

Store::~Store() {
    stopCleaner_ = true;
    if (cleaner_.joinable()) cleaner_.join();
}

Store::Shard& Store::shardFor(const std::string& key) {
    size_t hash = std::hash<std::string>{}(key);
    return *shards_[hash % shards_.size()];
}

// Caller must hold shard.lock.
void Store::removeKey(Shard& shard, const std::string& key) {
    shard.policy->keyRemoved(key);
    shard.data.erase(key);
}

// Finds a key that exists and has not expired. If the key has expired we delete
// it right here: this is "lazy expiry". Caller must hold shard.lock.
Store::EntryIt Store::findLive(Shard& shard, const std::string& key) {
    auto it = shard.data.find(key);
    if (it == shard.data.end()) return it;
    long long expiresAt = it->second.expiresAt;
    if (expiresAt != 0 && expiresAt <= nowMs()) {
        removeKey(shard, key);
        return shard.data.end();
    }
    return it;
}

void Store::writeLog(const std::string& line) {
    if (!log_.is_open()) return;
    std::lock_guard<std::mutex> guard(logLock_);
    log_ << line << '\n';
    // flush() hands the line to the operating system. If our process crashes the
    // line is safe. (If the whole machine loses power it may not be: that needs fsync.)
    log_.flush();
}

void Store::set(const std::string& key, const std::string& value, long long ttlMs) {
    long long expiresAt = ttlMs > 0 ? nowMs() + ttlMs : 0;
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> guard(shard.lock);

    bool isNew = shard.data.count(key) == 0;

    // Shard full? Make room first. The eviction is logged as a DEL *before* the
    // SET, so replaying the log removes exactly the same key.
    if (isNew && (int)shard.data.size() >= config_.maxKeysPerShard) {
        std::string victim = shard.policy->pickVictim();
        writeLog("DEL " + victim);
        removeKey(shard, victim);
        evictions++;
    }

    writeLog("SET " + key + " " + std::to_string(expiresAt) + " " + value);  // log first...
    shard.data[key] = Entry{value, expiresAt};                                // ...then change memory
    if (isNew) shard.policy->keyAdded(key);
    else shard.policy->keyUsed(key);
}

bool Store::get(const std::string& key, std::string& value) {
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> guard(shard.lock);
    auto it = findLive(shard, key);
    if (it == shard.data.end()) {
        misses++;
        return false;
    }
    shard.policy->keyUsed(key);
    hits++;
    value = it->second.value;
    return true;
}

bool Store::del(const std::string& key) {
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> guard(shard.lock);
    if (findLive(shard, key) == shard.data.end()) return false;
    writeLog("DEL " + key);
    removeKey(shard, key);
    return true;
}

bool Store::expire(const std::string& key, long long ttlMs) {
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> guard(shard.lock);
    auto it = findLive(shard, key);
    if (it == shard.data.end()) return false;

    if (ttlMs <= 0) {  // same as Redis: an expiry time in the past deletes the key
        writeLog("DEL " + key);
        removeKey(shard, key);
        return true;
    }
    it->second.expiresAt = nowMs() + ttlMs;
    writeLog("SET " + key + " " + std::to_string(it->second.expiresAt) + " " + it->second.value);
    return true;
}

long long Store::ttl(const std::string& key) {
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> guard(shard.lock);
    auto it = findLive(shard, key);
    if (it == shard.data.end()) return -2;
    if (it->second.expiresAt == 0) return -1;
    return it->second.expiresAt - nowMs();
}

int Store::size() {
    int total = 0;
    for (auto& shard : shards_) {
        std::lock_guard<std::mutex> guard(shard->lock);
        total += (int)shard->data.size();
    }
    return total;
}

// Lazy expiry alone never frees keys that nobody reads again, so the cleaner
// thread calls this regularly ("active expiry").
int Store::removeExpired() {
    int removed = 0;
    long long now = nowMs();
    for (auto& shard : shards_) {
        std::lock_guard<std::mutex> guard(shard->lock);
        for (auto it = shard->data.begin(); it != shard->data.end();) {
            long long expiresAt = it->second.expiresAt;
            if (expiresAt != 0 && expiresAt <= now) {
                shard->policy->keyRemoved(it->first);
                it = shard->data.erase(it);
                removed++;
            } else {
                ++it;
            }
        }
    }
    return removed;
}

void Store::cleanerLoop() {
    while (!stopCleaner_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        removeExpired();
    }
}

// ---------- recovery ----------

// Reads the log and replays it. Runs in the constructor, before any other
// thread exists, so no locks are needed here.
void Store::loadLog() {
    std::ifstream in(config_.logFile);
    if (!in) return;  // no log yet: start empty
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    size_t start = 0;
    while (true) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) break;
        applyLogLine(text.substr(start, end - start));
        start = end + 1;
    }

    // Anything after the last '\n' is a line the server was writing when it
    // crashed. Cut it off, or the next line we append would be glued to it.
    if (start < text.size()) std::filesystem::resize_file(config_.logFile, start);
}

void Store::applyLogLine(const std::string& line) {
    std::istringstream in(line);
    std::string command, key;
    in >> command >> key;
    Shard& shard = shardFor(key);

    if (command == "DEL") {
        if (shard.data.count(key)) removeKey(shard, key);
    } else if (command == "SET") {
        long long expiresAt = 0;
        in >> expiresAt;
        in.get();  // skip the single space before the value
        std::string value;
        std::getline(in, value);

        if (expiresAt != 0 && expiresAt <= nowMs()) {  // expired while we were down
            if (shard.data.count(key)) removeKey(shard, key);
            return;
        }
        // No eviction here: evictions are already in the log as DEL lines.
        bool isNew = shard.data.count(key) == 0;
        shard.data[key] = Entry{value, expiresAt};
        if (isNew) shard.policy->keyAdded(key);
        else shard.policy->keyUsed(key);
    }
}
