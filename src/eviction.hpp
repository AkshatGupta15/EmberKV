#pragma once
// Eviction: when a shard is full, which key do we throw away?
//
// EvictionPolicy is an interface (the "Strategy" pattern): the store only calls
// these four functions, so LRU and LFU can be swapped without touching the store.
#include <list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>

class EvictionPolicy {
public:
    virtual ~EvictionPolicy() = default;
    virtual void keyAdded(const std::string& key) = 0;
    virtual void keyUsed(const std::string& key) = 0;
    virtual void keyRemoved(const std::string& key) = 0;
    virtual std::string pickVictim() = 0;  // key to evict, or "" if there are no keys
};

// LRU (least recently used): evict the key that was used longest ago.
// A list keeps keys in order of use (front = newest). A hash map stores each
// key's position in the list, so moving a key to the front is O(1).
class LruPolicy : public EvictionPolicy {
public:
    void keyAdded(const std::string& key) override;
    void keyUsed(const std::string& key) override;
    void keyRemoved(const std::string& key) override;
    std::string pickVictim() override;

private:
    std::list<std::string> order_;
    std::unordered_map<std::string, std::list<std::string>::iterator> where_;
};

// LFU (least frequently used): evict the key used the fewest times.
// If several keys have the same count, evict the one used longest ago.
// Keys are grouped into buckets by count. std::map keeps the counts sorted,
// so buckets_.begin() is always the bucket with the smallest count.
class LfuPolicy : public EvictionPolicy {
public:
    void keyAdded(const std::string& key) override;
    void keyUsed(const std::string& key) override;
    void keyRemoved(const std::string& key) override;
    std::string pickVictim() override;

private:
    void removeFromBucket(const std::string& key, int count);

    std::unordered_map<std::string, int> counts_;                              // key -> times used
    std::map<int, std::list<std::string>> buckets_;                            // count -> keys (front = newest)
    std::unordered_map<std::string, std::list<std::string>::iterator> where_;  // key -> position in its bucket
};

// Builds a policy from its name: "lru" or "lfu". Throws for anything else.
std::unique_ptr<EvictionPolicy> makePolicy(const std::string& name);
