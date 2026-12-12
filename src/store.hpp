// Thread-safe in-memory key-value store with a write-ahead log (WAL) for durability.
//
// Concurrency: the key space is split into N shards, each with its own hash map and
// std::shared_mutex. Readers of a shard share the lock; writers take it exclusively.
// Two clients touching different shards never block each other.
//
// Durability: every SET/DEL is appended to the WAL *before* it is applied in memory.
// On startup the WAL is replayed, so data survives a crash or restart.
#pragma once

#include <array>
#include <cstdio>
#include <functional>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace kv {

class Store {
public:
    // wal_path empty = memory only. sync = fsync after every write (safest, slowest).
    explicit Store(std::string wal_path = "", bool sync = false);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    void set(const std::string& key, const std::string& value);
    std::optional<std::string> get(const std::string& key) const;
    bool del(const std::string& key);   // true if the key existed
    size_t size() const;

    // Rewrite the WAL to hold only the current data (one SET per live key),
    // so the log doesn't grow forever. Returns the number of keys written.
    size_t compact();

private:
    static constexpr size_t kShards = 16;
    struct Shard {
        mutable std::shared_mutex mu;
        std::unordered_map<std::string, std::string> map;
    };

    Shard& shard_for(const std::string& key) const {
        return shards_[std::hash<std::string>{}(key) % kShards];
    }
    void append_wal(char op, const std::string& key, const std::string& value);
    void replay_wal();

    mutable std::array<Shard, kShards> shards_;
    std::string wal_path_;
    bool sync_;
    std::FILE* wal_ = nullptr;
    std::mutex wal_mu_;   // WAL appends must not interleave
};

}  // namespace kv
