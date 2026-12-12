# kvstore walkthrough (learn this before it goes on your resume)

This project is mostly CSE 130 material (threads, locks, sockets, files) put together into
one real program. Read each file with this open.

---

## 1. What happens when a client types `SET a 1`

1. `main.cpp` built a `Store` (which replayed the WAL) and a `Server`, then called `run()`.
2. `Server::run()` is blocked in `accept()`. A connection arrives and `accept` returns a new socket fd.
3. The fd is handed to the **thread pool** (`pool_.submit(...)`). The main thread goes straight back to `accept()`.
4. A worker thread runs `serve_client(fd)`: it `recv()`s bytes, appends them to a buffer, and
   cuts the buffer on `\n` to get complete commands.
5. `handle_command()` (protocol.cpp) parses `SET a 1` and calls `store.set("a", "1")`.
6. `Store::set` writes the record to the WAL **first**, then locks shard `hash("a") % 16` and
   updates the map.
7. The worker `send()`s back `+OK\n`.

---

## 2. thread_pool.hpp: producer/consumer

- `jobs_` is a queue shared by all workers, protected by `mu_`.
- Workers sleep on a **condition variable** (`cv_.wait`) until there's a job. `wait` releases
  the mutex while sleeping and re-acquires it when woken.
- The predicate `stopping_ || !jobs_.empty()` handles **spurious wakeups** (a thread can wake
  even though nobody called notify).
- The job runs **outside** the lock, otherwise only one worker could work at a time.
- The destructor sets `stopping_`, wakes everyone, and `join()`s each thread.

Why a pool and not one thread per client? Creating threads is expensive and unbounded:
10k clients would mean 10k threads.

---

## 3. store.hpp/.cpp: sharding and reader/writer locks

**One big mutex** would mean every request waits for every other request.

**Sharding:** 16 independent maps. A key always goes to shard `std::hash(key) % 16`. Requests
for keys in different shards never block each other.

**`std::shared_mutex`:** a reader/writer lock.
- `std::shared_lock` (used by GET): many readers at once
- `std::unique_lock` (used by SET/DEL): one writer, no readers

Reads are usually most of the traffic, so this matters.

`shards_` is marked `mutable` so the `const` method `get()` can still lock a mutex.

---

## 4. The write-ahead log (WAL)

**Problem:** memory disappears when the process dies.

**Solution:** before changing memory, append the change to a file. On startup, replay the file.

Record format (binary, length-prefixed):

```
[op: 1 byte 'S'/'D'][key_len: 4 bytes][val_len: 4 bytes][key bytes][value bytes]
```

Length prefixes (instead of, say, "key=value\n") mean keys and values can contain any bytes,
newlines included.

**Crash mid-write:** the last record might be cut off. `replay_wal()` checks every `fread`
returned the full amount and stops at the first short read. The test
`truncated_wal_record_is_ignored` simulates this.

**fflush vs fsync:**
- `fflush`: moves bytes from your program's buffer to the OS. Survives a *process* crash.
- `fsync`: forces the OS to write to the physical disk. Survives a *power* failure. Much slower.

That's why `--sync` is optional: it's a durability/speed tradeoff, and you should be able to
explain it.

**Compaction:** after `SET k 1 ... SET k 1000` the log has 1000 records but only one matters.
`compact()` locks everything, writes the live data to `wal.tmp`, `fsync`s it, then
`rename()`s it over the old log. `rename` is **atomic** on POSIX: a crash leaves either the
old complete log or the new complete log, never a half-written one.

---

## 5. server.cpp: sockets

- `socket → setsockopt(SO_REUSEADDR) → bind → listen → accept`: the standard server sequence.
  `SO_REUSEADDR` lets you restart immediately instead of waiting ~60s for the port to free up.
- **TCP is a byte stream, not messages.** One `recv` might contain half a command or five
  commands. That's why we buffer and split on `\n`. Getting this wrong is a classic bug.
- **Pipelining:** if one `recv` contains several commands, all replies go out in one `send`.
  The benchmark shows about 2.5x throughput from this.
- `TCP_NODELAY` turns off Nagle's algorithm, which otherwise delays small packets to batch them.
- `MSG_NOSIGNAL`: writing to a closed socket normally kills the process with SIGPIPE; this
  turns it into an error return instead.
- **Limitation:** each connected client holds a worker thread. With 8 workers, client #9 waits.
  The fix is an `epoll` event loop (roadmap). Be ready to explain this, because interviewers love it.

---

## 6. Testing

`tests/test_main.cpp` has a tiny homemade framework (the `TEST` macro registers functions).
It covers basic ops, restart persistence, crash-truncated logs, compaction, 8 threads writing
40k keys with no lost updates, protocol parsing, and a real TCP round trip with pipelining.

`make tsan` rebuilds with **ThreadSanitizer**, which instruments every memory access and
reports data races. CI runs it on every push.

---

## 7. Make it yours (do at least two before listing it)

1. **TTL**: `SET key value EX 10` expires after 10 seconds. You'll need an expiry time per key
   and either lazy deletion on `GET` or a background sweeper thread.
2. **epoll event loop**: replace one-thread-per-connection with non-blocking sockets + `epoll_wait`.
   This is a big one and an excellent interview story.
3. **INCR command**: atomic increment. Think about why `GET` then `SET` from the client isn't atomic.
4. **Run the benchmark on your laptop** and put *your* numbers in the README.
5. **Python client**: a tiny `kvclient.py` with `get/set/delete` methods.

---

## 8. Interview questions you should be able to answer

- **Why shard instead of one lock?** Less contention: unrelated keys don't block each other.
- **Why shared_mutex?** Read-heavy workloads; readers don't block readers.
- **What's a WAL and why write it before memory?** If we updated memory first and crashed before logging, we'd have told the client "+OK" for data that's gone.
- **fflush vs fsync?** Process crash vs power loss; speed tradeoff (`--sync` flag).
- **How do you handle partial reads on TCP?** Buffer and split on delimiters.
- **What happens with 1000 clients?** Only `threads` are served at a time; fix with epoll.
- **How did you verify thread safety?** Concurrency tests + ThreadSanitizer in CI.
- **Is DEL atomic?** Mostly: it checks under a shared lock, logs, then erases under a unique lock. Two concurrent DELs of the same key could both log a delete. Harmless here (replaying two deletes is fine), but a good thing to point out yourself.
- **Benchmark numbers?** Know the ones you measured yourself, and what pipelining changes.
