#include "store.hpp"

#include <cstdint>
#include <stdexcept>
#include <unistd.h>
#include <vector>

namespace kv {

// WAL record format (binary, length-prefixed so keys/values can contain any bytes):
//   op (1 byte: 'S' or 'D') | key_len (u32) | val_len (u32) | key bytes | value bytes
// A crash mid-write leaves a truncated last record; replay stops there and ignores it.

Store::Store(std::string wal_path, bool sync) : wal_path_(std::move(wal_path)), sync_(sync) {
    if (wal_path_.empty()) return;
    replay_wal();
    wal_ = std::fopen(wal_path_.c_str(), "ab");
    if (!wal_) throw std::runtime_error("cannot open WAL: " + wal_path_);
}

Store::~Store() {
    if (wal_) std::fclose(wal_);
}

void Store::append_wal(char op, const std::string& key, const std::string& value) {
    if (!wal_) return;
    uint32_t kl = key.size(), vl = value.size();
    std::lock_guard<std::mutex> lock(wal_mu_);
    std::fwrite(&op, 1, 1, wal_);
    std::fwrite(&kl, sizeof kl, 1, wal_);
    std::fwrite(&vl, sizeof vl, 1, wal_);
    std::fwrite(key.data(), 1, kl, wal_);
    std::fwrite(value.data(), 1, vl, wal_);
    std::fflush(wal_);                       // hand bytes to the OS
    if (sync_) fsync(fileno(wal_));          // force them onto disk
}

void Store::replay_wal() {
    std::FILE* f = std::fopen(wal_path_.c_str(), "rb");
    if (!f) return;  // first run, no log yet
    char op;
    uint32_t kl, vl;
    std::string key, value;
    while (std::fread(&op, 1, 1, f) == 1 &&
           std::fread(&kl, sizeof kl, 1, f) == 1 &&
           std::fread(&vl, sizeof vl, 1, f) == 1) {
        key.resize(kl);
        value.resize(vl);
        if (std::fread(key.data(), 1, kl, f) != kl || std::fread(value.data(), 1, vl, f) != vl)
            break;  // truncated record from a crash
        auto& s = shard_for(key);
        if (op == 'S') s.map[key] = value;
        else if (op == 'D') s.map.erase(key);
    }
    std::fclose(f);
}

void Store::set(const std::string& key, const std::string& value) {
    append_wal('S', key, value);
    auto& s = shard_for(key);
    std::unique_lock lock(s.mu);
    s.map[key] = value;
}

std::optional<std::string> Store::get(const std::string& key) const {
    auto& s = shard_for(key);
    std::shared_lock lock(s.mu);
    auto it = s.map.find(key);
    if (it == s.map.end()) return std::nullopt;
    return it->second;
}

bool Store::del(const std::string& key) {
    auto& s = shard_for(key);
    {
        std::shared_lock lock(s.mu);
        if (!s.map.count(key)) return false;
    }
    append_wal('D', key, "");
    std::unique_lock lock(s.mu);
    return s.map.erase(key) > 0;
}

size_t Store::size() const {
    size_t n = 0;
    for (auto& s : shards_) {
        std::shared_lock lock(s.mu);
        n += s.map.size();
    }
    return n;
}

size_t Store::compact() {
    if (wal_path_.empty()) return 0;
    std::lock_guard<std::mutex> wlock(wal_mu_);
    // Lock every shard so no writes happen while we snapshot.
    std::vector<std::unique_lock<std::shared_mutex>> locks;
    for (auto& s : shards_) locks.emplace_back(s.mu);

    std::string tmp = wal_path_ + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) throw std::runtime_error("cannot write " + tmp);
    size_t n = 0;
    for (auto& s : shards_) {
        for (auto& [k, v] : s.map) {
            char op = 'S';
            uint32_t kl = k.size(), vl = v.size();
            std::fwrite(&op, 1, 1, f);
            std::fwrite(&kl, sizeof kl, 1, f);
            std::fwrite(&vl, sizeof vl, 1, f);
            std::fwrite(k.data(), 1, kl, f);
            std::fwrite(v.data(), 1, vl, f);
            ++n;
        }
    }
    std::fflush(f);
    fsync(fileno(f));
    std::fclose(f);
    // rename() is atomic: readers see either the old log or the new one, never half.
    std::fclose(wal_);
    std::rename(tmp.c_str(), wal_path_.c_str());
    wal_ = std::fopen(wal_path_.c_str(), "ab");
    return n;
}

}  // namespace kv
