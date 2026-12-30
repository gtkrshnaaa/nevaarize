/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * baremetal.hpp - Linux x86-64 virtual memory, CPU scheduling, kernel events,
 * and zero-copy I/O runtime with deterministic bounds, alignment, W^X, and
 * capability enforcement.
 */

#ifndef NEVAARIZE_STDLIB_BAREMETAL_HPP
#define NEVAARIZE_STDLIB_BAREMETAL_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nevaarize {
namespace stdlib {

struct RlimitInfo {
    bool ok = false;
    int64_t soft = -1;
    int64_t hard = -1;
};

class BaremetalRuntime {
public:
    static BaremetalRuntime& instance();

    // Phase 1: Virtual memory and typed raw region access
    int64_t mmapRegion(int64_t size, int64_t protFlags);
    int64_t munmapRegion(int64_t handle);
    int64_t mprotectRegion(int64_t handle, int64_t protFlags);
    int64_t mmapExec(int64_t size);
    int64_t protectRx(int64_t handle);
    int64_t protectRw(int64_t handle);
    int64_t munmapExec(int64_t handle);
    int64_t callFn0(int64_t handle) const;
    int64_t callFn1(int64_t handle, int64_t a0) const;
    int64_t callFn2(int64_t handle, int64_t a0, int64_t a1) const;
    int64_t callFn3(int64_t handle, int64_t a0, int64_t a1, int64_t a2) const;
    int64_t callFn4(int64_t handle, int64_t a0, int64_t a1, int64_t a2, int64_t a3) const;
    int64_t madviseRegion(int64_t handle, int64_t advice);
    int64_t memfdCreate(const std::string& name);
    int64_t regionSize(int64_t handle) const;

    int64_t readByte(int64_t handle, int64_t offset) const;
    int64_t writeByte(int64_t handle, int64_t offset, int64_t value);
    int64_t readI32(int64_t handle, int64_t offset) const;
    int64_t writeI32(int64_t handle, int64_t offset, int64_t value);
    int64_t readU32(int64_t handle, int64_t offset) const;
    int64_t writeU32(int64_t handle, int64_t offset, int64_t value);
    int64_t readU64(int64_t handle, int64_t offset) const;
    int64_t writeU64(int64_t handle, int64_t offset, int64_t value);
    int64_t readI64(int64_t handle, int64_t offset) const;
    int64_t writeI64(int64_t handle, int64_t offset, int64_t value);
    double readF32(int64_t handle, int64_t offset) const;
    int64_t writeF32(int64_t handle, int64_t offset, double value);
    double readF64(int64_t handle, int64_t offset) const;
    int64_t writeF64(int64_t handle, int64_t offset, double value);

    int64_t zeroRegion(int64_t handle);
    int64_t fillRegion(int64_t handle, int64_t offset, int64_t length, int64_t byteValue);
    int64_t copyRegion(int64_t dstHandle, int64_t dstOffset, int64_t srcHandle, int64_t srcOffset, int64_t length);
    int64_t writeBytes(int64_t handle, int64_t offset, const std::string& data);
    std::string readBytes(int64_t handle, int64_t offset, int64_t length) const;

    // Phase 2: CPU, scheduler, and kernel introspection
    int64_t pageSize() const;
    int64_t cpuCount() const;
    int64_t cpuCacheLine() const;
    int64_t numaNodes() const;
    std::vector<int64_t> getAffinity() const;
    int64_t setAffinity(const std::vector<int64_t>& cpus);
    int64_t yieldCpu() const;
    int64_t monotonicNs() const;
    int64_t monotonicRawNs() const;
    int64_t realtimeNs() const;
    int64_t sleepNs(int64_t durationNs) const;
    RlimitInfo getRlimit(int64_t resource) const;
    int64_t setRlimit(int64_t resource, int64_t soft, int64_t hard);
    int64_t lastErrno() const;
    std::string errnoName(int64_t code) const;

    // Phase 3: Kernel events and zero-copy I/O
    int64_t eventfdCreate(int64_t initial, int64_t flags);
    int64_t eventfdWrite(int64_t handle, int64_t value);
    int64_t eventfdRead(int64_t handle);
    int64_t timerfdCreate(int64_t intervalMs);
    int64_t timerfdDrain(int64_t handle);
    int64_t signalfdCreate(int64_t sigNum);
    int64_t epollCreate();
    int64_t epollCtl(int64_t epHandle, int64_t op, int64_t fdHandle, int64_t events);
    std::vector<int64_t> epollWait(int64_t epHandle, int64_t timeoutMs);
    std::vector<int64_t> pipePair();
    int64_t writeFd(int64_t handle, const std::string& data);
    std::string readFd(int64_t handle, int64_t maxBytes);
    int64_t sendfileZeroCopy(int64_t outHandle, int64_t inHandle, int64_t count);
    int64_t spliceZeroCopy(int64_t inHandle, int64_t outHandle, int64_t count);
    int64_t ftruncateFd(int64_t handle, int64_t length);
    int64_t lseekFd(int64_t handle, int64_t offset, int64_t whence);
    int64_t closeFd(int64_t handle);

    int64_t activeRegionCount() const;
    int64_t activeFdCount() const;

private:
    struct Region {
        void* ptr = nullptr;
        size_t size = 0;
        int prot = 0;
    };

    BaremetalRuntime() = default;
    ~BaremetalRuntime();

    bool canRead() const;
    bool canWrite() const;
    int64_t trackFd(int fd);
    int lookupFd(int64_t handle) const;
    bool validateRead(const Region& reg, int64_t offset, size_t width, size_t align) const;
    bool validateWrite(const Region& reg, int64_t offset, size_t width, size_t align) const;

    mutable std::shared_mutex mutex;
    std::unordered_map<int64_t, Region> regions;
    std::unordered_map<int64_t, int> fds;
    std::atomic<int64_t> nextRegionHandle{1};
    std::atomic<int64_t> nextFdHandle{1};
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_BAREMETAL_HPP
