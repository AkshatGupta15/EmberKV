# How EmberKV works

Read the files in this order: `eviction.hpp`, `store.cpp`, `commands.cpp`, `server.cpp`.

## 1. Shards: why not one big map?

One `unordered_map` with one mutex works, but then only one thread can use the
store at a time. EmberKV keeps 16 maps (shards), each with its own mutex:

```
shard number = hash(key) % 16
```

Two threads only wait for each other if their keys land in the same shard.
The benchmark shows the effect: 1 shard about 0.8M ops/s, 16 shards about 3.7M ops/s.

Cost: anything that touches every key (`DBSIZE`, the cleaner) has to visit every shard.

## 2. Eviction: LRU and LFU

Each shard holds at most `maxKeysPerShard` keys. When it is full, the
eviction policy picks a key to drop. `EvictionPolicy` is an interface, so
the store does not care which policy it has.

- **LRU**: a `std::list` in order of use (front = newest) plus a hash map from
  key to its place in the list. On every use, `splice` moves the key to the
  front in O(1). The victim is the back of the list.
- **LFU**: counts how often each key is used. Keys with the same count live in
  one list, and `std::map<count, list>` keeps the counts sorted, so the
  victim is the oldest key in `buckets_.begin()`.

Known weakness of LFU: a brand-new key has count 1, so it is the first to go.

## 3. Expiry

Each entry stores `expiresAt` (milliseconds since 1970, 0 = never).

- **Lazy expiry**: `findLive()` checks the time whenever a key is read and deletes it if expired.
- **Active expiry**: lazy expiry never frees keys nobody reads, so a cleaner
  thread calls `removeExpired()` every 100 ms.

`EXPIRE key 0` (or a negative number) deletes the key, like Redis.

## 4. Write-ahead log

Every change is one line in a text file, written *before* memory changes:

```
SET user 1797850478141 Ada Lovelace     (SET key expiresAt value)
DEL user
```

On startup the store reads the file line by line and replays it.

Details that matter:

- **Evictions are logged as `DEL`, before the `SET` that caused them.** During
  replay we never evict, we just follow the log, so the same keys come back.
  (Reads are not logged, so the policy could pick a different key if it
  decided again during replay.)
- **Half-written last line**: if the server crashed mid-write, the last line
  has no `\n`. It is skipped and cut off the file, so the next line written
  doesn't get glued onto it.
- **Expired keys** are dropped during replay.
- `flush()` after each line hands it to the OS: it survives the process
  crashing, but not a power cut (that would need `fsync`, which is much slower).

Weakness: the log only grows. A real database would rewrite it now and then ("compaction").

## 5. Server

- `start()`: `socket`, `bind`, `listen`. Port 0 lets the OS pick a free port (used by the tests).
- `run()`: `poll` waits up to 200 ms for a client, so `stop()` is noticed
  quickly. Each client gets its own thread.
- `handleClient()`: TCP is a stream, not messages, so bytes are collected in a
  buffer and cut at each `\n`.
- `stop()`: only sets a flag, so it is safe from a Ctrl+C signal handler.
  `run()` then calls `shutdown()` on every client socket, which wakes their
  `recv()`, and waits for the threads to finish.
- `SIGPIPE` is ignored: otherwise writing to a client that already left would kill the server.

Weakness: one thread per client is simple but does not scale to thousands of
clients. Redis uses one thread and an event loop (`epoll`/`kqueue`) instead.

## Ideas to try next

- Log compaction (write live keys to a new file, then `rename` over the old one).
- An event loop instead of a thread per client.
- Reader-writer locks (`std::shared_mutex`) so reads in one shard don't block each other.
- Replication to a second server.
