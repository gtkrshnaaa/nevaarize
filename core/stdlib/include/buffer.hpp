#ifndef NEVAARIZE_STDLIB_BUFFER_HPP
#define NEVAARIZE_STDLIB_BUFFER_HPP

#include <atomic>
#include <cstdint>
#include "shardedMutex.hpp"
#include <cstddef>
#include <mutex>
#include <string>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

// Mutable byte buffer manager used by the stdlib buffer module.
// Handles are opaque positive integers; buffers live in native memory and are
// released explicitly or at process shutdown.
class BufferManager {
public:
    static BufferManager& instance();

    int64_t create(int64_t initialCapacity);
    int64_t release(int64_t handle);
    int64_t clear(int64_t handle);
    int64_t reserve(int64_t handle, int64_t capacity);
    int64_t appendBytes(int64_t handle, const char* data, size_t length);
    int64_t appendChar(int64_t handle, int64_t codepoint);
    int64_t appendLine(int64_t handle);
    int64_t appendSpaces(int64_t handle, int64_t count);
    int64_t length(int64_t handle) const;
    int64_t capacity(int64_t handle) const;
    int64_t getByte(int64_t handle, int64_t index) const;
    bool copyToString(int64_t handle, std::string& out) const;
    int64_t activeCount() const;
    int64_t maxBytes() const;

private:
    BufferManager();
    bool exceedsLimitLocked(size_t nextSize) const;
    bool tryAcquireBufferSlot();
    std::mutex& stripeFor(int64_t handle) const;

    mutable nevaarize::ShardedMutex mutex;
    std::mutex accountingMutex;
    std::unordered_map<int64_t, std::string> buffers;
    std::atomic<int64_t> nextHandle{1};
    std::atomic<size_t> activeBuffers{0};
    size_t maxBufferBytes;
    size_t maxTotalBytes;
    size_t totalCapacity;
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_BUFFER_HPP
