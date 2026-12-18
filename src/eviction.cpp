#include "eviction.hpp"

#include <stdexcept>

// ---------- LRU ----------

void LruPolicy::keyAdded(const std::string& key) {
    order_.push_front(key);
    where_[key] = order_.begin();
}

void LruPolicy::keyUsed(const std::string& key) {
    auto it = where_.find(key);
    if (it == where_.end()) return;
    // splice moves the node to the front without copying; the iterator stays valid.
    order_.splice(order_.begin(), order_, it->second);
}

void LruPolicy::keyRemoved(const std::string& key) {
    auto it = where_.find(key);
    if (it == where_.end()) return;
    order_.erase(it->second);
    where_.erase(it);
}

std::string LruPolicy::pickVictim() {
    if (order_.empty()) return "";
    return order_.back();  // the back is the least recently used key
}

// ---------- LFU ----------

void LfuPolicy::keyAdded(const std::string& key) {
    counts_[key] = 1;
    buckets_[1].push_front(key);
    where_[key] = buckets_[1].begin();
}

void LfuPolicy::removeFromBucket(const std::string& key, int count) {
    std::list<std::string>& bucket = buckets_[count];
    bucket.erase(where_[key]);
    if (bucket.empty()) buckets_.erase(count);  // so buckets_.begin() is never an empty bucket
}

void LfuPolicy::keyUsed(const std::string& key) {
    auto it = counts_.find(key);
    if (it == counts_.end()) return;
    int count = it->second;
    removeFromBucket(key, count);
    it->second = count + 1;
    buckets_[count + 1].push_front(key);
    where_[key] = buckets_[count + 1].begin();
}

void LfuPolicy::keyRemoved(const std::string& key) {
    auto it = counts_.find(key);
    if (it == counts_.end()) return;
    removeFromBucket(key, it->second);
    counts_.erase(it);
    where_.erase(key);
}

std::string LfuPolicy::pickVictim() {
    if (buckets_.empty()) return "";
    // Smallest count first; inside that bucket, the back is the oldest key.
    return buckets_.begin()->second.back();
}

// ---------- factory ----------

std::unique_ptr<EvictionPolicy> makePolicy(const std::string& name) {
    if (name == "lru") return std::make_unique<LruPolicy>();
    if (name == "lfu") return std::make_unique<LfuPolicy>();
    throw std::invalid_argument("unknown eviction policy: " + name);
}
