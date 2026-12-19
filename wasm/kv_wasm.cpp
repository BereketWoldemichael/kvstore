// WebAssembly entry points for the browser playground.
//
// This compiles the real Store (sharded map + write-ahead log + compaction) and the real
// command parser from src/, unchanged. Only the TCP server and thread pool are left out,
// since a browser tab can't open listening sockets.
//
// The WAL lives at /data/kvstore.wal in a WASI filesystem that the page keeps in memory
// (and saves to localStorage), so "restart" really replays the log.
#include <cstdlib>
#include <string>

#include "../src/protocol.hpp"
#include "../src/store.hpp"

namespace {
kv::Store* g_store = nullptr;
std::string g_reply;
}  // namespace

// This WebAssembly target has no C++ exception runtime. Store only throws if it can't
// open its log file; here a throw stops the module (a trap) and the page reports it.
extern "C" void* __cxa_allocate_exception(std::size_t n) { return std::malloc(n); }
extern "C" [[noreturn]] void __cxa_throw(void*, void*, void (*)(void*)) { __builtin_trap(); }

#define EXPORT(name) extern "C" __attribute__((export_name(#name)))

// Open (or reopen) the store; replays the WAL. Returns the number of keys loaded.
EXPORT(kv_open) int kv_open() {
    delete g_store;
    g_store = new kv::Store("/data/kvstore.wal");
    return static_cast<int>(g_store->size());
}

// Clean shutdown: flush and close the WAL file.
EXPORT(kv_close) void kv_close() {
    delete g_store;
    g_store = nullptr;
}

EXPORT(kv_alloc) char* kv_alloc(int n) { return static_cast<char*>(std::malloc(n)); }
EXPORT(kv_free) void kv_free(char* p) { std::free(p); }

// Run one command line; the reply stays valid until the next call.
EXPORT(kv_exec) const char* kv_exec(const char* line, int len) {
    g_reply = g_store ? kv::handle_command(*g_store, std::string(line, len)) : "-ERR store not open";
    return g_reply.c_str();
}
EXPORT(kv_reply_len) int kv_reply_len() { return static_cast<int>(g_reply.size()); }
