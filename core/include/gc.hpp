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
#include <algorithm>
#include <csetjmp>
#include <mutex>

namespace nevaarize {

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
 * Object header for GC tracking.
 */
struct GCHeader {
    uint32_t size;
    uint8_t type;
    uint8_t marked : 1;
    uint8_t generation : 2;
    uint8_t reserved : 5;
    GCHeader* next;   // Intrusive linked list for allocated objects
};

/**
 * Thread-safe shared old-generation memory region for cross-thread async task payloads.
 */
class SharedMemoryRegion {
public:
    static SharedMemoryRegion& instance() {
        static SharedMemoryRegion shared(64 * 1024 * 1024);
        return shared;
    }

    explicit SharedMemoryRegion(size_t cap)
        : data(static_cast<uint8_t*>(malloc(cap)))
        , capacity(cap)
        , used(0) {}

    ~SharedMemoryRegion() {
        std::lock_guard<std::mutex> lock(mutex);
        if (data) free(data);
        for (const auto& block : overflow) {
            free(block.base);
        }
        overflow.clear();
        for (const auto& kv : trackedBlocks) {
            free(const_cast<uint8_t*>(kv.first));
        }
        trackedBlocks.clear();
    }

    void* allocate(size_t bytes, size_t alignment = 8) {
        std::lock_guard<std::mutex> lock(mutex);
        size_t alignedUsed = (used + alignment - 1) & ~(alignment - 1);
        if (alignedUsed + bytes <= capacity) {
            void* ptr = data + alignedUsed;
            used = alignedUsed + bytes;
            return ptr;
        }
        void* ptr = malloc(bytes);
        if (ptr) {
            overflow.push_back({static_cast<uint8_t*>(ptr), bytes});
        }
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
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        if (data && p >= data && p < (data + used)) return true;
        for (const auto& block : overflow) {
            if (p >= block.base && p < (block.base + block.size)) return true;
        }
        return false;
    }

    bool contains(const void* ptr) const {
        if (!ptr) return false;
        std::lock_guard<std::mutex> lock(mutex);
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        if (data && p >= data && p < (data + used)) return true;
        for (const auto& block : overflow) {
            if (p >= block.base && p < (block.base + block.size)) return true;
        }
        auto it = trackedBlocks.upper_bound(p);
        if (it != trackedBlocks.begin()) {
            --it;
            if (p < it->first + it->second) return true;
        }
        return false;
    }

private:
    struct OverflowBlock {
        uint8_t* base;
        size_t size;
    };
    uint8_t* data;
    size_t capacity;
    size_t used;
    mutable std::mutex mutex;
    std::vector<OverflowBlock> overflow;
    std::map<const uint8_t*, size_t> trackedBlocks;
};

inline void* initSharedHeader(void* mem, size_t size) {
    if (!mem) return nullptr;
    GCHeader* hdr = static_cast<GCHeader*>(mem);
    hdr->size = static_cast<uint32_t>(size);
    hdr->type = 0;
    hdr->marked = 1;      // Permanently marked so thread-local GC never sweeps
    hdr->generation = 2;  // Old/shared generation
    hdr->reserved = 0;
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
 * Non-moving mark-sweep garbage collector with O(1) live payload validation.
 */
class GarbageCollector {
public:
    static constexpr size_t INITIAL_BYTE_THRESHOLD = 1024 * 1024;
    static constexpr size_t INITIAL_ALLOC_THRESHOLD = 4096;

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
        , tableSize(2048) {
        buckets.assign(tableSize, 0);
        markWorklist.reserve(1024);
    }

    ~GarbageCollector() {
        GCHeader* cur = objectList;
        while (cur) {
            GCHeader* next = cur->next;
            std::free(cur);
            cur = next;
        }
        objectList = nullptr;
    }

    GarbageCollector(const GarbageCollector&) = delete;
    GarbageCollector& operator=(const GarbageCollector&) = delete;

    void setStackTop(void* top) { stackTop = top; }
    void* getStackTop() const { return stackTop; }

    void inhibitGC() { gcInhibitCount++; }
    void resumeGC() { if (gcInhibitCount > 0) gcInhibitCount--; }
    bool isGCLocked() const { return gcInhibitCount > 0; }

    /**
     * Allocate zeroed GC-tracked memory after checking adaptive collection thresholds.
     */
    void* allocate(size_t size) {
        if (!isGCLocked()) {
#ifdef NEVAARIZE_STRESS_GC
            if (allocsSinceCollect >= 2) {
                collectYoung();
            }
#else
            size_t byteLimit = std::max(INITIAL_BYTE_THRESHOLD, liveBytes);
            size_t allocLimit = std::max(INITIAL_ALLOC_THRESHOLD, liveObjects);
            if (bytesSinceCollect >= byteLimit || allocsSinceCollect >= allocLimit) {
                collectYoung();
            }
#endif
        }

        size_t totalSize = sizeof(GCHeader) + size;
        void* ptr = std::calloc(1, totalSize);
        if (!ptr) {
            if (!isGCLocked()) {
                collectFull();
                ptr = std::calloc(1, totalSize);
            }
            if (!ptr) {
                return nullptr;
            }
        }

        GCHeader* header = static_cast<GCHeader*>(ptr);
        header->size = static_cast<uint32_t>(size);
        header->type = 0;
        header->marked = 0;
        header->generation = 0;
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

        jmp_buf cpuRegs;
        setjmp(cpuRegs);

        volatile uintptr_t spilledRegs[6] = {0, 0, 0, 0, 0, 0};
#if defined(__x86_64__) || defined(_M_X64)
        __asm__ __volatile__(
            "mov %%rbx, %0\n\t"
            "mov %%rbp, %1\n\t"
            "mov %%r12, %2\n\t"
            "mov %%r13, %3\n\t"
            "mov %%r14, %4\n\t"
            "mov %%r15, %5\n\t"
            : "=m"(spilledRegs[0]), "=m"(spilledRegs[1]), "=m"(spilledRegs[2]),
              "=m"(spilledRegs[3]), "=m"(spilledRegs[4]), "=m"(spilledRegs[5])
            :
            : "memory"
        );
#endif
        for (size_t i = 0; i < 6; ++i) {
            if (spilledRegs[i]) {
                scanCandidatePointer(reinterpret_cast<void*>(spilledRegs[i]));
            }
        }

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

        if (high - low > 8 * 1024 * 1024) {
            low = high - (8 * 1024 * 1024);
        }

        low &= ~static_cast<uintptr_t>(sizeof(void*) - 1);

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

        if (hit && !hit->marked) {
            hit->marked = 1;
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
            if (header->size >= sizeof(uint32_t)) {
                uint32_t magic = *reinterpret_cast<const uint32_t*>(payload);
                if (magic == 0x4E455641) { // "NEVA" string contains no nested heap pointers
                    continue;
                }
            }

            size_t words = header->size / sizeof(void*);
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
            if (current->marked) {
                current->marked = 0;
                prev = &current->next;
                current = current->next;
            } else {
                GCHeader* dead = current;
                current = current->next;
                *prev = current;

                freedBytes += dead->size;
                freedObjects++;
                if (liveBytes >= dead->size) {
                    liveBytes -= dead->size;
                } else {
                    liveBytes = 0;
                }
                if (liveObjects > 0) {
                    liveObjects--;
                }

                uintptr_t payloadAddr = reinterpret_cast<uintptr_t>(dead) + sizeof(GCHeader);
                erasePayload(payloadAddr);
                std::free(dead);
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
