// Benchmark: several threads do GET/SET on the store at the same time.
// Run it with 1 shard and with 16 shards to see what sharding buys.
//   ./build/emberkv-bench <threads> <ops per thread> <shards>
// This calls the store directly (no network), so it measures locking, not sockets.
#include "store.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
    int threads = argc > 1 ? std::stoi(argv[1]) : 8;
    int opsPerThread = argc > 2 ? std::stoi(argv[2]) : 300000;
    int shards = argc > 3 ? std::stoi(argv[3]) : 16;
    const int keyCount = 100000;

    Config config;
    config.shards = shards;
    config.maxKeysPerShard = keyCount;  // big enough that nothing is evicted
    config.cleanerThread = false;
    Store store(config);
    for (int i = 0; i < keyCount; i++) store.set("key:" + std::to_string(i), std::string(64, 'x'));

    // Each thread times every 16th operation (timing all of them would slow the test down).
    std::vector<std::vector<double>> latencies(threads);
    auto start = Clock::now();

    std::vector<std::thread> workers;
    for (int t = 0; t < threads; t++) {
        workers.emplace_back([&, t] {
            std::mt19937 random(t + 1);
            std::uniform_int_distribution<int> pickKey(0, keyCount - 1);
            std::uniform_int_distribution<int> percent(0, 99);
            std::string value;
            for (int i = 0; i < opsPerThread; i++) {
                std::string key = "key:" + std::to_string(pickKey(random));
                auto t0 = Clock::now();
                if (percent(random) < 80) store.get(key, value);  // 80% reads
                else store.set(key, std::string(64, 'y'));          // 20% writes
                if (i % 16 == 0)
                    latencies[t].push_back(std::chrono::duration<double, std::micro>(Clock::now() - t0).count());
            }
        });
    }
    for (auto& w : workers) w.join();
    double seconds = std::chrono::duration<double>(Clock::now() - start).count();

    std::vector<double> all;
    for (auto& l : latencies) all.insert(all.end(), l.begin(), l.end());
    std::sort(all.begin(), all.end());
    auto percentile = [&](double p) { return all[(size_t)(p * (all.size() - 1))]; };

    double totalOps = (double)threads * opsPerThread;
    std::printf("threads=%d shards=%d  throughput=%.2f M ops/s  p50=%.2f us  p99=%.2f us\n", threads, shards,
                totalOps / seconds / 1e6, percentile(0.50), percentile(0.99));
}
