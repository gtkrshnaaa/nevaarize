#include "buffer.hpp"
#include "runtime_policy.hpp"

#include <cstdlib>
#include <limits>

namespace nevaarize {
namespace stdlib {

namespace {

inline bool exceedsConfiguredLimit(size_t value, size_t limit) {
    return limit != 0 && value > limit;
}

} // namespace

BufferManager& BufferManager::instance() {
    static BufferManager manager;
    return manager;
}

BufferManager::BufferManager()
    : totalCapacity(0) {}

bool BufferManager::exceedsLimitLocked(size_t nextSize) const {
    size_t maxBufferBytes = nevaarize::bufferMaxBytesLimit();
    size_t maxTotalBytes = nevaarize::bufferMaxTotalBytesLimit();
    if (exceedsConfiguredLimit(nextSize, maxBufferBytes)) return true;
    if (maxTotalBytes != 0 && (totalCapacity > maxTotalBytes || nextSize > maxTotalBytes - totalCapacity)) {
        return true;
    }
    return false;
}

bool BufferManager::tryAcquireBufferSlot() {
    size_t limit = nevaarize::maxHandleLimit();
    if (limit == 0) {
        activeBuffers.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    size_t current = activeBuffers.load(std::memory_order_acquire);
    while (current < limit) {
        if (activeBuffers.compare_exchange_weak(current, current + 1,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

std::mutex& BufferManager::stripeFor(int64_t handle) const {
    return mutex.forKey(static_cast<uint64_t>(handle));
}

int64_t BufferManager::create(int64_t initialCapacity) {
    if (initialCapacity < 0) initialCapacity = 0;
    size_t capacity = static_cast<size_t>(initialCapacity);
    size_t maxBufferBytes = nevaarize::bufferMaxBytesLimit();
    size_t maxTotalBytes = nevaarize::bufferMaxTotalBytesLimit();
    if (exceedsConfiguredLimit(capacity, maxBufferBytes)) return -1;
    if (!tryAcquireBufferSlot()) return -1;
    std::string buf;
    if (capacity > 0) {
        try {
            buf.reserve(capacity);
        } catch (...) {
            activeBuffers.fetch_sub(1, std::memory_order_release);
            return -1;
        }
    }
    {
        std::lock_guard<std::mutex> accountingLock(accountingMutex);
        if (exceedsConfiguredLimit(buf.capacity(), maxBufferBytes) ||
            (maxTotalBytes != 0 && (totalCapacity > maxTotalBytes ||
             buf.capacity() > maxTotalBytes - totalCapacity))) {
            activeBuffers.fetch_sub(1, std::memory_order_release);
            return -1;
        }
        totalCapacity += buf.capacity();
    }
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    buffers.emplace(handle, std::move(buf));
    structureEpoch.fetch_add(1, std::memory_order_release);
    return handle;
}

int64_t BufferManager::release(int64_t handle) {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = buffers.find(handle);
    if (it == buffers.end()) return 0;
    size_t capacity = it->second.capacity();
    buffers.erase(it);
    structureEpoch.fetch_add(1, std::memory_order_release);
    {
        std::lock_guard<std::mutex> accountingLock(accountingMutex);
        totalCapacity -= capacity;
    }
    activeBuffers.fetch_sub(1, std::memory_order_release);
    return 1;
}

int64_t BufferManager::clear(int64_t handle) {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = buffers.find(handle);
    if (it == buffers.end()) return -1;
    it->second.clear();
    return 0;
}

int64_t BufferManager::reserve(int64_t handle, int64_t capacity) {
    if (capacity < 0) return -1;
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = buffers.find(handle);
    if (it == buffers.end()) return -1;
    size_t requested = static_cast<size_t>(capacity);
    size_t maxBufferBytes = nevaarize::bufferMaxBytesLimit();
    size_t maxTotalBytes = nevaarize::bufferMaxTotalBytesLimit();
    if (exceedsConfiguredLimit(requested, maxBufferBytes)) return -1;
    size_t oldCapacity = it->second.capacity();
    size_t delta = requested > oldCapacity ? requested - oldCapacity : 0;
    {
        std::lock_guard<std::mutex> accountingLock(accountingMutex);
        if (maxTotalBytes != 0 && (delta > maxTotalBytes || totalCapacity > maxTotalBytes - delta)) return -1;
        try {
            it->second.reserve(requested);
        } catch (...) {
            return -1;
        }
        size_t newCapacity = it->second.capacity();
        if (newCapacity > oldCapacity) totalCapacity += newCapacity - oldCapacity;
        return static_cast<int64_t>(newCapacity);
    }
}

struct BufferLookupCache {
    uint64_t epoch = 0;
    int64_t handle = 0;
    std::string* ptr = nullptr;
};

int64_t BufferManager::appendBytes(int64_t handle, const char* data, size_t length) {
    if (!data && length > 0) return -1;
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    thread_local BufferLookupCache cache;
    std::string* cached = nullptr;
    uint64_t epoch = structureEpoch.load(std::memory_order_acquire);
    if (cache.epoch == epoch && cache.handle == handle && cache.ptr) {
        cached = cache.ptr;
    } else {
        auto it = buffers.find(handle);
        if (it == buffers.end()) return -1;
        cached = &it->second;
        cache.epoch = epoch;
        cache.handle = handle;
        cache.ptr = cached;
    }
    std::string& buf = *cached;
    size_t maxBufferBytes = nevaarize::bufferMaxBytesLimit();
    size_t maxTotalBytes = nevaarize::bufferMaxTotalBytesLimit();
    if (maxBufferBytes != 0 && (length > maxBufferBytes || buf.size() > maxBufferBytes - length)) return -1;
    if (length > std::numeric_limits<size_t>::max() - buf.size()) return -1;
    size_t nextSize = buf.size() + length;
    if (exceedsConfiguredLimit(nextSize, maxBufferBytes)) return -1;
    size_t oldCapacity = buf.capacity();
    if (nextSize > oldCapacity) {
        size_t projected = nextSize;
        if (oldCapacity > 0 && oldCapacity <= (std::numeric_limits<size_t>::max() / 2)) {
            size_t doubled = oldCapacity * 2;
            if (doubled > projected) projected = doubled;
        }
        if (maxBufferBytes != 0 && projected > maxBufferBytes) projected = maxBufferBytes;
        if (projected < nextSize) return -1;
        size_t delta = projected - oldCapacity;
        std::lock_guard<std::mutex> accountingLock(accountingMutex);
        if (maxTotalBytes != 0 && (totalCapacity > maxTotalBytes || delta > maxTotalBytes - totalCapacity)) return -1;
        try {
            buf.reserve(projected);
        } catch (...) {
            return -1;
        }
        totalCapacity += buf.capacity() - oldCapacity;
    }
    try {
        buf.append(data, length);
    } catch (...) {
        return -1;
    }
    return static_cast<int64_t>(buf.size());
}

int64_t BufferManager::appendChar(int64_t handle, int64_t codepoint) {
    if (codepoint < 0 || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
        return -1;
    }
    char encoded[4];
    size_t length = 0;
    if (codepoint <= 0x7F) {
        encoded[0] = static_cast<char>(codepoint);
        length = 1;
    } else if (codepoint <= 0x7FF) {
        encoded[0] = static_cast<char>(0xC0 | (codepoint >> 6));
        encoded[1] = static_cast<char>(0x80 | (codepoint & 0x3F));
        length = 2;
    } else if (codepoint <= 0xFFFF) {
        encoded[0] = static_cast<char>(0xE0 | (codepoint >> 12));
        encoded[1] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
        encoded[2] = static_cast<char>(0x80 | (codepoint & 0x3F));
        length = 3;
    } else {
        encoded[0] = static_cast<char>(0xF0 | (codepoint >> 18));
        encoded[1] = static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
        encoded[2] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
        encoded[3] = static_cast<char>(0x80 | (codepoint & 0x3F));
        length = 4;
    }
    return appendBytes(handle, encoded, length);
}

int64_t BufferManager::appendLine(int64_t handle) {
    return appendBytes(handle, "\n", 1);
}

int64_t BufferManager::appendSpaces(int64_t handle, int64_t count) {
    if (count <= 0) {
        return length(handle);
    }
    size_t maxBufferBytes = nevaarize::bufferMaxBytesLimit();
    if (maxBufferBytes != 0 && count > static_cast<int64_t>(maxBufferBytes)) return -1;
    static const size_t chunk = 256;
    char spaces[chunk];
    for (size_t i = 0; i < chunk; ++i) spaces[i] = ' ';
    int64_t remaining = count;
    int64_t last = -1;
    while (remaining > 0) {
        size_t take = remaining > static_cast<int64_t>(chunk) ? chunk : static_cast<size_t>(remaining);
        last = appendBytes(handle, spaces, take);
        if (last < 0) return -1;
        remaining -= static_cast<int64_t>(take);
    }
    return last;
}

int64_t BufferManager::length(int64_t handle) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = buffers.find(handle);
    if (it == buffers.end()) return -1;
    return static_cast<int64_t>(it->second.size());
}

int64_t BufferManager::capacity(int64_t handle) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = buffers.find(handle);
    if (it == buffers.end()) return -1;
    return static_cast<int64_t>(it->second.capacity());
}

int64_t BufferManager::getByte(int64_t handle, int64_t index) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = buffers.find(handle);
    if (it == buffers.end()) return -1;
    const std::string& buf = it->second;
    if (index < 0 || static_cast<size_t>(index) >= buf.size()) return -1;
    return static_cast<int64_t>(static_cast<unsigned char>(buf[static_cast<size_t>(index)]));
}

bool BufferManager::copyToString(int64_t handle, std::string& out) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = buffers.find(handle);
    if (it == buffers.end()) {
        out.clear();
        return false;
    }
    out = it->second;
    return true;
}

int64_t BufferManager::activeCount() const {
    return static_cast<int64_t>(activeBuffers.load(std::memory_order_acquire));
}

int64_t BufferManager::maxBytes() const {
    return static_cast<int64_t>(nevaarize::bufferMaxBytesLimit());
}

} // namespace stdlib
} // namespace nevaarize
