/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * GC.hpp - Nevaarize Garbage Collector
 *
 * Generational garbage collector with bump-pointer allocation,
 * root set tracking, and mark-sweep collection.
 */

#ifndef NEVAARIZE_GC_HPP
#define NEVAARIZE_GC_HPP

#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <vector>
#include <map>
#include <memory>
#include <cstring>
#include "runtime_policy.hpp"
#include <algorithm>
#include <csetjmp>
#include <limits>
#include <mutex>
#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace nevaarize {

#if defined(__x86_64__) && defined(__linux__)
extern "C" thread_local uintptr_t nvaGcSpilledRegs[15] __attribute__((tls_model("initial-exec")));
#endif

/**
 * Memory region for allocation.
 */
class MemoryRegion {
public:
    explicit MemoryRegion(size_t size)
        : data(new uint8_t[size])
        , capacity(size)
        , used(0) {}

    ~MemoryRegion() {
        delete[] data;
    }

    MemoryRegion(const MemoryRegion&) = delete;
    MemoryRegion& operator=(const MemoryRegion&) = delete;

    MemoryRegion(MemoryRegion&& other) noexcept
        : data(other.data)
        , capacity(other.capacity)
        , used(other.used) {
        other.data = nullptr;
        other.capacity = 0;
        other.used = 0;
    }

    void* allocate(size_t size, size_t alignment = 8) {
        size_t aligned = (used + alignment - 1) & ~(alignment - 1);
        if (aligned + size > capacity) {
            return nullptr;
        }
        void* ptr = data + aligned;
        used = aligned + size;
        return ptr;
    }

    /**
     * Attempts to expand the most recently allocated block in place.
     * Returns true if successful, false otherwise.
     */
    bool expand(void* ptr, size_t oldSize, size_t newSize, size_t alignment = 8) {
        size_t oldAlignedSearch = ((used - oldSize) + alignment - 1) & ~(alignment - 1);
        if (data + oldAlignedSearch == ptr) {
            size_t newUsed = oldAlignedSearch + newSize;
            if (newUsed <= capacity) {
                used = newUsed;
                return true;
            }
        }
        return false;
    }

    void reset() {
        used = 0;
    }

    size_t getUsed() const { return used; }
    size_t getCapacity() const { return capacity; }
    uint8_t* getData() const { return data; }

    bool contains(const void* ptr) const {
        if (!data || !ptr) return false;
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        return p >= data && p < (data + used);
    }

private:
    uint8_t* data;
    size_t capacity;
    size_t used;
};

/**
 * Compact 16-byte object header for GC tracking.
 * Mark state is stored in the top bit of the 63-bit payload size.
 */
struct GCHeader {
    uint64_t sizeAndMark;
    GCHeader* next;

    size_t size() const { return static_cast<size_t>(sizeAndMark & ~(1ull << 63)); }
    bool marked() const { return (sizeAndMark >> 63) != 0; }
    void setMarked(bool value) {
        if (value) sizeAndMark |= (1ull << 63);
        else sizeAndMark &= ~(1ull << 63);
    }
    void setSize(size_t size) {
        sizeAndMark = (sizeAndMark & (1ull << 63)) | static_cast<uint64_t>(size);
    }
};

/**
 * Thread-safe shared allocation registry for cross-thread async payloads and
 * immortal compile-time strings. Allocates exact-size blocks on demand instead
 * of reserving a fixed multi-megabyte arena up front.
 */
class SharedMemoryRegion {
public:
    static SharedMemoryRegion& instance() {
        static SharedMemoryRegion shared;
        return shared;
    }

    explicit SharedMemoryRegion() = default;

    ~SharedMemoryRegion() {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& kv : permanentBlocks) {
            free(const_cast<uint8_t*>(kv.first));
        }
        permanentBlocks.clear();
        for (const auto& kv : trackedBlocks) {
            free(const_cast<uint8_t*>(kv.first));
        }
        trackedBlocks.clear();
    }

    void* allocate(size_t bytes) {
        size_t allocSize = bytes > 68 ? bytes : 68;
        void* ptr = std::calloc(1, allocSize);
        if (!ptr) return nullptr;
        std::lock_guard<std::mutex> lock(mutex);
        permanentBlocks.emplace(static_cast<const uint8_t*>(ptr), allocSize);
        return ptr;
    }

    void* allocateTracked(size_t bytes, std::vector<void*>& taskBlocks) {
        size_t allocSize = bytes > 0 ? bytes : 1;
        void* ptr = std::calloc(1, allocSize);
        if (!ptr) return nullptr;
        std::lock_guard<std::mutex> lock(mutex);
        trackedBlocks.emplace(static_cast<const uint8_t*>(ptr), allocSize);
        taskBlocks.push_back(ptr);
        return ptr;
    }

    void freeTrackedBatch(std::vector<void*>& taskBlocks) {
        if (taskBlocks.empty()) return;
        std::lock_guard<std::mutex> lock(mutex);
        for (void* ptr : taskBlocks) {
            if (ptr) {
                trackedBlocks.erase(static_cast<const uint8_t*>(ptr));
                std::free(ptr);
            }
        }
        taskBlocks.clear();
    }

    bool isPermanent(const void* ptr) const {
        if (!ptr) return false;
        std::lock_guard<std::mutex> lock(mutex);
        return mapContainsLocked(permanentBlocks, static_cast<const uint8_t*>(ptr));
    }

    bool contains(const void* ptr) const {
        if (!ptr) return false;
        std::lock_guard<std::mutex> lock(mutex);
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        return mapContainsLocked(permanentBlocks, p) || mapContainsLocked(trackedBlocks, p);
    }

private:
    static bool mapContainsLocked(const std::map<const uint8_t*, size_t>& blocks, const uint8_t* p) {
        auto it = blocks.upper_bound(p);
        if (it == blocks.begin()) return false;
        --it;
        return p < it->first + it->second;
    }

    mutable std::mutex mutex;
    std::map<const uint8_t*, size_t> permanentBlocks;
    std::map<const uint8_t*, size_t> trackedBlocks;
};

inline void* initSharedHeader(void* mem, size_t size) {
    if (!mem) return nullptr;
    GCHeader* hdr = static_cast<GCHeader*>(mem);
    hdr->sizeAndMark = 0;
    hdr->setSize(size);
    hdr->next = nullptr;
    return static_cast<uint8_t*>(mem) + sizeof(GCHeader);
}

/**
 * Allocate shared memory for cross-thread objects with an immortal GCHeader.
 */
inline void* allocateShared(size_t size) {
    return initSharedHeader(SharedMemoryRegion::instance().allocate(sizeof(GCHeader) + size), size);
}

/**
 * Allocate reclaimable shared memory owned by an async task arena.
 */
inline void* allocateSharedTracked(size_t size, std::vector<void*>& taskBlocks) {
    return initSharedHeader(
        SharedMemoryRegion::instance().allocateTracked(sizeof(GCHeader) + size, taskBlocks), size);
}

/**
 * Annotate conservative stack scan ranges as defined for Valgrind Memcheck.
 * JIT-generated stack frames are not instrumented by Memcheck, so raw stack
 * reads would otherwise be reported as uninitialised even though they are valid
 * conservative root candidates. Outside Valgrind this is a no-op instruction
 * sequence with no library dependency.
 */
static inline void gcMarkStackDefinedForValgrind(const void* addr, size_t len) {
#if defined(__x86_64__) && defined(__linux__)
    if (!addr || len == 0) return;
    volatile unsigned long args[6];
    unsigned long result = 0;
    args[0] = 1296236546UL; // VG_USERREQ__MAKE_MEM_DEFINED
    args[1] = reinterpret_cast<unsigned long>(addr);
    args[2] = static_cast<unsigned long>(len);
    args[3] = 0;
    args[4] = 0;
    args[5] = 0;
    __asm__ volatile(
        "rolq $3,  %%rdi ; rolq $13, %%rdi\n\t"
        "rolq $61, %%rdi ; rolq $51, %%rdi\n\t"
        "xchgq %%rbx, %%rbx"
        : "=d"(result)
        : "a"(&args[0]), "0"(result)
        : "cc", "memory"
    );
#else
    (void)addr;
    (void)len;
#endif
}

/**
 * Non-moving mark-sweep garbage collector with O(1) live payload validation.
 */
class GarbageCollector {
public:
    static constexpr size_t INITIAL_BYTE_THRESHOLD = 1024 * 1024;
    static constexpr size_t INITIAL_ALLOC_THRESHOLD = 4096;
    static constexpr size_t MMAP_THRESHOLD = 64 * 1024;

    GarbageCollector()
        : totalAllocated(0)
        , liveObjects(0)
        , liveBytes(0)
        , allocsSinceCollect(0)
        , bytesSinceCollect(0)
        , collectCount(0)
        , objectList(nullptr)
        , stackTop(nullptr)
        , gcInhibitCount(0)
        , bucketCount(0)
        , tableSize(2048)
        , byteBudget(nevaarize::memoryBudgetBytes()) {
        buckets.assign(tableSize, 0);
        markWorklist.reserve(1024);
    }

    ~GarbageCollector() {
        GCHeader* cur = objectList;
        while (cur) {
            GCHeader* next = cur->next;
            rawFree(cur, sizeof(GCHeader) + cur->size());
            cur = next;
        }
        objectList = nullptr;
    }

    GarbageCollector(const GarbageCollector&) = delete;
    GarbageCollector& operator=(const GarbageCollector&) = delete;

    void setStackTop(void* top) { stackTop = top; }
    void* getStackTop() const { return stackTop; }

    bool wouldExceedBudget(size_t bytes) const {
        if (byteBudget == 0) return false;
        if (liveBytes >= byteBudget) return bytes > 0;
        return bytes > byteBudget - liveBytes;
    }

    void inhibitGC() { gcInhibitCount++; }
    void resumeGC() { if (gcInhibitCount > 0) gcInhibitCount--; }
    bool isGCLocked() const { return gcInhibitCount > 0; }

    /**
     * Allocate zeroed GC-tracked memory after checking adaptive collection thresholds.
     */
    void* allocate(size_t size) {
        if (size > (std::numeric_limits<size_t>::max() - sizeof(GCHeader)) || size >= (1ull << 62)) {
            return nullptr;
        }
        size_t totalSize = sizeof(GCHeader) + size;
        auto exceedsBudget = [&]() {
            if (byteBudget == 0) return false;
            if (liveBytes >= byteBudget) return size > 0;
            return size > byteBudget - liveBytes;
        };
        if (exceedsBudget() && !isGCLocked()) {
            collectFull();
        }
        if (exceedsBudget()) {
            return nullptr;
        }
        if (!isGCLocked()) {
#ifdef NEVAARIZE_STRESS_GC
            if (allocsSinceCollect >= 2) {
                collectYoung();
            }
#else
            size_t byteLimit = std::max(INITIAL_BYTE_THRESHOLD, liveBytes);
            size_t allocLimit = std::max(INITIAL_ALLOC_THRESHOLD, liveObjects);
            bool pendingCrossesLimit = totalSize <= byteLimit
                ? bytesSinceCollect >= byteLimit - totalSize
                : (bytesSinceCollect > 0);
            if (bytesSinceCollect >= byteLimit || allocsSinceCollect >= allocLimit ||
                (liveObjects > 0 && pendingCrossesLimit)) {
                collectYoung();
            }
#endif
        }
        void* ptr = rawAllocate(totalSize);
        if (!ptr) {
            if (!isGCLocked()) {
                collectFull();
                ptr = rawAllocate(totalSize);
            }
            if (!ptr) {
                return nullptr;
            }
        }

        GCHeader* header = static_cast<GCHeader*>(ptr);
        header->sizeAndMark = 0;
        header->setSize(size);
        header->next = objectList;
        objectList = header;

        uint8_t* payload = static_cast<uint8_t*>(ptr) + sizeof(GCHeader);
        insertPayload(reinterpret_cast<uintptr_t>(payload));

        liveObjects++;
        liveBytes += size;
        totalAllocated += size;
        allocsSinceCollect++;
        bytesSinceCollect += totalSize;

        return payload;
    }

    /**
     * Expand an existing allocation.
     * In-place expansion is disabled to preserve immutable string value semantics.
     */
    bool expand(void*, size_t) {
        return false;
    }

    /**
     * Register a root pointer for GC scanning.
     */
    void addRoot(void** rootPtr) {
        roots.push_back(rootPtr);
    }

    /**
     * Remove a root pointer from GC scanning.
     */
    void removeRoot(void** rootPtr) {
        roots.erase(
            std::remove(roots.begin(), roots.end(), rootPtr),
            roots.end()
        );
    }

    /**
     * Mark phase: trace from roots and mark reachable objects.
     */
    void markFromRoots() {
        for (void** root : roots) {
            if (root && *root) {
                scanCandidatePointer(*root);
            }
        }
    }

    /**
     * Conservative stack scanning across active JIT execution stack.
     * Inspects active stack memory from current RSP to stackTop and marks live objects.
     */
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((no_sanitize("address")))
    __attribute__((noinline))
#endif
    void scanStackRoots() {
        if (!stackTop) return;

#if defined(__x86_64__) && defined(__linux__) && (defined(__GNUC__) || defined(__clang__))
        // Direct thread-local symbol addressing avoids clobbering a GPR while
        // materialising a spill-buffer address under Clang debug builds.
        __asm__ __volatile__(
            "movq %%rax, %%fs:nvaGcSpilledRegs@TPOFF\n\t"
            "movq %%rcx, %%fs:nvaGcSpilledRegs+8@TPOFF\n\t"
            "movq %%rdx, %%fs:nvaGcSpilledRegs+16@TPOFF\n\t"
            "movq %%rbx, %%fs:nvaGcSpilledRegs+24@TPOFF\n\t"
            "movq %%rbp, %%fs:nvaGcSpilledRegs+32@TPOFF\n\t"
            "movq %%rsi, %%fs:nvaGcSpilledRegs+40@TPOFF\n\t"
            "movq %%rdi, %%fs:nvaGcSpilledRegs+48@TPOFF\n\t"
            "movq %%r8, %%fs:nvaGcSpilledRegs+56@TPOFF\n\t"
            "movq %%r9, %%fs:nvaGcSpilledRegs+64@TPOFF\n\t"
            "movq %%r10, %%fs:nvaGcSpilledRegs+72@TPOFF\n\t"
            "movq %%r11, %%fs:nvaGcSpilledRegs+80@TPOFF\n\t"
            "movq %%r12, %%fs:nvaGcSpilledRegs+88@TPOFF\n\t"
            "movq %%r13, %%fs:nvaGcSpilledRegs+96@TPOFF\n\t"
            "movq %%r14, %%fs:nvaGcSpilledRegs+104@TPOFF\n\t"
            "movq %%r15, %%fs:nvaGcSpilledRegs+112@TPOFF\n\t"
            ::: "memory"
        );
        for (size_t i = 0; i < 15; ++i) {
            uintptr_t reg = nvaGcSpilledRegs[i];
            if (reg) {
                scanCandidatePointer(reinterpret_cast<void*>(reg));
            }
        }
#else
        volatile uintptr_t spilledRegs[15] = {0};
#if defined(__x86_64__) || defined(_M_X64)
        __asm__ __volatile__(
            "mov %%rax, %0\n\t"
            "mov %%rcx, %1\n\t"
            "mov %%rdx, %2\n\t"
            "mov %%rbx, %3\n\t"
            "mov %%rbp, %4\n\t"
            "mov %%rsi, %5\n\t"
            "mov %%rdi, %6\n\t"
            "mov %%r8, %7\n\t"
            "mov %%r9, %8\n\t"
            "mov %%r10, %9\n\t"
            "mov %%r11, %10\n\t"
            "mov %%r12, %11\n\t"
            "mov %%r13, %12\n\t"
            "mov %%r14, %13\n\t"
            "mov %%r15, %14\n\t"
            : "=m"(spilledRegs[0]), "=m"(spilledRegs[1]), "=m"(spilledRegs[2]),
              "=m"(spilledRegs[3]), "=m"(spilledRegs[4]), "=m"(spilledRegs[5]),
              "=m"(spilledRegs[6]), "=m"(spilledRegs[7]), "=m"(spilledRegs[8]),
              "=m"(spilledRegs[9]), "=m"(spilledRegs[10]), "=m"(spilledRegs[11]),
              "=m"(spilledRegs[12]), "=m"(spilledRegs[13]), "=m"(spilledRegs[14])
            :
            : "memory"
        );
#endif
        for (size_t i = 0; i < 15; ++i) {
            if (spilledRegs[i]) {
                scanCandidatePointer(reinterpret_cast<void*>(spilledRegs[i]));
            }
        }
#endif

        void* currentSp = nullptr;
#if defined(__x86_64__) || defined(_M_X64)
        __asm__ __volatile__("mov %%rsp, %0" : "=r"(currentSp));
#else
        currentSp = __builtin_frame_address(0);
#endif

        if (!currentSp) return;

        uintptr_t low = reinterpret_cast<uintptr_t>(currentSp);
        uintptr_t high = reinterpret_cast<uintptr_t>(stackTop);
        if (low > high) {
            std::swap(low, high);
        }

        // Scan the complete active stack between the runtime frame and the
        // configured stack top. Thread stack bounds are already derived from
        // pthread attributes, so no hidden fixed megabyte cap is needed here.
        low &= ~static_cast<uintptr_t>(sizeof(void*) - 1);
        gcMarkStackDefinedForValgrind(reinterpret_cast<const void*>(low), high - low);

        for (uintptr_t p = low; p < high; p += sizeof(void*)) {
            void* candidate = *reinterpret_cast<void**>(p);
            if (!candidate) continue;

            scanCandidatePointer(candidate);
        }
    }

    /**
     * Evaluate a candidate pointer using exact live payload hash lookups before dereferencing.
     */
    void scanCandidatePointer(void* candidate) {
        if (!candidate) return;
        uintptr_t u = reinterpret_cast<uintptr_t>(candidate);
        if (u < 0x1000 || (u & 0x7) != 0) return;

        GCHeader* hit = nullptr;
        if (containsPayload(u)) {
            hit = reinterpret_cast<GCHeader*>(u - sizeof(GCHeader));
        } else if (u >= 0x1010 && containsPayload(u - 16)) {
            const uint32_t* magicPtr = reinterpret_cast<const uint32_t*>(u - 16);
            if (*magicPtr == 0x53545255) { // "STRU"
                hit = reinterpret_cast<GCHeader*>(u - 16 - sizeof(GCHeader));
            }
        } else if (u >= 0x1018 && containsPayload(u - 24)) {
            const uint32_t* magicPtr = reinterpret_cast<const uint32_t*>(u - 24);
            if (*magicPtr == 0x41525259 || *magicPtr == 0x4E455641 || *magicPtr == 0x4D415053) { // "ARRY", "NEVA", "MAPS"
                hit = reinterpret_cast<GCHeader*>(u - 24 - sizeof(GCHeader));
            }
        }

        if (hit && !hit->marked()) {
            hit->setMarked(true);
            markWorklist.push_back(hit);
        }
    }

    /**
     * Iteratively drain the mark worklist and trace interior GC pointers without C++ recursion.
     */
    void drainMarkWorklist() {
        while (!markWorklist.empty()) {
            GCHeader* header = markWorklist.back();
            markWorklist.pop_back();

            uint8_t* payload = reinterpret_cast<uint8_t*>(header) + sizeof(GCHeader);
            size_t payloadSize = header->size();
            if (payloadSize >= sizeof(uint32_t)) {
                uint32_t magic = *reinterpret_cast<const uint32_t*>(payload);
                if (magic == 0x4E455641) { // "NEVA" string contains no nested heap pointers
                    continue;
                }
                if (magic == 0x41525259) { // "ARRY" JITArray: scan only live elements or forwarding pointer
                    if (payloadSize >= 32) {
                        int64_t capacity = *reinterpret_cast<const int64_t*>(payload + 8);
                        int64_t size = *reinterpret_cast<const int64_t*>(payload + 16);
                        if (size < 0) {
                            void* forwarded = *reinterpret_cast<void* const*>(payload + 24);
                            if (forwarded) scanCandidatePointer(forwarded);
                        } else {
                            uint32_t arrayElemType = *reinterpret_cast<const uint32_t*>(payload + 4);
                            if (arrayElemType == 254u) { // packed int32 payload contains no pointers
                                continue;
                            }
                            if (capacity > 0 && capacity < (1ll << 40) && size > capacity) size = capacity;
                            if (size > 0) {
                                size_t maxSlots = (payloadSize - 24) / sizeof(void*);
                                if (static_cast<size_t>(size) > maxSlots) size = static_cast<int64_t>(maxSlots);
                                void* const* data = reinterpret_cast<void* const*>(payload + 24);
                                for (int64_t i = 0; i < size; ++i) {
                                    void* slotVal = data[i];
                                    if (slotVal) scanCandidatePointer(slotVal);
                                }
                            }
                        }
                    }
                    continue;
                }
            }

            size_t words = payloadSize / sizeof(void*);
            void** slots = reinterpret_cast<void**>(payload);
            for (size_t i = 0; i < words; ++i) {
                void* slotVal = slots[i];
                if (slotVal) {
                    scanCandidatePointer(slotVal);
                }
            }
        }
    }

    /**
     * Sweep phase: unmark live objects, remove dead entries, and free dead blocks immediately.
     */
    size_t sweep(bool isFull = false) {
        (void)isFull;
        size_t freedBytes = 0;
        size_t freedObjects = 0;
        GCHeader** prev = &objectList;
        GCHeader* current = objectList;

        while (current) {
            if (current->marked()) {
                current->setMarked(false);
                prev = &current->next;
                current = current->next;
            } else {
                GCHeader* dead = current;
                current = current->next;
                *prev = current;

                size_t deadSize = dead->size();
                freedBytes += deadSize;
                freedObjects++;
                if (liveBytes >= deadSize) {
                    liveBytes -= deadSize;
                } else {
                    liveBytes = 0;
                }
                if (liveObjects > 0) {
                    liveObjects--;
                }

                uintptr_t payloadAddr = reinterpret_cast<uintptr_t>(dead) + sizeof(GCHeader);
                erasePayload(payloadAddr);
                rawFree(dead, sizeof(GCHeader) + deadSize);
            }
        }

        if (freedObjects > 0 && (tombstoneCount > liveObjects || (tableSize > 2048 && liveObjects * 4 < tableSize))) {
            rehashTable();
        }

        return freedBytes;
    }

    /**
     * Collect unreachable objects using conservative root/stack mark-sweep.
     */
    void collectYoung() {
        if (isGCLocked()) return;
        collectCount++;
        markWorklist.clear();
        markFromRoots();
        scanStackRoots();
        drainMarkWorklist();
        sweep(false);
        allocsSinceCollect = 0;
        bytesSinceCollect = 0;
    }

    /**
     * Full garbage collection pass.
     */
    void collectFull() {
        if (isGCLocked()) return;
        collectCount++;
        markWorklist.clear();
        markFromRoots();
        scanStackRoots();
        drainMarkWorklist();
        sweep(true);
        allocsSinceCollect = 0;
        bytesSinceCollect = 0;
    }

    size_t getTotalAllocated() const { return totalAllocated; }
    size_t getCollectCount() const { return collectCount; }
    size_t getRootCount() const { return roots.size(); }
    bool isTrackedPayload(uintptr_t addr) const { return containsPayload(addr); }

private:
    static void* rawAllocate(size_t totalSize) {
#if defined(__linux__)
        if (totalSize >= MMAP_THRESHOLD) {
            void* ptr = ::mmap(nullptr, totalSize, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            return ptr == MAP_FAILED ? nullptr : ptr;
        }
#endif
        return std::calloc(1, totalSize);
    }

    static void rawFree(void* ptr, size_t totalSize) {
        if (!ptr) return;
#if defined(__linux__)
        if (totalSize >= MMAP_THRESHOLD) {
            ::munmap(ptr, totalSize);
            return;
        }
#endif
        std::free(ptr);
    }

    static constexpr uintptr_t EMPTY_BUCKET = 0;
    static constexpr uintptr_t TOMBSTONE_BUCKET = 1;

    static inline size_t hashPtr(uintptr_t addr) {
        uint64_t x = static_cast<uint64_t>(addr) >> 3;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<size_t>(x ^ (x >> 31));
    }

    void rehashTable(size_t requestedSize = 0) {
        size_t newSize = requestedSize;
        if (newSize == 0) {
            newSize = 2048;
            while (newSize < liveObjects * 4) {
                newSize *= 2;
            }
        }
        std::vector<uintptr_t> newBuckets(newSize, EMPTY_BUCKET);
        size_t mask = newSize - 1;
        size_t newCount = 0;
        for (uintptr_t val : buckets) {
            if (val != EMPTY_BUCKET && val != TOMBSTONE_BUCKET) {
                size_t idx = hashPtr(val) & mask;
                while (newBuckets[idx] != EMPTY_BUCKET) {
                    idx = (idx + 1) & mask;
                }
                newBuckets[idx] = val;
                newCount++;
            }
        }
        buckets = std::move(newBuckets);
        tableSize = newSize;
        bucketCount = newCount;
        tombstoneCount = 0;
    }

    void insertPayload(uintptr_t addr) {
        if ((bucketCount + tombstoneCount + 1) * 10 >= tableSize * 7) {
            size_t nextCap = (bucketCount * 2 >= tableSize) ? tableSize * 2 : tableSize;
            rehashTable(nextCap);
        }
        size_t mask = tableSize - 1;
        size_t idx = hashPtr(addr) & mask;
        size_t firstTombstone = tableSize;
        while (buckets[idx] != EMPTY_BUCKET) {
            if (buckets[idx] == addr) return;
            if (buckets[idx] == TOMBSTONE_BUCKET && firstTombstone == tableSize) {
                firstTombstone = idx;
            }
            idx = (idx + 1) & mask;
        }
        size_t target = (firstTombstone != tableSize) ? firstTombstone : idx;
        if (buckets[target] == TOMBSTONE_BUCKET && tombstoneCount > 0) {
            tombstoneCount--;
        }
        buckets[target] = addr;
        bucketCount++;
    }

    void erasePayload(uintptr_t addr) {
        size_t mask = tableSize - 1;
        size_t idx = hashPtr(addr) & mask;
        while (buckets[idx] != EMPTY_BUCKET) {
            if (buckets[idx] == addr) {
                buckets[idx] = TOMBSTONE_BUCKET;
                if (bucketCount > 0) bucketCount--;
                tombstoneCount++;
                return;
            }
            idx = (idx + 1) & mask;
        }
    }

    bool containsPayload(uintptr_t addr) const {
        if (tableSize == 0) return false;
        size_t mask = tableSize - 1;
        size_t idx = hashPtr(addr) & mask;
        while (buckets[idx] != EMPTY_BUCKET) {
            if (buckets[idx] == addr) return true;
            idx = (idx + 1) & mask;
        }
        return false;
    }

    size_t totalAllocated;
    size_t liveObjects;
    size_t liveBytes;
    size_t allocsSinceCollect;
    size_t bytesSinceCollect;
    size_t collectCount;
    GCHeader* objectList;
    std::vector<void**> roots;
    std::vector<GCHeader*> markWorklist;
    void* stackTop;
    size_t gcInhibitCount;
    std::vector<uintptr_t> buckets;
    size_t bucketCount;
    size_t tombstoneCount = 0;
    size_t tableSize;
    size_t byteBudget = 0;
};

/**
 * RAII guard to inhibit garbage collection during critical native expression evaluations.
 */
struct ScopedGCLock {
    GarbageCollector& gc;
    explicit ScopedGCLock(GarbageCollector& collector) : gc(collector) {
        gc.inhibitGC();
    }
    ~ScopedGCLock() {
        gc.resumeGC();
    }
};

} // namespace nevaarize

#endif // NEVAARIZE_GC_HPP
