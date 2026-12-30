#include "baremetal.hpp"
#include "harness.hpp"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <limits>
#include <sched.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace nevaarize {
namespace stdlib {

namespace {

constexpr int kEfdCloexec = 02000000;
constexpr int kEfdNonblock = 00004000;
constexpr int kEfdSemaphore = 00000001;
constexpr int kTfdCloexec = 02000000;
constexpr int kTfdNonblock = 00004000;
constexpr int kSfdCloexec = 02000000;
constexpr int kSfdNonblock = 00004000;
constexpr unsigned int kSpliceFMove = 1u;

thread_local int g_lastErrno = 0;

struct KernelItimerspec {
    struct timespec it_interval;
    struct timespec it_value;
};

constexpr size_t kMaxMappingBytes = 256ull * 1024ull * 1024ull;
constexpr int64_t kMaxHandles = 4096;

int sanitizeProtFlags(int64_t raw) {
    int prot = 0;
    if (raw & 1) prot |= PROT_READ;
    if (raw & 2) prot |= PROT_WRITE;
    if (raw & 4) prot |= PROT_EXEC;
    return prot;
}

bool isValidWx(int prot) {
    return !((prot & PROT_WRITE) && (prot & PROT_EXEC));
}

int mapAdvice(int64_t advice) {
    switch (advice) {
        case 0: return MADV_NORMAL;
        case 1: return MADV_RANDOM;
        case 2: return MADV_SEQUENTIAL;
        case 3: return MADV_WILLNEED;
        case 4: return MADV_DONTNEED;
        default: return -1;
    }
}

} // namespace

BaremetalRuntime& BaremetalRuntime::instance() {
    static BaremetalRuntime runtime;
    return runtime;
}

BaremetalRuntime::~BaremetalRuntime() {
    std::unique_lock<std::shared_mutex> lock(mutex);
    for (auto& [handle, reg] : regions) {
        if (reg.ptr && reg.size > 0) {
            ::munmap(reg.ptr, reg.size);
        }
    }
    regions.clear();
    for (auto& [handle, fd] : fds) {
        if (fd >= 0) ::close(fd);
    }
    fds.clear();
}

bool BaremetalRuntime::canRead() const {
    return HarnessRuntime::instance().hasCapability(CAP_FS_READ);
}

bool BaremetalRuntime::canWrite() const {
    return HarnessRuntime::instance().hasCapability(CAP_FS_WRITE);
}

int64_t BaremetalRuntime::trackFd(int fd) {
    if (fd < 0) return -1;
    std::unique_lock<std::shared_mutex> lock(mutex);
    if (static_cast<int64_t>(fds.size()) >= kMaxHandles) {
        ::close(fd);
        return -1;
    }
    int64_t handle = nextFdHandle.fetch_add(1, std::memory_order_relaxed);
    fds[handle] = fd;
    return handle;
}

int BaremetalRuntime::lookupFd(int64_t handle) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = fds.find(handle);
    return it == fds.end() ? -1 : it->second;
}

bool BaremetalRuntime::validateRead(const Region& reg, int64_t offset, size_t width, size_t align) const {
    if (!reg.ptr || !(reg.prot & PROT_READ) || offset < 0) return false;
    size_t uoff = static_cast<size_t>(offset);
    if ((uoff % align) != 0) return false;
    return uoff <= reg.size && width <= reg.size - uoff;
}

bool BaremetalRuntime::validateWrite(const Region& reg, int64_t offset, size_t width, size_t align) const {
    if (!reg.ptr || !(reg.prot & PROT_WRITE) || offset < 0) return false;
    size_t uoff = static_cast<size_t>(offset);
    if ((uoff % align) != 0) return false;
    return uoff <= reg.size && width <= reg.size - uoff;
}

int64_t BaremetalRuntime::mmapRegion(int64_t size, int64_t protFlags) {
    if (!canWrite() || size <= 0) return -1;
    size_t usize = static_cast<size_t>(size);
    if (usize > kMaxMappingBytes) return -1;
    int prot = sanitizeProtFlags(protFlags);
    if (!isValidWx(prot)) return -1;
    void* ptr = ::mmap(nullptr, usize, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ptr == MAP_FAILED) {
        g_lastErrno = errno;
        return -1;
    }
    std::unique_lock<std::shared_mutex> lock(mutex);
    if (static_cast<int64_t>(regions.size()) >= kMaxHandles) {
        ::munmap(ptr, usize);
        return -1;
    }
    int64_t handle = nextRegionHandle.fetch_add(1, std::memory_order_relaxed);
    regions[handle] = Region{ptr, usize, prot};
    return handle;
}

int64_t BaremetalRuntime::munmapRegion(int64_t handle) {
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end()) return 0;
    int rc = ::munmap(it->second.ptr, it->second.size);
    if (rc != 0) g_lastErrno = errno;
    regions.erase(it);
    return rc == 0 ? 1 : 0;
}

int64_t BaremetalRuntime::mprotectRegion(int64_t handle, int64_t protFlags) {
    if (!canWrite()) return 0;
    int prot = sanitizeProtFlags(protFlags);
    if (!isValidWx(prot)) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end()) return 0;
    if (::mprotect(it->second.ptr, it->second.size, prot) != 0) {
        g_lastErrno = errno;
        return 0;
    }
    it->second.prot = prot;
    return 1;
}

int64_t BaremetalRuntime::mmapExec(int64_t size) {
    return mmapRegion(size, 3); // PROT_READ | PROT_WRITE (caller flips to RX via protectRx)
}

int64_t BaremetalRuntime::protectRx(int64_t handle) {
    return mprotectRegion(handle, 5); // PROT_READ | PROT_EXEC (W^X enforced)
}

int64_t BaremetalRuntime::protectRw(int64_t handle) {
    return mprotectRegion(handle, 3); // PROT_READ | PROT_WRITE (W^X enforced)
}

int64_t BaremetalRuntime::munmapExec(int64_t handle) {
    return munmapRegion(handle);
}

int64_t BaremetalRuntime::callFn0(int64_t handle) const {
    void* ptr = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(mutex);
        auto it = regions.find(handle);
        if (it == regions.end() || !it->second.ptr ||
            !(it->second.prot & PROT_EXEC) || (it->second.prot & PROT_WRITE)) {
            return 0;
        }
        ptr = it->second.ptr;
    }
    using Fn0 = int64_t (*)();
    Fn0 fn = nullptr;
    std::memcpy(&fn, &ptr, sizeof(fn));
    return fn();
}

int64_t BaremetalRuntime::callFn1(int64_t handle, int64_t a0) const {
    void* ptr = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(mutex);
        auto it = regions.find(handle);
        if (it == regions.end() || !it->second.ptr ||
            !(it->second.prot & PROT_EXEC) || (it->second.prot & PROT_WRITE)) {
            return 0;
        }
        ptr = it->second.ptr;
    }
    using Fn1 = int64_t (*)(int64_t);
    Fn1 fn = nullptr;
    std::memcpy(&fn, &ptr, sizeof(fn));
    return fn(a0);
}

int64_t BaremetalRuntime::callFn2(int64_t handle, int64_t a0, int64_t a1) const {
    void* ptr = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(mutex);
        auto it = regions.find(handle);
        if (it == regions.end() || !it->second.ptr ||
            !(it->second.prot & PROT_EXEC) || (it->second.prot & PROT_WRITE)) {
            return 0;
        }
        ptr = it->second.ptr;
    }
    using Fn2 = int64_t (*)(int64_t, int64_t);
    Fn2 fn = nullptr;
    std::memcpy(&fn, &ptr, sizeof(fn));
    return fn(a0, a1);
}

int64_t BaremetalRuntime::callFn3(int64_t handle, int64_t a0, int64_t a1, int64_t a2) const {
    void* ptr = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(mutex);
        auto it = regions.find(handle);
        if (it == regions.end() || !it->second.ptr ||
            !(it->second.prot & PROT_EXEC) || (it->second.prot & PROT_WRITE)) {
            return 0;
        }
        ptr = it->second.ptr;
    }
    using Fn3 = int64_t (*)(int64_t, int64_t, int64_t);
    Fn3 fn = nullptr;
    std::memcpy(&fn, &ptr, sizeof(fn));
    return fn(a0, a1, a2);
}

int64_t BaremetalRuntime::callFn4(int64_t handle, int64_t a0, int64_t a1, int64_t a2, int64_t a3) const {
    void* ptr = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(mutex);
        auto it = regions.find(handle);
        if (it == regions.end() || !it->second.ptr ||
            !(it->second.prot & PROT_EXEC) || (it->second.prot & PROT_WRITE)) {
            return 0;
        }
        ptr = it->second.ptr;
    }
    using Fn4 = int64_t (*)(int64_t, int64_t, int64_t, int64_t);
    Fn4 fn = nullptr;
    std::memcpy(&fn, &ptr, sizeof(fn));
    return fn(a0, a1, a2, a3);
}

int64_t BaremetalRuntime::madviseRegion(int64_t handle, int64_t advice) {
    int adv = mapAdvice(advice);
    if (adv < 0) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end()) return 0;
    if (::madvise(it->second.ptr, it->second.size, adv) != 0) {
        g_lastErrno = errno;
        return 0;
    }
    return 1;
}

int64_t BaremetalRuntime::memfdCreate(const std::string& name) {
    if (!canWrite()) return -1;
    std::string safeName = name.empty() ? "nvamem" : name.substr(0, 64);
    int fd = static_cast<int>(::syscall(SYS_memfd_create, safeName.c_str(), MFD_CLOEXEC));
    if (fd < 0) g_lastErrno = errno;
    return trackFd(fd);
}

int64_t BaremetalRuntime::regionSize(int64_t handle) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    return it == regions.end() ? -1 : static_cast<int64_t>(it->second.size);
}

int64_t BaremetalRuntime::readByte(int64_t handle, int64_t offset) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, 1, 1)) return -1;
    const uint8_t* p = static_cast<const uint8_t*>(it->second.ptr) + offset;
    return static_cast<int64_t>(*p);
}

int64_t BaremetalRuntime::writeByte(int64_t handle, int64_t offset, int64_t value) {
    if (value < 0 || value > 255) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, 1, 1)) return 0;
    uint8_t* p = static_cast<uint8_t*>(it->second.ptr) + offset;
    *p = static_cast<uint8_t>(value);
    return 1;
}

int64_t BaremetalRuntime::readI32(int64_t handle, int64_t offset) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(int32_t), alignof(int32_t))) return 0;
    int32_t val = 0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<int64_t>(val);
}

int64_t BaremetalRuntime::writeI32(int64_t handle, int64_t offset, int64_t value) {
    if (value < std::numeric_limits<int32_t>::min() || value > std::numeric_limits<int32_t>::max()) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(int32_t), alignof(int32_t))) return 0;
    int32_t v = static_cast<int32_t>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

int64_t BaremetalRuntime::readU32(int64_t handle, int64_t offset) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(uint32_t), alignof(uint32_t))) return -1;
    uint32_t val = 0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<int64_t>(val);
}

int64_t BaremetalRuntime::writeU32(int64_t handle, int64_t offset, int64_t value) {
    if (value < 0 || value > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(uint32_t), alignof(uint32_t))) return 0;
    uint32_t v = static_cast<uint32_t>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

int64_t BaremetalRuntime::readU64(int64_t handle, int64_t offset) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(uint64_t), alignof(uint64_t))) return -1;
    uint64_t val = 0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<int64_t>(val);
}

int64_t BaremetalRuntime::writeU64(int64_t handle, int64_t offset, int64_t value) {
    if (value < 0) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(uint64_t), alignof(uint64_t))) return 0;
    uint64_t v = static_cast<uint64_t>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

double BaremetalRuntime::readF32(int64_t handle, int64_t offset) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(float), alignof(float))) return 0.0;
    float val = 0.0f;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<double>(val);
}

int64_t BaremetalRuntime::writeF32(int64_t handle, int64_t offset, double value) {
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(float), alignof(float))) return 0;
    float v = static_cast<float>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

int64_t BaremetalRuntime::readI64(int64_t handle, int64_t offset) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(int64_t), alignof(int64_t))) return 0;
    int64_t val = 0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return val;
}

int64_t BaremetalRuntime::writeI64(int64_t handle, int64_t offset, int64_t value) {
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(int64_t), alignof(int64_t))) return 0;
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &value, sizeof(value));
    return 1;
}

double BaremetalRuntime::readF64(int64_t handle, int64_t offset) const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(double), alignof(double))) return 0.0;
    double val = 0.0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return val;
}

int64_t BaremetalRuntime::writeF64(int64_t handle, int64_t offset, double value) {
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(double), alignof(double))) return 0;
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &value, sizeof(value));
    return 1;
}

int64_t BaremetalRuntime::zeroRegion(int64_t handle) {
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !it->second.ptr || !(it->second.prot & PROT_WRITE)) return 0;
    std::memset(it->second.ptr, 0, it->second.size);
    return 1;
}

int64_t BaremetalRuntime::fillRegion(int64_t handle, int64_t offset, int64_t length, int64_t byteValue) {
    if (offset < 0 || length < 0 || byteValue < 0 || byteValue > 255) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, static_cast<size_t>(length), 1)) return 0;
    if (length > 0) {
        std::memset(static_cast<uint8_t*>(it->second.ptr) + offset, static_cast<int>(byteValue), static_cast<size_t>(length));
    }
    return 1;
}

int64_t BaremetalRuntime::copyRegion(int64_t dstHandle, int64_t dstOffset,
                                     int64_t srcHandle, int64_t srcOffset, int64_t length) {
    if (dstOffset < 0 || srcOffset < 0 || length < 0) return 0;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto dstIt = regions.find(dstHandle);
    auto srcIt = regions.find(srcHandle);
    if (dstIt == regions.end() || srcIt == regions.end()) return 0;
    size_t ulen = static_cast<size_t>(length);
    if (!validateWrite(dstIt->second, dstOffset, ulen, 1) ||
        !validateRead(srcIt->second, srcOffset, ulen, 1)) return 0;
    if (ulen > 0) {
        std::memmove(static_cast<uint8_t*>(dstIt->second.ptr) + dstOffset,
                     static_cast<const uint8_t*>(srcIt->second.ptr) + srcOffset,
                     ulen);
    }
    return length;
}

int64_t BaremetalRuntime::writeBytes(int64_t handle, int64_t offset, const std::string& data) {
    if (offset < 0) return -1;
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, data.size(), 1)) return -1;
    if (!data.empty()) {
        std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, data.data(), data.size());
    }
    return static_cast<int64_t>(data.size());
}

std::string BaremetalRuntime::readBytes(int64_t handle, int64_t offset, int64_t length) const {
    if (offset < 0 || length <= 0) return "";
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, static_cast<size_t>(length), 1)) return "";
    return std::string(reinterpret_cast<const char*>(static_cast<const uint8_t*>(it->second.ptr) + offset),
                       static_cast<size_t>(length));
}

int64_t BaremetalRuntime::pageSize() const {
    long ps = ::sysconf(_SC_PAGESIZE);
    return ps > 0 ? static_cast<int64_t>(ps) : 4096;
}

int64_t BaremetalRuntime::cpuCount() const {
    long n = ::sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? static_cast<int64_t>(n) : 1;
}

int64_t BaremetalRuntime::cpuCacheLine() const {
    int fd = ::open("/sys/devices/system/cpu/cpu0/cache/index0/coherency_line_size", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 64;
    char buf[32] = {};
    ssize_t got = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (got <= 0) return 64;
    int64_t val = 0;
    for (ssize_t i = 0; i < got && buf[i] >= '0' && buf[i] <= '9'; ++i) {
        val = val * 10 + (buf[i] - '0');
    }
    return (val >= 16 && val <= 1024) ? val : 64;
}

int64_t BaremetalRuntime::yieldCpu() const {
    return ::sched_yield() == 0 ? 1 : 0;
}

int64_t BaremetalRuntime::realtimeNs() const {
    struct timespec ts {};
    if (::clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        g_lastErrno = errno;
        return -1;
    }
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
}

int64_t BaremetalRuntime::sleepNs(int64_t durationNs) const {
    if (durationNs <= 0) return 1;
    struct timespec req {};
    req.tv_sec = durationNs / 1000000000LL;
    req.tv_nsec = durationNs % 1000000000LL;
    struct timespec rem {};
    while (::clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem) == EINTR) {
        req = rem;
    }
    return 1;
}

int64_t BaremetalRuntime::lastErrno() const {
    return static_cast<int64_t>(g_lastErrno);
}

std::string BaremetalRuntime::errnoName(int64_t code) const {
    switch (code) {
        case 0: return "OK";
        case EPERM: return "EPERM";
        case ENOENT: return "ENOENT";
        case EINTR: return "EINTR";
        case EIO: return "EIO";
        case EBADF: return "EBADF";
        case EAGAIN: return "EAGAIN";
        case ENOMEM: return "ENOMEM";
        case EACCES: return "EACCES";
        case EFAULT: return "EFAULT";
        case EBUSY: return "EBUSY";
        case EEXIST: return "EEXIST";
        case EINVAL: return "EINVAL";
        case EMFILE: return "EMFILE";
        case ENOSPC: return "ENOSPC";
        case EPIPE: return "EPIPE";
        case ERANGE: return "ERANGE";
        default: return "ERRNO";
    }
}

int64_t BaremetalRuntime::numaNodes() const {
    int fd = ::open("/sys/devices/system/node/online", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 1;
    char buf[128] = {};
    ssize_t got = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (got <= 0) return 1;
    int64_t count = 0;
    size_t i = 0;
    while (i < static_cast<size_t>(got)) {
        while (i < static_cast<size_t>(got) && (buf[i] == ',' || buf[i] == ' ' || buf[i] == '\n' || buf[i] == '\r')) ++i;
        if (i >= static_cast<size_t>(got)) break;
        int64_t a = 0;
        bool hasA = false;
        while (i < static_cast<size_t>(got) && buf[i] >= '0' && buf[i] <= '9') {
            a = a * 10 + (buf[i] - '0');
            hasA = true;
            ++i;
        }
        if (!hasA) break;
        int64_t b = a;
        if (i < static_cast<size_t>(got) && buf[i] == '-') {
            ++i;
            b = 0;
            while (i < static_cast<size_t>(got) && buf[i] >= '0' && buf[i] <= '9') {
                b = b * 10 + (buf[i] - '0');
                ++i;
            }
        }
        if (b >= a) count += (b - a + 1);
    }
    return count > 0 ? count : 1;
}

std::vector<int64_t> BaremetalRuntime::getAffinity() const {
    std::vector<int64_t> cpus;
    cpu_set_t set;
    CPU_ZERO(&set);
    if (::sched_getaffinity(0, sizeof(set), &set) != 0) return cpus;
    for (int i = 0; i < CPU_SETSIZE; ++i) {
        if (CPU_ISSET(i, &set)) cpus.push_back(i);
    }
    return cpus;
}

int64_t BaremetalRuntime::setAffinity(const std::vector<int64_t>& cpus) {
    if (!canWrite() || cpus.empty()) return 0;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int64_t c : cpus) {
        if (c < 0 || c >= CPU_SETSIZE) return 0;
        CPU_SET(static_cast<int>(c), &set);
    }
    if (::sched_setaffinity(0, sizeof(set), &set) != 0) {
        g_lastErrno = errno;
        return 0;
    }
    return 1;
}

int64_t BaremetalRuntime::monotonicNs() const {
    struct timespec ts {};
    if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
}

int64_t BaremetalRuntime::monotonicRawNs() const {
    struct timespec ts {};
    if (::clock_gettime(CLOCK_MONOTONIC_RAW, &ts) != 0) return monotonicNs();
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
}

RlimitInfo BaremetalRuntime::getRlimit(int64_t resource) const {
    RlimitInfo info;
    if (resource < 0 || resource > 32) return info;
    struct rlimit rl {};
    if (::getrlimit(static_cast<int>(resource), &rl) != 0) {
        g_lastErrno = errno;
        return info;
    }
    info.ok = true;
    info.soft = (rl.rlim_cur == RLIM_INFINITY) ? -1 : static_cast<int64_t>(rl.rlim_cur);
    info.hard = (rl.rlim_max == RLIM_INFINITY) ? -1 : static_cast<int64_t>(rl.rlim_max);
    return info;
}

int64_t BaremetalRuntime::setRlimit(int64_t resource, int64_t soft, int64_t hard) {
    if (!canWrite() || resource < 0 || resource > 32) return 0;
    struct rlimit cur {};
    if (::getrlimit(static_cast<int>(resource), &cur) != 0) return 0;
    rlim_t nextHard = (hard < 0) ? cur.rlim_max : static_cast<rlim_t>(hard);
    if (cur.rlim_max != RLIM_INFINITY && (nextHard == RLIM_INFINITY || nextHard > cur.rlim_max)) {
        return 0;
    }
    rlim_t nextSoft = (soft < 0) ? nextHard : static_cast<rlim_t>(soft);
    if (nextHard != RLIM_INFINITY && nextSoft > nextHard) return 0;
    struct rlimit next {nextSoft, nextHard};
    if (::setrlimit(static_cast<int>(resource), &next) != 0) {
        g_lastErrno = errno;
        return 0;
    }
    return 1;
}

int64_t BaremetalRuntime::eventfdCreate(int64_t initial, int64_t flags) {
    if (!canWrite() || initial < 0 ||
        initial > static_cast<int64_t>(std::numeric_limits<unsigned int>::max())) return -1;
    int eflags = kEfdCloexec | kEfdNonblock;
    if (flags & 1) eflags |= kEfdSemaphore;
    int fd = static_cast<int>(::syscall(SYS_eventfd2, static_cast<unsigned int>(initial), eflags));
    if (fd < 0) g_lastErrno = errno;
    return trackFd(fd);
}

int64_t BaremetalRuntime::eventfdWrite(int64_t handle, int64_t value) {
    int fd = lookupFd(handle);
    if (fd < 0 || value <= 0) return 0;
    uint64_t v = static_cast<uint64_t>(value);
    if (::write(fd, &v, sizeof(v)) != static_cast<ssize_t>(sizeof(v))) {
        g_lastErrno = errno;
        return 0;
    }
    return 1;
}

int64_t BaremetalRuntime::eventfdRead(int64_t handle) {
    int fd = lookupFd(handle);
    if (fd < 0) return -1;
    uint64_t v = 0;
    ssize_t n = ::read(fd, &v, sizeof(v));
    if (n != static_cast<ssize_t>(sizeof(v))) {
        g_lastErrno = errno;
        return -1;
    }
    return static_cast<int64_t>(v);
}

int64_t BaremetalRuntime::timerfdCreate(int64_t intervalMs) {
    if (!canWrite() || intervalMs <= 0) return -1;
    int fd = static_cast<int>(::syscall(SYS_timerfd_create, CLOCK_MONOTONIC, kTfdCloexec | kTfdNonblock));
    if (fd < 0) {
        g_lastErrno = errno;
        return -1;
    }
    KernelItimerspec spec {};
    spec.it_value.tv_sec = intervalMs / 1000;
    spec.it_value.tv_nsec = (intervalMs % 1000) * 1000000LL;
    spec.it_interval = spec.it_value;
    if (::syscall(SYS_timerfd_settime, fd, 0, &spec, nullptr) != 0) {
        g_lastErrno = errno;
        ::close(fd);
        return -1;
    }
    return trackFd(fd);
}

int64_t BaremetalRuntime::timerfdDrain(int64_t handle) {
    int fd = lookupFd(handle);
    if (fd < 0) return -1;
    uint64_t expirations = 0;
    ssize_t n = ::read(fd, &expirations, sizeof(expirations));
    return n == static_cast<ssize_t>(sizeof(expirations)) ? static_cast<int64_t>(expirations) : 0;
}

int64_t BaremetalRuntime::signalfdCreate(int64_t sigNum) {
    if (!canWrite() || sigNum <= 0 || sigNum >= NSIG) return -1;
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, static_cast<int>(sigNum));
    int fd = static_cast<int>(::syscall(SYS_signalfd4, -1, &mask, sizeof(uint64_t), kSfdCloexec | kSfdNonblock));
    if (fd < 0) g_lastErrno = errno;
    return trackFd(fd);
}

int64_t BaremetalRuntime::epollCreate() {
    if (!canWrite()) return -1;
    int fd = ::epoll_create1(EPOLL_CLOEXEC);
    if (fd < 0) g_lastErrno = errno;
    return trackFd(fd);
}

int64_t BaremetalRuntime::epollCtl(int64_t epHandle, int64_t op, int64_t fdHandle, int64_t events) {
    int eop = (op == 1) ? EPOLL_CTL_ADD : (op == 2) ? EPOLL_CTL_MOD : (op == 3) ? EPOLL_CTL_DEL : -1;
    if (eop < 0) return 0;
    std::shared_lock<std::shared_mutex> lock(mutex);
    auto epIt = fds.find(epHandle);
    auto targetIt = fds.find(fdHandle);
    if (epIt == fds.end() || targetIt == fds.end()) return 0;
    struct epoll_event ev {};
    ev.events = static_cast<uint32_t>(events);
    ev.data.u64 = static_cast<uint64_t>(fdHandle);
    if (::epoll_ctl(epIt->second, eop, targetIt->second, &ev) != 0) {
        g_lastErrno = errno;
        return 0;
    }
    return 1;
}

std::vector<int64_t> BaremetalRuntime::epollWait(int64_t epHandle, int64_t timeoutMs) {
    std::vector<int64_t> ready;
    int epFd = lookupFd(epHandle);
    if (epFd < 0) return ready;
    int clamped = (timeoutMs < -1) ? -1 : (timeoutMs > 600000 ? 600000 : static_cast<int>(timeoutMs));
    struct epoll_event events[32];
    int n = ::epoll_wait(epFd, events, 32, clamped);
    if (n < 0) g_lastErrno = errno;
    for (int i = 0; i < n; ++i) {
        ready.push_back(static_cast<int64_t>(events[i].data.u64));
    }
    return ready;
}

std::vector<int64_t> BaremetalRuntime::pipePair() {
    std::vector<int64_t> pair;
    if (!canWrite()) return pair;
    int raw[2] = {-1, -1};
    if (::pipe2(raw, O_CLOEXEC) != 0) {
        g_lastErrno = errno;
        return pair;
    }
    int64_t r = trackFd(raw[0]);
    int64_t w = trackFd(raw[1]);
    if (r < 0 || w < 0) {
        if (r >= 0) closeFd(r);
        if (w >= 0) closeFd(w);
        return pair;
    }
    pair.push_back(r);
    pair.push_back(w);
    return pair;
}

int64_t BaremetalRuntime::writeFd(int64_t handle, const std::string& data) {
    if (!canWrite()) return -1;
    int fd = lookupFd(handle);
    if (fd < 0) return -1;
    ssize_t n = ::write(fd, data.data(), data.size());
    if (n < 0) {
        g_lastErrno = errno;
        return -1;
    }
    return static_cast<int64_t>(n);
}

std::string BaremetalRuntime::readFd(int64_t handle, int64_t maxBytes) {
    if (!canRead() || maxBytes <= 0) return "";
    int fd = lookupFd(handle);
    if (fd < 0) return "";
    size_t cap = static_cast<size_t>(maxBytes > (4 * 1024 * 1024) ? (4 * 1024 * 1024) : maxBytes);
    std::string out(cap, '\0');
    ssize_t n = ::read(fd, out.data(), cap);
    if (n < 0) {
        g_lastErrno = errno;
        return "";
    }
    if (n == 0) return "";
    out.resize(static_cast<size_t>(n));
    return out;
}

int64_t BaremetalRuntime::sendfileZeroCopy(int64_t outHandle, int64_t inHandle, int64_t count) {
    if (!canRead() || !canWrite() || count <= 0) return -1;
    int outFd = lookupFd(outHandle);
    int inFd = lookupFd(inHandle);
    if (outFd < 0 || inFd < 0) return -1;
    long sent = ::syscall(SYS_sendfile, outFd, inFd, nullptr, static_cast<size_t>(count));
    if (sent < 0) {
        g_lastErrno = errno;
        return -1;
    }
    return static_cast<int64_t>(sent);
}

int64_t BaremetalRuntime::spliceZeroCopy(int64_t inHandle, int64_t outHandle, int64_t count) {
    if (!canRead() || !canWrite() || count <= 0) return -1;
    int inFd = lookupFd(inHandle);
    int outFd = lookupFd(outHandle);
    if (inFd < 0 || outFd < 0) return -1;
    long moved = ::syscall(SYS_splice, inFd, nullptr, outFd, nullptr, static_cast<size_t>(count), kSpliceFMove);
    if (moved < 0) {
        g_lastErrno = errno;
        return -1;
    }
    return static_cast<int64_t>(moved);
}

int64_t BaremetalRuntime::ftruncateFd(int64_t handle, int64_t length) {
    if (!canWrite() || length < 0) return 0;
    int fd = lookupFd(handle);
    if (fd < 0) return 0;
    if (::ftruncate(fd, static_cast<off_t>(length)) != 0) {
        g_lastErrno = errno;
        return 0;
    }
    return 1;
}

int64_t BaremetalRuntime::lseekFd(int64_t handle, int64_t offset, int64_t whence) {
    int fd = lookupFd(handle);
    if (fd < 0) return -1;
    int w = (whence == 0) ? SEEK_SET : (whence == 1) ? SEEK_CUR : (whence == 2) ? SEEK_END : -1;
    if (w < 0) return -1;
    off_t pos = ::lseek(fd, static_cast<off_t>(offset), w);
    if (pos < 0) {
        g_lastErrno = errno;
        return -1;
    }
    return static_cast<int64_t>(pos);
}

int64_t BaremetalRuntime::closeFd(int64_t handle) {
    std::unique_lock<std::shared_mutex> lock(mutex);
    auto it = fds.find(handle);
    if (it == fds.end()) return 0;
    int rc = ::close(it->second);
    if (rc != 0) g_lastErrno = errno;
    fds.erase(it);
    return rc == 0 ? 1 : 0;
}

int64_t BaremetalRuntime::activeRegionCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    return static_cast<int64_t>(regions.size());
}

int64_t BaremetalRuntime::activeFdCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex);
    return static_cast<int64_t>(fds.size());
}

} // namespace stdlib
} // namespace nevaarize
