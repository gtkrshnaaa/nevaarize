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
    std::lock_guard<std::mutex> lock(mutex);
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
    std::lock_guard<std::mutex> lock(mutex);
    if (static_cast<int64_t>(fds.size()) >= kMaxHandles) {
        ::close(fd);
        return -1;
    }
    int64_t handle = nextFdHandle.fetch_add(1, std::memory_order_relaxed);
    fds[handle] = fd;
    return handle;
}

int BaremetalRuntime::lookupFd(int64_t handle) const {
    std::lock_guard<std::mutex> lock(mutex);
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
    if (ptr == MAP_FAILED) return -1;
    std::lock_guard<std::mutex> lock(mutex);
    if (static_cast<int64_t>(regions.size()) >= kMaxHandles) {
        ::munmap(ptr, usize);
        return -1;
    }
    int64_t handle = nextRegionHandle.fetch_add(1, std::memory_order_relaxed);
    regions[handle] = Region{ptr, usize, prot};
    return handle;
}

int64_t BaremetalRuntime::munmapRegion(int64_t handle) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end()) return 0;
    int rc = ::munmap(it->second.ptr, it->second.size);
    regions.erase(it);
    return rc == 0 ? 1 : 0;
}

int64_t BaremetalRuntime::mprotectRegion(int64_t handle, int64_t protFlags) {
    if (!canWrite()) return 0;
    int prot = sanitizeProtFlags(protFlags);
    if (!isValidWx(prot)) return 0;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end()) return 0;
    if (::mprotect(it->second.ptr, it->second.size, prot) != 0) return 0;
    it->second.prot = prot;
    return 1;
}

int64_t BaremetalRuntime::madviseRegion(int64_t handle, int64_t advice) {
    int adv = mapAdvice(advice);
    if (adv < 0) return 0;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end()) return 0;
    return ::madvise(it->second.ptr, it->second.size, adv) == 0 ? 1 : 0;
}

int64_t BaremetalRuntime::memfdCreate(const std::string& name) {
    if (!canWrite()) return -1;
    std::string safeName = name.empty() ? "nvamem" : name.substr(0, 64);
    int fd = static_cast<int>(::syscall(SYS_memfd_create, safeName.c_str(), MFD_CLOEXEC));
    return trackFd(fd);
}

int64_t BaremetalRuntime::regionSize(int64_t handle) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    return it == regions.end() ? -1 : static_cast<int64_t>(it->second.size);
}

int64_t BaremetalRuntime::readByte(int64_t handle, int64_t offset) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, 1, 1)) return -1;
    const uint8_t* p = static_cast<const uint8_t*>(it->second.ptr) + offset;
    return static_cast<int64_t>(*p);
}

int64_t BaremetalRuntime::writeByte(int64_t handle, int64_t offset, int64_t value) {
    if (value < 0 || value > 255) return 0;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, 1, 1)) return 0;
    uint8_t* p = static_cast<uint8_t*>(it->second.ptr) + offset;
    *p = static_cast<uint8_t>(value);
    return 1;
}

int64_t BaremetalRuntime::readI32(int64_t handle, int64_t offset) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(int32_t), alignof(int32_t))) return 0;
    int32_t val = 0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<int64_t>(val);
}

int64_t BaremetalRuntime::writeI32(int64_t handle, int64_t offset, int64_t value) {
    if (value < std::numeric_limits<int32_t>::min() || value > std::numeric_limits<int32_t>::max()) return 0;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(int32_t), alignof(int32_t))) return 0;
    int32_t v = static_cast<int32_t>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

int64_t BaremetalRuntime::readU32(int64_t handle, int64_t offset) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(uint32_t), alignof(uint32_t))) return -1;
    uint32_t val = 0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<int64_t>(val);
}

int64_t BaremetalRuntime::writeU32(int64_t handle, int64_t offset, int64_t value) {
    if (value < 0 || value > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) return 0;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(uint32_t), alignof(uint32_t))) return 0;
    uint32_t v = static_cast<uint32_t>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

int64_t BaremetalRuntime::readU64(int64_t handle, int64_t offset) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(uint64_t), alignof(uint64_t))) return -1;
    uint64_t val = 0;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<int64_t>(val);
}

int64_t BaremetalRuntime::writeU64(int64_t handle, int64_t offset, int64_t value) {
    if (value < 0) return 0;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(uint64_t), alignof(uint64_t))) return 0;
    uint64_t v = static_cast<uint64_t>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

double BaremetalRuntime::readF32(int64_t handle, int64_t offset) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateRead(it->second, offset, sizeof(float), alignof(float))) return 0.0;
    float val = 0.0f;
    std::memcpy(&val, static_cast<const uint8_t*>(it->second.ptr) + offset, sizeof(val));
    return static_cast<double>(val);
}

int64_t BaremetalRuntime::writeF32(int64_t handle, int64_t offset, double value) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = regions.find(handle);
    if (it == regions.end() || !validateWrite(it->second, offset, sizeof(float), alignof(float))) return 0;
    float v = static_cast<float>(value);
    std::memcpy(static_cast<uint8_t*>(it->second.ptr) + offset, &v, sizeof(v));
    return 1;
}

int64_t BaremetalRuntime::pageSize() const {
    long ps = ::sysconf(_SC_PAGESIZE);
    return ps > 0 ? static_cast<int64_t>(ps) : 4096;
}

int64_t BaremetalRuntime::cpuCount() const {
    long n = ::sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? static_cast<int64_t>(n) : 1;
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
    return ::sched_setaffinity(0, sizeof(set), &set) == 0 ? 1 : 0;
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
    if (::getrlimit(static_cast<int>(resource), &rl) != 0) return info;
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
    return ::setrlimit(static_cast<int>(resource), &next) == 0 ? 1 : 0;
}

int64_t BaremetalRuntime::eventfdCreate(int64_t initial, int64_t flags) {
    if (!canWrite() || initial < 0) return -1;
    int eflags = kEfdCloexec | kEfdNonblock;
    if (flags & 1) eflags |= kEfdSemaphore;
    int fd = static_cast<int>(::syscall(SYS_eventfd2, static_cast<unsigned int>(initial), eflags));
    return trackFd(fd);
}

int64_t BaremetalRuntime::eventfdWrite(int64_t handle, int64_t value) {
    int fd = lookupFd(handle);
    if (fd < 0 || value <= 0) return 0;
    uint64_t v = static_cast<uint64_t>(value);
    return ::write(fd, &v, sizeof(v)) == static_cast<ssize_t>(sizeof(v)) ? 1 : 0;
}

int64_t BaremetalRuntime::eventfdRead(int64_t handle) {
    int fd = lookupFd(handle);
    if (fd < 0) return -1;
    uint64_t v = 0;
    ssize_t n = ::read(fd, &v, sizeof(v));
    return n == static_cast<ssize_t>(sizeof(v)) ? static_cast<int64_t>(v) : -1;
}

int64_t BaremetalRuntime::timerfdCreate(int64_t intervalMs) {
    if (!canWrite() || intervalMs <= 0) return -1;
    int fd = static_cast<int>(::syscall(SYS_timerfd_create, CLOCK_MONOTONIC, kTfdCloexec | kTfdNonblock));
    if (fd < 0) return -1;
    KernelItimerspec spec {};
    spec.it_value.tv_sec = intervalMs / 1000;
    spec.it_value.tv_nsec = (intervalMs % 1000) * 1000000LL;
    spec.it_interval = spec.it_value;
    if (::syscall(SYS_timerfd_settime, fd, 0, &spec, nullptr) != 0) {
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
    return trackFd(fd);
}

int64_t BaremetalRuntime::epollCreate() {
    if (!canWrite()) return -1;
    int fd = ::epoll_create1(EPOLL_CLOEXEC);
    return trackFd(fd);
}

int64_t BaremetalRuntime::epollCtl(int64_t epHandle, int64_t op, int64_t fdHandle, int64_t events) {
    int epFd = lookupFd(epHandle);
    int targetFd = lookupFd(fdHandle);
    if (epFd < 0 || targetFd < 0) return 0;
    int eop = (op == 1) ? EPOLL_CTL_ADD : (op == 2) ? EPOLL_CTL_MOD : (op == 3) ? EPOLL_CTL_DEL : -1;
    if (eop < 0) return 0;
    struct epoll_event ev {};
    ev.events = static_cast<uint32_t>(events);
    ev.data.u64 = static_cast<uint64_t>(fdHandle);
    return ::epoll_ctl(epFd, eop, targetFd, &ev) == 0 ? 1 : 0;
}

std::vector<int64_t> BaremetalRuntime::epollWait(int64_t epHandle, int64_t timeoutMs) {
    std::vector<int64_t> ready;
    int epFd = lookupFd(epHandle);
    if (epFd < 0) return ready;
    struct epoll_event events[32];
    int n = ::epoll_wait(epFd, events, 32, static_cast<int>(timeoutMs));
    for (int i = 0; i < n; ++i) {
        ready.push_back(static_cast<int64_t>(events[i].data.u64));
    }
    return ready;
}

std::vector<int64_t> BaremetalRuntime::pipePair() {
    std::vector<int64_t> pair;
    if (!canWrite()) return pair;
    int raw[2] = {-1, -1};
    if (::pipe2(raw, O_CLOEXEC) != 0) return pair;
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
    return n >= 0 ? static_cast<int64_t>(n) : -1;
}

std::string BaremetalRuntime::readFd(int64_t handle, int64_t maxBytes) {
    if (!canRead() || maxBytes <= 0) return "";
    int fd = lookupFd(handle);
    if (fd < 0) return "";
    size_t cap = static_cast<size_t>(maxBytes > (4 * 1024 * 1024) ? (4 * 1024 * 1024) : maxBytes);
    std::string out(cap, '\0');
    ssize_t n = ::read(fd, out.data(), cap);
    if (n <= 0) return "";
    out.resize(static_cast<size_t>(n));
    return out;
}

int64_t BaremetalRuntime::sendfileZeroCopy(int64_t outHandle, int64_t inHandle, int64_t count) {
    if (!canRead() || !canWrite() || count <= 0) return -1;
    int outFd = lookupFd(outHandle);
    int inFd = lookupFd(inHandle);
    if (outFd < 0 || inFd < 0) return -1;
    off_t offset = 0;
    long sent = ::syscall(SYS_sendfile, outFd, inFd, &offset, static_cast<size_t>(count));
    return sent >= 0 ? static_cast<int64_t>(sent) : -1;
}

int64_t BaremetalRuntime::spliceZeroCopy(int64_t inHandle, int64_t outHandle, int64_t count) {
    if (!canRead() || !canWrite() || count <= 0) return -1;
    int inFd = lookupFd(inHandle);
    int outFd = lookupFd(outHandle);
    if (inFd < 0 || outFd < 0) return -1;
    long moved = ::syscall(SYS_splice, inFd, nullptr, outFd, nullptr, static_cast<size_t>(count), kSpliceFMove);
    return moved >= 0 ? static_cast<int64_t>(moved) : -1;
}

int64_t BaremetalRuntime::closeFd(int64_t handle) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = fds.find(handle);
    if (it == fds.end()) return 0;
    int rc = ::close(it->second);
    fds.erase(it);
    return rc == 0 ? 1 : 0;
}

int64_t BaremetalRuntime::activeRegionCount() const {
    std::lock_guard<std::mutex> lock(mutex);
    return static_cast<int64_t>(regions.size());
}

int64_t BaremetalRuntime::activeFdCount() const {
    std::lock_guard<std::mutex> lock(mutex);
    return static_cast<int64_t>(fds.size());
}

} // namespace stdlib
} // namespace nevaarize
