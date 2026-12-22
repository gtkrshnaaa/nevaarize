#include "sync.hpp"
#include "runtime_policy.hpp"

#include <limits>

namespace nevaarize {
namespace stdlib {

SyncRuntime& SyncRuntime::instance() {
    static SyncRuntime runtime;
    return runtime;
}

bool SyncRuntime::tryAcquireHandleSlot() {
    size_t limit = nevaarize::maxHandleLimit();
    if (limit == 0) {
        liveHandles.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    size_t current = liveHandles.load(std::memory_order_acquire);
    while (current < limit) {
        if (liveHandles.compare_exchange_weak(current, current + 1,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

std::mutex& SyncRuntime::stripeFor(int64_t handle) const {
    return mapMutex.forKey(static_cast<uint64_t>(handle));
}

template <typename T>
std::shared_ptr<T> SyncRuntime::lookup(const std::unordered_map<int64_t, std::shared_ptr<T>>& table,
                                       int64_t handle) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = table.find(handle);
    return it == table.end() ? nullptr : it->second;
}

int64_t SyncRuntime::mutexCreate() {
    auto entry = std::make_shared<MutexEntry>();
    if (!tryAcquireHandleSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    mutexes.emplace(handle, std::move(entry));
    return handle;
}

int64_t SyncRuntime::mutexLock(int64_t handle) {
    auto entry = lookup(mutexes, handle);
    if (!entry) return 0;
    entry->mutex.lock();
    entry->locked.store(true);
    return 1;
}

int64_t SyncRuntime::mutexUnlock(int64_t handle) {
    auto entry = lookup(mutexes, handle);
    if (!entry) return 0;
    if (!entry->locked.exchange(false)) return 0;
    entry->mutex.unlock();
    return 1;
}

int64_t SyncRuntime::mutexFree(int64_t handle) {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = mutexes.find(handle);
    if (it == mutexes.end()) return 0;
    if (it->second->locked.load()) return 0;
    mutexes.erase(it);
    liveHandles.fetch_sub(1, std::memory_order_release);
    return 1;
}

int64_t SyncRuntime::mutexIsLocked(int64_t handle) {
    auto entry = lookup(mutexes, handle);
    return entry && entry->locked.load() ? 1 : 0;
}

int64_t SyncRuntime::semCreate(int64_t initial) {
    if (initial < 0) initial = 0;
    auto entry = std::make_shared<SemEntry>();
    entry->count = initial;
    if (!tryAcquireHandleSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    semaphores.emplace(handle, std::move(entry));
    return handle;
}

int64_t SyncRuntime::semWait(int64_t handle) {
    auto entry = lookup(semaphores, handle);
    if (!entry) return 0;
    std::unique_lock<std::mutex> lock(entry->mutex);
    entry->cv.wait(lock, [&]() { return entry->closed || entry->count > 0; });
    if (entry->closed) return 0;
    --entry->count;
    return 1;
}

int64_t SyncRuntime::semPost(int64_t handle) {
    auto entry = lookup(semaphores, handle);
    if (!entry) return 0;
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        if (entry->closed) return 0;
        ++entry->count;
    }
    entry->cv.notify_one();
    return 1;
}

int64_t SyncRuntime::semFree(int64_t handle) {
    std::shared_ptr<SemEntry> entry;
    {
        std::lock_guard<std::mutex> lock(stripeFor(handle));
        auto it = semaphores.find(handle);
        if (it == semaphores.end()) return 0;
        entry = it->second;
        semaphores.erase(it);
        liveHandles.fetch_sub(1, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        entry->closed = true;
    }
    entry->cv.notify_all();
    return 1;
}

int64_t SyncRuntime::channelCreate(int64_t capacity) {
    if (capacity < 0) capacity = 0;
    auto entry = std::make_shared<ChannelEntry>();
    entry->capacity = static_cast<size_t>(capacity);
    if (!tryAcquireHandleSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    channels.emplace(handle, std::move(entry));
    return handle;
}

int64_t SyncRuntime::channelSend(int64_t handle, int64_t value) {
    auto entry = lookup(channels, handle);
    if (!entry) return 0;
    std::unique_lock<std::mutex> lock(entry->mutex);
    entry->notFull.wait(lock, [&]() {
        return entry->closed || entry->capacity == 0 || entry->queue.size() < entry->capacity;
    });
    if (entry->closed) return 0;
    entry->queue.push_back(value);
    entry->notEmpty.notify_one();
    return 1;
}

std::pair<bool, int64_t> SyncRuntime::channelRecv(int64_t handle, bool blocking) {
    auto entry = lookup(channels, handle);
    if (!entry) return {false, 0};
    std::unique_lock<std::mutex> lock(entry->mutex);
    if (blocking) {
        entry->notEmpty.wait(lock, [&]() { return entry->closed || !entry->queue.empty(); });
    }
    if (entry->queue.empty()) return {false, 0};
    int64_t value = entry->queue.front();
    entry->queue.pop_front();
    entry->notFull.notify_one();
    return {true, value};
}

int64_t SyncRuntime::channelClose(int64_t handle) {
    auto entry = lookup(channels, handle);
    if (!entry) return 0;
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        entry->closed = true;
    }
    entry->notEmpty.notify_all();
    entry->notFull.notify_all();
    return 1;
}

int64_t SyncRuntime::channelFree(int64_t handle) {
    std::shared_ptr<ChannelEntry> entry;
    {
        std::lock_guard<std::mutex> lock(stripeFor(handle));
        auto it = channels.find(handle);
        if (it == channels.end()) return 0;
        entry = it->second;
        channels.erase(it);
        liveHandles.fetch_sub(1, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        entry->closed = true;
    }
    entry->notEmpty.notify_all();
    entry->notFull.notify_all();
    return 1;
}

int64_t SyncRuntime::channelSize(int64_t handle) {
    auto entry = lookup(channels, handle);
    if (!entry) return -1;
    std::lock_guard<std::mutex> lock(entry->mutex);
    return static_cast<int64_t>(entry->queue.size());
}

int64_t SyncRuntime::cancelCreate() {
    auto entry = std::make_shared<CancelEntry>();
    if (!tryAcquireHandleSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    cancellations.emplace(handle, std::move(entry));
    return handle;
}

int64_t SyncRuntime::cancelSet(int64_t handle) {
    auto entry = lookup(cancellations, handle);
    if (!entry) return 0;
    entry->cancelled.store(true);
    return 1;
}

int64_t SyncRuntime::cancelIsSet(int64_t handle) {
    auto entry = lookup(cancellations, handle);
    return entry && entry->cancelled.load() ? 1 : 0;
}

int64_t SyncRuntime::cancelFree(int64_t handle) {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    bool removed = cancellations.erase(handle) > 0;
    if (removed) liveHandles.fetch_sub(1, std::memory_order_release);
    return removed ? 1 : 0;
}

int64_t SyncRuntime::atomicCreate(int64_t initial) {
    auto entry = std::make_shared<AtomicEntry>();
    entry->value.store(initial);
    if (!tryAcquireHandleSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    atomics.emplace(handle, std::move(entry));
    return handle;
}

int64_t SyncRuntime::atomicAdd(int64_t handle, int64_t delta) {
    auto entry = lookup(atomics, handle);
    if (!entry) return 0;
    return entry->value.fetch_add(delta) + delta;
}

int64_t SyncRuntime::atomicGet(int64_t handle) {
    auto entry = lookup(atomics, handle);
    return entry ? entry->value.load() : 0;
}

int64_t SyncRuntime::atomicSet(int64_t handle, int64_t value) {
    auto entry = lookup(atomics, handle);
    if (!entry) return 0;
    entry->value.store(value);
    return value;
}

int64_t SyncRuntime::atomicCompareSwap(int64_t handle, int64_t expected, int64_t desired) {
    auto entry = lookup(atomics, handle);
    if (!entry) return 0;
    int64_t current = expected;
    return entry->value.compare_exchange_strong(current, desired) ? 1 : 0;
}

int64_t SyncRuntime::rwlockCreate() {
    auto entry = std::make_shared<RwLockEntry>();
    if (!tryAcquireHandleSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    rwlocks.emplace(handle, std::move(entry));
    return handle;
}

int64_t SyncRuntime::rwlockLockRead(int64_t handle) {
    auto entry = lookup(rwlocks, handle);
    if (!entry) return 0;
    entry->mutex.lock_shared();
    entry->readers.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

int64_t SyncRuntime::rwlockLockWrite(int64_t handle) {
    auto entry = lookup(rwlocks, handle);
    if (!entry) return 0;
    entry->mutex.lock();
    entry->writer.store(true, std::memory_order_release);
    return 1;
}

int64_t SyncRuntime::rwlockUnlockRead(int64_t handle) {
    auto entry = lookup(rwlocks, handle);
    if (!entry) return 0;
    int64_t current = entry->readers.load(std::memory_order_acquire);
    while (current > 0) {
        if (entry->readers.compare_exchange_weak(
                current, current - 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
            entry->mutex.unlock_shared();
            return 1;
        }
    }
    return 0;
}

int64_t SyncRuntime::rwlockUnlockWrite(int64_t handle) {
    auto entry = lookup(rwlocks, handle);
    if (!entry) return 0;
    if (!entry->writer.exchange(false, std::memory_order_acq_rel)) return 0;
    entry->mutex.unlock();
    return 1;
}

int64_t SyncRuntime::rwlockFree(int64_t handle) {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = rwlocks.find(handle);
    if (it == rwlocks.end()) return 0;
    if (it->second->readers.load(std::memory_order_acquire) != 0 ||
        it->second->writer.load(std::memory_order_acquire)) {
        return 0;
    }
    rwlocks.erase(it);
    liveHandles.fetch_sub(1, std::memory_order_release);
    return 1;
}

int64_t SyncRuntime::rwlockIsLocked(int64_t handle) {
    auto entry = lookup(rwlocks, handle);
    if (!entry) return 0;
    return (entry->readers.load(std::memory_order_acquire) > 0 ||
            entry->writer.load(std::memory_order_acquire)) ? 1 : 0;
}

int64_t SyncRuntime::waitGroupCreate() {
    auto entry = std::make_shared<WaitGroupEntry>();
    if (!tryAcquireHandleSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    waitGroups.emplace(handle, std::move(entry));
    return handle;
}

int64_t SyncRuntime::waitGroupAdd(int64_t handle, int64_t delta) {
    auto entry = lookup(waitGroups, handle);
    if (!entry) return 0;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closed) return 0;
    if (delta < 0) {
        if (delta < -entry->count) return 0;
    } else if (delta > 0 && entry->count > std::numeric_limits<int64_t>::max() - delta) {
        return 0;
    }
    entry->count += delta;
    if (entry->count == 0) entry->cv.notify_all();
    return 1;
}

int64_t SyncRuntime::waitGroupDone(int64_t handle) {
    auto entry = lookup(waitGroups, handle);
    if (!entry) return 0;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closed || entry->count <= 0) return 0;
    --entry->count;
    if (entry->count == 0) entry->cv.notify_all();
    return 1;
}

int64_t SyncRuntime::waitGroupWait(int64_t handle) {
    auto entry = lookup(waitGroups, handle);
    if (!entry) return 0;
    std::unique_lock<std::mutex> lock(entry->mutex);
    entry->cv.wait(lock, [&]() { return entry->closed || entry->count == 0; });
    return (!entry->closed && entry->count == 0) ? 1 : 0;
}

int64_t SyncRuntime::waitGroupCount(int64_t handle) {
    auto entry = lookup(waitGroups, handle);
    if (!entry) return -1;
    std::lock_guard<std::mutex> lock(entry->mutex);
    return entry->count;
}

int64_t SyncRuntime::waitGroupFree(int64_t handle) {
    std::shared_ptr<WaitGroupEntry> entry;
    {
        std::lock_guard<std::mutex> lock(stripeFor(handle));
        auto it = waitGroups.find(handle);
        if (it == waitGroups.end()) return 0;
        entry = it->second;
        waitGroups.erase(it);
        liveHandles.fetch_sub(1, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        entry->closed = true;
    }
    entry->cv.notify_all();
    return 1;
}

} // namespace stdlib
} // namespace nevaarize
