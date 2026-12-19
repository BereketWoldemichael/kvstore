// Lock types used by Store.
//
// Normal builds use the standard library (and ThreadSanitizer checks them in CI).
// The WebAssembly playground runs on a single browser thread, where the C++ standard
// library has no thread support, so -DKV_NO_THREADS swaps in no-op locks with the same
// shape. There is nothing to synchronize with only one thread.
#pragma once

#ifndef KV_NO_THREADS
#include <mutex>
#include <shared_mutex>

namespace kv {
using Mutex = std::mutex;
using SharedMutex = std::shared_mutex;
using MutexLock = std::lock_guard<Mutex>;
using ReadLock = std::shared_lock<SharedMutex>;   // many readers at once
using WriteLock = std::unique_lock<SharedMutex>;  // one writer, no readers
}  // namespace kv

#else

namespace kv {
struct Mutex {};
struct SharedMutex {};
struct MutexLock { explicit MutexLock(Mutex&) {} };
struct ReadLock { explicit ReadLock(SharedMutex&) {} };
struct WriteLock { explicit WriteLock(SharedMutex&) {} };
}  // namespace kv

#endif
