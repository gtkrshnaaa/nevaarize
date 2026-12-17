#include "sync.hpp"
#include "runtime_policy.hpp"

namespace nevaarize {
namespace stdlib {

SyncRuntime& SyncRuntime::instance() {
    static SyncRuntime runtime;
    return runtime;
}

bool SyncRuntime::capacityAvailable(size_t totalHandles) const {
    size_t limit = nevaarize::maxHandleLimit();
    return limit == 0 || totalHandles < limit;
}

template <typename T>
std::shared_ptr<T> SyncRuntime::lookup(const std::unordered_map<int64_t, std::shared_ptr<T>>& table,
                                       int64_t handle) const {
    std::lock_guard<std::mutex> lock(mapMutex);
    auto it = table.find(handle);
    return it == table.end() ? nullptr : it->second;
}

int64_t SyncRuntime::mutexCreate() {
    auto entry = std::make_shared<MutexEntry>();
    std::lock_guard<std::mutex> lock(mapMutex);
    if (!capacityAvailable(mutexes.size() + semaphores.size() + channels.size() +
                           cancellations.size() + atomics.size())) return -1;
    int64_t handle = nextHandle++;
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
    std::lock_guard<std::mutex> lock(mapMutex);
    auto it = mutexes.find(handle);
    if (it == mutexes.end()) return 0;
    if (it->second->locked.load()) return 0;
    mutexes.erase(it);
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
    std::lock_guard<std::mutex> lock(mapMutex);
    if (!capacityAvailable(mutexes.size() + semaphores.size() + channels.size() +
                           cancellations.size() + atomics.size())) return -1;
    int64_t handle = nextHandle++;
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
        std::lock_guard<std::mutex> lock(mapMutex);
        auto it = semaphores.find(handle);
        if (it == semaphores.end()) return 0;
        entry = it->second;
        semaphores.erase(it);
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
    std::lock_guard<std::mutex> lock(mapMutex);
    if (!capacityAvailable(mutexes.size() + semaphores.size() + channels.size() +
                           cancellations.size() + atomics.size())) return -1;
    int64_t handle = nextHandle++;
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
        std::lock_guard<std::mutex> lock(mapMutex);
        auto it = channels.find(handle);
        if (it == channels.end()) return 0;
        entry = it->second;
        channels.erase(it);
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
    std::lock_guard<std::mutex> lock(mapMutex);
    if (!capacityAvailable(mutexes.size() + semaphores.size() + channels.size() +
                           cancellations.size() + atomics.size())) return -1;
    int64_t handle = nextHandle++;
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
    std::lock_guard<std::mutex> lock(mapMutex);
    return cancellations.erase(handle) > 0 ? 1 : 0;
}

int64_t SyncRuntime::atomicCreate(int64_t initial) {
    auto entry = std::make_shared<AtomicEntry>();
    entry->value.store(initial);
    std::lock_guard<std::mutex> lock(mapMutex);
    if (!capacityAvailable(mutexes.size() + semaphores.size() + channels.size() +
                           cancellations.size() + atomics.size())) return -1;
    int64_t handle = nextHandle++;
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

} // namespace stdlib
} // namespace nevaarize
