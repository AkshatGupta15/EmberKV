# EmberKV

A small in-memory key-value server in C++17 (a mini Redis), written to learn
how a database server works on the inside: hashing, locks, threads, eviction,
expiry, a write-ahead log and sockets.

What it does:

- **Sharded store**: keys are split into 16 shards by hash, each with its own mutex, so threads on different shards don't block each other.
- **Eviction**: when a shard is full, it drops a key using **LRU** (least recently used) or **LFU** (least frequently used).
- **Expiry**: keys can have a time to live. Expired keys are removed when read, and by a background cleaner thread.
- **Write-ahead log**: every change is written to a log file before memory is changed, so the data comes back after a restart or crash.
- **TCP server**: one thread per client, one command per line.

Read [docs/how-it-works.md](docs/how-it-works.md) for a walk through the code.

## Build and test

```bash
cmake -S . -B build && cmake --build build
./build/ember-tests        # 16 tests
```

## Run

```bash
./build/emberkv-server --port 7379 --policy lru --log data.log
nc localhost 7379          # in another terminal
SET user "Ada Lovelace" EX 60
OK
GET user
Ada Lovelace
TTL user
(integer) 60
```

Commands: `PING`, `SET key value [EX seconds]`, `GET key`, `DEL key`, `EXPIRE key seconds`, `TTL key`, `DBSIZE`, `STATS`, `QUIT`.

## Benchmark

`./build/emberkv-bench 8 300000 <shards>`: 8 threads, 80% GET / 20% SET over 100,000 keys, calling the store directly (no network).

Typical run on an Apple M2 (8 cores):

| Shards | Throughput | p50 | p99 |
|---:|---:|---:|---:|
| 1 | 0.8 M ops/s | 2.0 µs | 115 µs |
| 16 | 3.7 M ops/s | 0.5 µs | 24 µs |

With one shard every thread waits on the same lock. With 16, they mostly don't.
Numbers change from run to run and machine to machine.

## Files

```
src/eviction.*   LRU and LFU
src/store.*      shards, expiry, log and recovery
src/commands.*   text command -> store call -> reply
src/server.*     sockets and client threads
src/main.cpp     command-line flags
tests/tests.cpp  all tests
bench/bench.cpp  benchmark
```
