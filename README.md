# kvstore

A multithreaded, persistent key-value store server in C++17, built from scratch with POSIX
sockets: a small Redis-style database you can talk to with `nc`.

```
$ ./kvstore --port 6380
kvstore listening on :6380 with 8 threads, 0 keys loaded (WAL: kvstore.wal)

$ nc localhost 6380
SET artist Bereket
+OK
GET artist
$Bereket
DEL artist
:1
```

**[Try it in your browser →](https://bereketwoldemichael.github.io/kvstore/)** The store and protocol compiled to
WebAssembly, with a live view of the write-ahead log. Crash it mid-write and watch it recover.

## Features

- **TCP server** on raw POSIX sockets, with a fixed-size **thread pool** (mutex + condition variable work queue)
- **Sharded hash map**: 16 shards, each guarded by a `std::shared_mutex`, so reads run in parallel and
  writes only block their own shard
- **Write-ahead log**: every write is logged before it's applied, then replayed on startup, so data
  survives restarts and crashes. A record torn by a crash mid-write is detected, skipped, and cut off the
  end of the file, so writes made after recovery stay readable
- **Log compaction**: `COMPACT` rewrites the log to one record per live key, then swaps it in with an atomic `rename()`
- **Pipelining**: clients can send many commands per round trip; the server splits the TCP byte stream on newlines
- **Tests + ThreadSanitizer in CI**: unit, persistence, crash-recovery, concurrency, and end-to-end socket tests

## Browser playground (WebAssembly)

`make wasm` compiles `src/store.cpp` and `src/protocol.cpp` unchanged to a 47 KB WebAssembly module with
[zig](https://ziglang.org/) (`pip install ziglang`). The page in `playground/` gives it an in-memory WASI
filesystem for the log, so restart, crash and compaction behave like the native build.

- The browser can't listen on TCP or run threads, so `server.cpp` and the thread pool are left out, and
  `-DKV_NO_THREADS` turns the locks into no-ops (`src/sync.hpp`). Native builds keep real
  `std::shared_mutex` locks, checked by ThreadSanitizer.
- `playground/wasm.test.mjs` runs the module in Node through the same in-memory filesystem the page uses
  and checks it gives the same replies as the native protocol, replays the log, compacts, and recovers
  from torn records.
- Writing those tests found a real bug: after recovering from a torn record, new writes were appended
  *after* the garbage bytes, so the next restart stopped at the garbage and lost them. Replay now truncates
  the log back to the last complete record, and rejects length fields that run past the end of the file
  (a torn header could otherwise ask for gigabytes). Both cases have regression tests in `tests/`.

```bash
make wasm && cd playground && npm install && npm test && npm run build   # -> playground/dist/
```

## Benchmarks

`kvbench` opens one connection per client thread and sends a random GET/SET mix over 10k keys.

| Workload | Throughput | p50 / p99 latency per round trip |
|---|---|---|
| 4 clients, 80% reads, no pipelining | ~345K ops/sec | 10 µs / 37 µs |
| 4 clients, 80% reads, pipeline 32 | ~850K ops/sec | 124 µs / 399 µs |
| 4 clients, 20% reads, pipeline 32 | ~363K ops/sec | 302 µs / 942 µs |

*Measured on a 2-vCPU Linux VM over loopback with WAL enabled (no fsync). Run `make && ./kvbench` to measure on your machine.*

## Build and run

```bash
make            # builds kvstore, kvbench, kvtest
make test       # run tests
make tsan       # run tests under ThreadSanitizer

./kvstore [--port 6380] [--threads N] [--wal FILE | --no-wal] [--sync]
./kvbench [--port 6380] [--clients 8] [--ops 20000] [--read-ratio 0.8] [--pipeline 1]
```

`--sync` calls `fsync` after every write: no data loss even on power failure, at a large throughput cost.

## Protocol

| Command | Reply |
|---|---|
| `PING` | `+PONG` |
| `SET <key> <value>` | `+OK` (value can contain spaces) |
| `GET <key>` | `$<value>` or `NIL` |
| `DEL <key>` | `:1` deleted / `:0` missing |
| `SIZE` | `:<count>` |
| `COMPACT` | `:<keys written>` |

## Design

```
client ──TCP──> accept loop ──> ThreadPool ──> serve_client(fd)
                                                 │ split bytes on '\n'
                                                 ▼
                                          handle_command()
                                                 │
                                    Store: 16 shards x (shared_mutex + unordered_map)
                                                 │ SET/DEL appended first
                                                 ▼
                                           kvstore.wal  (replayed on startup)
```

See [docs/WALKTHROUGH.md](docs/WALKTHROUGH.md) for a file-by-file explanation.

## Roadmap

- `epoll` event loop so thousands of idle connections don't each hold a thread
- TTL / key expiry
- Snapshot + WAL instead of WAL-only
- Leader/follower replication
