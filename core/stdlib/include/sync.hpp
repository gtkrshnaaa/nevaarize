/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Sync.hpp - Synchronization, channels, atomics, and cancellation primitives.
 */

#ifndef NEVAARIZE_STDLIB_SYNC_HPP
#define NEVAARIZE_STDLIB_SYNC_HPP

#include <atomic>
#include "shardedMutex.hpp"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <utility>

namespace nevaarize {
namespace stdlib {

class SyncRuntime {
public:
    static SyncRuntime& instance();

    int64_t mutexCreate();
    int64_t mutexLock(int64_t handle);
    int64_t mutexUnlock(int64_t handle);
    int64_t mutexFree(int64_t handle);
    int64_t mutexIsLocked(int64_t handle);

    int64_t semCreate(int64_t initial);
    int64_t semWait(int64_t handle);
    int64_t semPost(int64_t handle);
    int64_t semFree(int64_t handle);

    int64_t channelCreate(int64_t capacity);
    int64_t channelSend(int64_t handle, int64_t value);
    std::pair<bool, int64_t> channelRecv(int64_t handle, bool blocking);
    int64_t channelClose(int64_t handle);
    int64_t channelFree(int64_t handle);
    int64_t channelSize(int64_t handle);

    int64_t cancelCreate();
    int64_t cancelSet(int64_t handle);
    int64_t cancelIsSet(int64_t handle);
    int64_t cancelFree(int64_t handle);

    int64_t atomicCreate(int64_t initial);
    int64_t atomicAdd(int64_t handle, int64_t delta);
    int64_t atomicGet(int64_t handle);
    int64_t atomicSet(int64_t handle, int64_t value);
    int64_t atomicCompareSwap(int64_t handle, int64_t expected, int64_t desired);

    int64_t rwlockCreate();
    int64_t rwlockLockRead(int64_t handle);
    int64_t rwlockLockWrite(int64_t handle);
    int64_t rwlockUnlockRead(int64_t handle);
    int64_t rwlockUnlockWrite(int64_t handle);
    int64_t rwlockFree(int64_t handle);
    int64_t rwlockIsLocked(int64_t handle);

    int64_t waitGroupCreate();
    int64_t waitGroupAdd(int64_t handle, int64_t delta);
    int64_t waitGroupDone(int64_t handle);
    int64_t waitGroupWait(int64_t handle);
    int64_t waitGroupCount(int64_t handle);
    int64_t waitGroupFree(int64_t handle);

private:
    SyncRuntime() = default;

    struct MutexEntry {
        std::mutex mutex;
        std::atomic<bool> locked{false};
    };
    struct SemEntry {
        std::mutex mutex;
        std::condition_variable cv;
        int64_t count = 0;
        bool closed = false;
    };
    struct ChannelEntry {
        std::mutex mutex;
        std::condition_variable notEmpty;
        std::condition_variable notFull;
        std::deque<int64_t> queue;
        size_t capacity = 0;
        bool closed = false;
    };
    struct CancelEntry {
        std::atomic<bool> cancelled{false};
    };
    struct AtomicEntry {
        std::atomic<int64_t> value{0};
    };
    struct RwLockEntry {
        std::shared_mutex mutex;
        std::atomic<int64_t> readers{0};
        std::atomic<bool> writer{false};
    };
    struct WaitGroupEntry {
        std::mutex mutex;
        std::condition_variable cv;
        int64_t count = 0;
        bool closed = false;
    };

    mutable nevaarize::ShardedMutex mapMutex;
    std::unordered_map<int64_t, std::shared_ptr<MutexEntry>> mutexes;
    std::unordered_map<int64_t, std::shared_ptr<SemEntry>> semaphores;
    std::unordered_map<int64_t, std::shared_ptr<ChannelEntry>> channels;
    std::unordered_map<int64_t, std::shared_ptr<CancelEntry>> cancellations;
    std::unordered_map<int64_t, std::shared_ptr<AtomicEntry>> atomics;
    std::unordered_map<int64_t, std::shared_ptr<RwLockEntry>> rwlocks;
    std::unordered_map<int64_t, std::shared_ptr<WaitGroupEntry>> waitGroups;
    std::atomic<int64_t> nextHandle{1};
    std::atomic<size_t> liveHandles{0};

    template <typename T>
    std::shared_ptr<T> lookup(const std::unordered_map<int64_t, std::shared_ptr<T>>& table, int64_t handle) const;
    bool tryAcquireHandleSlot();
    std::mutex& stripeFor(int64_t handle) const;
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_SYNC_HPP
