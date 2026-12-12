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

## Features

- **TCP server** on raw POSIX sockets, with a fixed-size **thread pool** (mutex + condition variable work queue)
- **Sharded hash map**: 16 shards, each guarded by a `std::shared_mutex`, so reads run in parallel and
  writes only block their own shard
- **Write-ahead log**: every write is logged before it's applied, then replayed on startup, so data
  survives restarts and crashes. Truncated records from a crash mid-write are detected and skipped
- **Log compaction**: `COMPACT` rewrites the log to one record per live key, then swaps it in with an atomic `rename()`
- **Pipelining**: clients can send many commands per round trip; the server splits the TCP byte stream on newlines
- **Tests + ThreadSanitizer in CI**: unit, persistence, crash-recovery, concurrency, and end-to-end socket tests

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
