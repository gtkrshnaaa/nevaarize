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
#include <cerrno>
#include <string>
#include "runtime_policy.hpp"
#include <algorithm>
#include <csetjmp>
#include <limits>
#include <mutex>
#include <atomic>
#include <unistd.h>
#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace nevaarize {

inline thread_local size_t nvaGcRuntimeGuardDepth = 0;
inline thread_local uint8_t nvaSafepointFlag = 0;

#if defined(DEBUG)
inline bool gcDebugShouldFailAllocation() {
    static const size_t failAt = parseSizeEnv("NEVAARIZE_FAIL_ALLOC_AT", 0);
    if (failAt == 0) return false;
    static thread_local size_t allocationCount = 0;
    allocationCount++;
    return allocationCount == failAt;
}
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
    static constexpr uint64_t MARK_BIT = 1ull << 63;
    static constexpr uint64_t ARENA_BIT = 1ull << 62;
    static constexpr uint64_t YOUNG_BIT = 1ull << 61;
    static constexpr uint64_t AGE_BIT = 1ull << 60;
    static constexpr uint64_t SIZE_MASK = AGE_BIT - 1;

    uint64_t sizeAndMark;
    GCHeader* next;

    size_t size() const { return static_cast<size_t>(sizeAndMark & SIZE_MASK); }
    bool marked() const { return (sizeAndMark & MARK_BIT) != 0; }
    bool isArenaObject() const { return (sizeAndMark & ARENA_BIT) != 0; }
    bool isYoung() const { return (sizeAndMark & YOUNG_BIT) != 0; }
    bool aged() const { return (sizeAndMark & AGE_BIT) != 0; }
    void setMarked(bool value) {
        if (value) sizeAndMark |= MARK_BIT;
        else sizeAndMark &= ~MARK_BIT;
    }
    void setArenaObject(bool value) {
        if (value) sizeAndMark |= ARENA_BIT;
        else sizeAndMark &= ~ARENA_BIT;
    }
    void setYoung(bool value) {
        if (value) sizeAndMark |= YOUNG_BIT;
        else sizeAndMark &= ~(YOUNG_BIT | AGE_BIT);
    }
    void setAge(bool value) {
        if (value) sizeAndMark |= AGE_BIT;
        else sizeAndMark &= ~AGE_BIT;
    }
    void setSize(size_t size) {
        sizeAndMark = (sizeAndMark & ~SIZE_MASK) | static_cast<uint64_t>(size);
    }
};

/**
 * Thread-safe shared allocation registry for cross-thread async payloads and
 * immortal compile-time strings. Immortal strings use a fast bump arena whose
 * membership checks are lock-free; overflow and tracked async blocks fall back
 * to exact-size heap blocks tracked in ordered maps.
 */
class SharedMemoryRegion {
public:
    static constexpr size_t PERMANENT_ARENA_BYTES = 2 * 1024 * 1024;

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
        {
            std::lock_guard<std::mutex> lock(mutex);
            size_t used = permanentArenaUsed.load(std::memory_order_relaxed);
            size_t aligned = (used + 15u) & ~static_cast<size_t>(15u);
            if (aligned >= used && allocSize <= PERMANENT_ARENA_BYTES - aligned) {
                uint8_t* ptr = permanentArena + aligned;
                std::memset(ptr, 0, allocSize);
                permanentArenaUsed.store(aligned + allocSize, std::memory_order_release);
                return ptr;
            }
            hasOverflowPermanent.store(true, std::memory_order_release);
        }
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
        trackedActive.fetch_add(1, std::memory_order_release);
        taskBlocks.push_back(ptr);
        return ptr;
    }

    size_t permanentArenaUsedBytes() const {
        return permanentArenaUsed.load(std::memory_order_acquire);
    }

    void freeTrackedBatch(std::vector<void*>& taskBlocks) {
        if (taskBlocks.empty()) return;
        size_t removed = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (void* ptr : taskBlocks) {
                if (ptr) {
                    removed += trackedBlocks.erase(static_cast<const uint8_t*>(ptr));
                    std::free(ptr);
                }
            }
        }
        if (removed != 0) {
            trackedActive.fetch_sub(removed, std::memory_order_release);
        }
        taskBlocks.clear();
    }

    [[gnu::always_inline]] inline bool isPermanent(const void* ptr) const {
        if (!ptr) return false;
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        size_t used = permanentArenaUsed.load(std::memory_order_acquire);
        if (p >= permanentArena && p < permanentArena + used) return true;
        if (!hasOverflowPermanent.load(std::memory_order_acquire)) return false;
        return isPermanentOverflowSlow(p);
    }

    [[gnu::always_inline]] inline bool contains(const void* ptr) const {
        if (!ptr) return false;
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        size_t used = permanentArenaUsed.load(std::memory_order_acquire);
        if (p >= permanentArena && p < permanentArena + used) return true;
        bool overflow = hasOverflowPermanent.load(std::memory_order_acquire);
        bool tracked = trackedActive.load(std::memory_order_acquire) != 0;
        if (!overflow && !tracked) return false;
        return containsSlow(p, overflow, tracked);
    }

private:
    [[gnu::noinline]] bool isPermanentOverflowSlow(const uint8_t* p) const {
        std::lock_guard<std::mutex> lock(mutex);
        return mapContainsLocked(permanentBlocks, p);
    }

    [[gnu::noinline]] bool containsSlow(const uint8_t* p, bool overflow, bool tracked) const {
        std::lock_guard<std::mutex> lock(mutex);
        return (overflow && mapContainsLocked(permanentBlocks, p)) ||
               (tracked && mapContainsLocked(trackedBlocks, p));
    }

    static bool mapContainsLocked(const std::map<const uint8_t*, size_t>& blocks, const uint8_t* p) {
        auto it = blocks.upper_bound(p);
        if (it == blocks.begin()) return false;
        --it;
        return p < it->first + it->second;
    }

    mutable std::mutex mutex;
    alignas(64) uint8_t permanentArena[PERMANENT_ARENA_BYTES];
    std::atomic<size_t> permanentArenaUsed{0};
    std::atomic<bool> hasOverflowPermanent{false};
    std::atomic<size_t> trackedActive{0};
    std::map<const uint8_t*, size_t> permanentBlocks;
    std::map<const uint8_t*, size_t> trackedBlocks;
};

inline size_t normalizeByteBudget(size_t budget) {
    return budget == 0 ? std::numeric_limits<size_t>::max() : budget;
}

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
 * Annotate precise JIT frame slot ranges as defined for Valgrind Memcheck.
 * JIT-generated stack stores are not instrumented by Memcheck, so reading
 * registered frame slots would otherwise be reported as uninitialised even
 * though they are defined runtime roots. Outside Valgrind this is a no-op
 * instruction sequence with no library dependency.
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
    static constexpr size_t INITIAL_BYTE_THRESHOLD = 256 * 1024;
    static constexpr size_t INITIAL_ALLOC_THRESHOLD = 1024;
    static constexpr size_t LARGE_BYTE_THRESHOLD = 16 * 1024 * 1024;
    static constexpr size_t LARGE_ALLOC_THRESHOLD = 262144;
    static constexpr size_t MMAP_THRESHOLD = 4 * 1024 * 1024;

    GarbageCollector()
        : totalAllocated(0)
        , liveObjects(0)
        , liveBytes(0)
        , allocsSinceCollect(0)
        , bytesSinceCollect(0)
        , collectCount(0)
        , allocLimit(INITIAL_ALLOC_THRESHOLD)
        , byteLimit(INITIAL_BYTE_THRESHOLD)
        , gcInhibitCount(0)
        , bucketCount(0)
        , usedSlots(0)
        , tableSize(0)
        , tableLoadLimit(0)
        , byteBudget(std::numeric_limits<size_t>::max())
        , budgetRefreshCountdown(1024)
        , arenaBase(nullptr)
        , arenaBitmap(nullptr)
        , arenaUsed(0)
        , arenaUnavailable(false) {
        markWorklist.reserve(64);
        preciseFrames.reserve(32);
        oldContainers.reserve(256);
        if (std::getenv("NEVAARIZE_MAX_MEMORY_BYTES") != nullptr) syncByteBudget();
    }

    ~GarbageCollector() {
        auto releaseList = [&](GCHeader* head) {
            GCHeader* cur = head;
            while (cur) {
                GCHeader* next = cur->next;
                if (!isArenaBlock(cur)) {
                    rawRelease(cur, sizeof(GCHeader) + cur->size());
                }
                cur = next;
            }
        };
        releaseList(youngList);
        releaseList(oldList);
        youngList = nullptr;
        oldList = nullptr;
        for (void*& list : freeLists) {
            uintptr_t entry = reinterpret_cast<uintptr_t>(list);
            while (entry != 0) {
                void* node = reinterpret_cast<void*>(entry & ~static_cast<uintptr_t>(1));
                uintptr_t nextEntry = *reinterpret_cast<uintptr_t*>(node);
                if ((entry & 1u) == 0) std::free(node);
                entry = nextEntry;
            }
            list = nullptr;
        }
        releaseArena();
        for (ScopeChunk& chunk : scopeChunks) {
#if defined(__linux__)
            if (chunk.tags) ::munmap(chunk.tags, (chunk.capacity / 16u + 7u) / 8u);
            if (chunk.data) ::munmap(chunk.data, chunk.capacity);
#endif
        }
        scopeChunks.clear();
    }

    GarbageCollector(const GarbageCollector&) = delete;
    GarbageCollector& operator=(const GarbageCollector&) = delete;

    bool wouldExceedBudget(size_t bytes) const {
        if (liveBytes >= byteBudget) return bytes > 0;
        return bytes > byteBudget - liveBytes;
    }

    void inhibitGC() { gcInhibitCount++; }
    void resumeGC() { if (gcInhibitCount > 0) gcInhibitCount--; }
    bool isGCLocked() const { return gcInhibitCount > 0; }

    void pushPreciseFrame(void* rbp, size_t bytes) {
        if (!rbp || bytes == 0) return;
        preciseFrames.push_back({rbp, bytes});
    }

    void popPreciseFrame(void* rbp = nullptr) {
        if (preciseFrames.empty()) return;
        void* poppedRbp = nullptr;
        if (!rbp || preciseFrames.back().rbp == rbp) {
            poppedRbp = preciseFrames.back().rbp;
            preciseFrames.pop_back();
        } else {
            for (size_t i = preciseFrames.size(); i-- > 0;) {
                if (preciseFrames[i].rbp == rbp) {
                    poppedRbp = preciseFrames[i].rbp;
                    preciseFrames.resize(i);
                    break;
                }
            }
        }
        if (!poppedRbp) return;
        exitAllocationScopeIfOwner(poppedRbp);
        if (deferredGcRequested && preciseFrames.size() <= 2) {
            deferredGcRequested = false;
            nvaSafepointFlag = 1;
        }
    }

    void unwindPreciseFramesTo(void* rbp) {
        while (!preciseFrames.empty() && preciseFrames.back().rbp != rbp) {
            preciseFrames.pop_back();
        }
        if (scopeActive && scopeOwner) {
            bool ownerAlive = false;
            for (const auto& fr : preciseFrames) {
                if (fr.rbp == scopeOwner) { ownerAlive = true; break; }
            }
            if (!ownerAlive) endAllocationScope();
        }
    }

    void prefaultNextPages() {
        if (arenaBase && arenaUsed < ARENA_BYTES) {
            uintptr_t base = reinterpret_cast<uintptr_t>(arenaBase);
            uintptr_t next = (base + arenaUsed + 4095u) & ~static_cast<uintptr_t>(4095u);
            if (next < base + ARENA_BYTES) {
                *reinterpret_cast<volatile uint8_t*>(next) = 0;
                if (arenaBitmap) {
                    size_t idx = static_cast<size_t>((next - base) >> 4);
                    arenaBitmap[idx] = 0;
                }
            }
        }
        for (ScopeChunk& chunk : scopeChunks) {
            if (!chunk.data || chunk.used >= chunk.capacity) continue;
            uintptr_t base = reinterpret_cast<uintptr_t>(chunk.data);
            uintptr_t next = (base + chunk.used + 4095u) & ~static_cast<uintptr_t>(4095u);
            if (next < base + chunk.capacity) {
                *reinterpret_cast<volatile uint8_t*>(next) = 0;
                if (chunk.tags) {
                    size_t nextOffset = static_cast<size_t>(next - base);
                    size_t slot = nextOffset >> 4;
                    chunk.tags[slot >> 3] = static_cast<uint8_t>(chunk.tags[slot >> 3]);
                }
            }
        }
    }

    bool shouldRequestLineReclaim() const {
        return true;
    }

    void requestFullReclaim() {
        forceFullGcAtSafepoint = true;
        nvaSafepointFlag = 1;
    }

    void resetPreciseFrames() {
        preciseFrames.clear();
        endAnyAllocationScope();
        nvaGcRuntimeGuardDepth = 0;
    }

    size_t preciseFrameDepth() const { return preciseFrames.size(); }

    /**
     * Allocate zeroed GC-tracked memory after checking adaptive collection thresholds.
     */
    void* allocate(size_t size) {
        if (size > (std::numeric_limits<size_t>::max() - sizeof(GCHeader)) ||
            size >= static_cast<size_t>(GCHeader::AGE_BIT)) {
            return nullptr;
        }
        if (scopeActive) return allocateScopedImpl(size, true);
        if (!budgetInitialized && totalAllocated + size >= (16ULL << 20)) syncByteBudget();
        if (--budgetRefreshCountdown == 0) {
            budgetRefreshCountdown = 1024;
            if (budgetInitialized) syncByteBudget();
        }
        if (nvaGcRuntimeGuardDepth > 0) {
            return allocateDeferred(size);
        }
#if defined(DEBUG)
        if (gcDebugShouldFailAllocation()) return nullptr;
#endif
        size_t totalSize = sizeof(GCHeader) + size;
        const bool collectionsDeferred = false;
        auto exceedsBudget = [&]() {
            if (byteBudget == 0) return false;
            if (liveBytes >= byteBudget) return size > 0;
            return size > byteBudget - liveBytes;
        };
        if (exceedsBudget() && !isGCLocked() && !collectionsDeferred) {
            collectFull();
        }
        if (exceedsBudget()) {
            return nullptr;
        }
        if (!isGCLocked() && !collectionsDeferred) {
#ifdef NEVAARIZE_STRESS_GC
            if (allocsSinceCollect >= 2) {
                collectYoung();
            }
#else
            if (byteBudget != std::numeric_limits<size_t>::max()) {
                const bool adaptive = adaptiveThresholdsActive(byteBudget);
                const size_t byteFloor = adaptive ? INITIAL_BYTE_THRESHOLD : LARGE_BYTE_THRESHOLD;
                const size_t allocFloor = adaptive ? INITIAL_ALLOC_THRESHOLD : LARGE_ALLOC_THRESHOLD;
                size_t byteLimit = std::max(byteFloor, liveBytes);
                size_t allocLimit = std::max(allocFloor, liveObjects);
                bool pendingCrossesLimit = totalSize <= byteLimit
                    ? bytesSinceCollect >= byteLimit - totalSize
                    : (bytesSinceCollect > 0);
                if (bytesSinceCollect >= byteLimit || allocsSinceCollect >= allocLimit ||
                    (liveObjects > 0 && pendingCrossesLimit)) {
                    collectYoung();
                }
            }
#endif
        }
        bool fromArena = false;
        void* ptr = rawAllocate(totalSize, fromArena);
        if (!ptr) {
            if (!isGCLocked() && !collectionsDeferred) {
                collectFull();
                ptr = rawAllocate(totalSize, fromArena);
            }
            if (!ptr) {
                return nullptr;
            }
        }

        GCHeader* header = static_cast<GCHeader*>(ptr);
        header->sizeAndMark = static_cast<uint64_t>(size) |
            GCHeader::YOUNG_BIT |
            (fromArena ? GCHeader::ARENA_BIT : 0);
        header->next = youngList;
        youngList = header;

        uint8_t* payload = static_cast<uint8_t*>(ptr) + sizeof(GCHeader);
        if (totalSize < MMAP_THRESHOLD) {
            std::memset(payload, 0, size);
        }
        insertPayload(reinterpret_cast<uintptr_t>(payload), fromArena);

        liveObjects++;
        liveBytes += size;
        youngObjects++;
        youngBytes += size;
        totalAllocated += size;
        allocsSinceCollect++;
        bytesSinceCollect += totalSize;
        markSafepointFlagIfNeeded(size);

        return payload;
    }

    void* allocateDeferred(size_t size) {
        return allocateDeferredImpl<true>(size);
    }

    void* allocateDeferredNoZero(size_t size) {
        return allocateDeferredImpl<false>(size);
    }

    void* allocateScopedImpl(size_t size, bool zero) {
        constexpr size_t kMinChunk = 4u * 1024u * 1024u;
        if (size > (std::numeric_limits<size_t>::max() - sizeof(GCHeader) - 15u)) return nullptr;
        size_t total = (sizeof(GCHeader) + size + 15u) & ~static_cast<size_t>(15u);
        if (total < sizeof(GCHeader) + 16u) total = sizeof(GCHeader) + 16u;
        ScopeChunk* chunk = nullptr;
        while (scopeChunkCursor < scopeChunks.size()) {
            ScopeChunk& candidate = scopeChunks[scopeChunkCursor];
            if (candidate.used + total <= candidate.capacity) { chunk = &candidate; break; }
            ++scopeChunkCursor;
        }
        if (!chunk) {
#if defined(__linux__)
            size_t cap = (total > kMinChunk ? total : kMinChunk);
            cap = (cap + 4095u) & ~static_cast<size_t>(4095u);
            void* mem = ::mmap(nullptr, cap, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (mem == MAP_FAILED) return nullptr;
            size_t tagBytes = (cap / 16u + 7u) / 8u;
            void* tags = ::mmap(nullptr, tagBytes, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (tags == MAP_FAILED) {
                ::munmap(mem, cap);
                return nullptr;
            }
            ScopeChunk fresh;
            fresh.data = static_cast<uint8_t*>(mem);
            fresh.tags = static_cast<uint8_t*>(tags);
            fresh.capacity = cap;
            fresh.used = 0;
            scopeChunks.push_back(fresh);
            scopeChunkCursor = scopeChunks.size() - 1;
            chunk = &scopeChunks.back();
#else
            return nullptr;
#endif
        }
        uint8_t* headerPtr = chunk->data + chunk->used;
        chunk->used += total;
        if (scopeChunkCursor == 0 && chunk == &scopeChunks[0]) {
            scopeFastBase = chunk->data;
            scopeFastTags = chunk->tags;
            scopeFastUsed = chunk->used;
        }
        GCHeader* header = reinterpret_cast<GCHeader*>(headerPtr);
        header->sizeAndMark = static_cast<uint64_t>(size);
        header->next = nullptr;
        uint8_t* payload = headerPtr + sizeof(GCHeader);
        size_t tagIndex = static_cast<size_t>(payload - chunk->data) >> 4;
        chunk->tags[tagIndex >> 3] |= static_cast<uint8_t>(1u << (tagIndex & 7u));
        if (zero && size > 0) std::memset(payload, 0, size);
        return payload;
    }

    void endAllocationScope() {
        scopeActive = false;
        scopeOwner = nullptr;
        for (ScopeChunk& chunk : scopeChunks) {
            if (chunk.tags && chunk.used > 0) {
                size_t slots = chunk.used >> 4;
                std::memset(chunk.tags, 0, (slots + 7u) / 8u);
            }
            chunk.used = 0;
        }
        scopeChunkCursor = 0;
        scopeFastUsed = 0;
        if (!scopeChunks.empty()) {
            scopeFastBase = scopeChunks[0].data;
            scopeFastTags = scopeChunks[0].tags;
        }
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
     * Mark roots from registered JIT frame descriptors. Every JIT frame reserves
     * contiguous 16-byte slots and stores value words at the first word of each
     * slot; only those exact words are inspected, never arbitrary native stack
     * memory or stale C++ helper frames.
     */
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((no_sanitize("address")))
    __attribute__((noinline))
#endif
    void markPreciseFrames(const uintptr_t* regs = nullptr, size_t regCount = 0) {
        for (const PreciseFrame& frame : preciseFrames) {
            if (!frame.rbp || frame.bytes == 0 || frame.bytes > (1ull << 26)) continue;
            uintptr_t high = reinterpret_cast<uintptr_t>(frame.rbp);
            uintptr_t low = high - frame.bytes;
            if (low >= high) continue;
            gcMarkStackDefinedForValgrind(reinterpret_cast<const void*>(low), frame.bytes);
            for (uintptr_t p = low; p + sizeof(void*) <= high; p += 16) {
                void* candidate = *reinterpret_cast<void**>(p);
                if (candidate) scanCandidatePointer(candidate);
            }
        }
        for (size_t i = 0; i < regCount; ++i) {
            if (regs[i]) {
                scanCandidatePointer(reinterpret_cast<void*>(regs[i]));
            }
        }
    }

    /**
     * Evaluate a candidate pointer using exact live payload hash lookups before dereferencing.
     */
    [[gnu::always_inline]] inline void scanCandidatePointer(void* candidate) {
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

        if (hit && !hit->marked() && (!markingYoungOnly || hit->isYoung())) {
            hit->setMarked(true);
            markWorklist.push_back(hit);
        }
    }

    /**
     * Mark a value word only when its companion runtime type tag is a heap reference type.
     * Reference tags are STRING(4), ARRAY(5), MAP(6), STRUCT(7), and ASYNC_HANDLE(10).
     */
    static inline bool isReferenceTypeTag(int64_t type) {
        return type == 4 || type == 5 || type == 6 || type == 7 || type == 10;
    }

    void markTypedSlot(int64_t value, int64_t type) {
        if (!isReferenceTypeTag(type) || value == 0) return;
        scanCandidatePointer(reinterpret_cast<void*>(static_cast<intptr_t>(value)));
    }

    /**
     * Iteratively drain the mark worklist and trace typed interior GC pointers without C++ recursion.
     */
    void scanObjectChildren(GCHeader* header) {
        constexpr size_t kArrayDataOffset = 24;
        constexpr size_t kMapEntriesOffset = 24;
        constexpr size_t kMapEntrySize = 24;
        constexpr size_t kMapEntryStateOffset = 16;
        constexpr size_t kMapEntryKeyTypeOffset = 17;
        constexpr size_t kMapEntryValTypeOffset = 18;
        constexpr size_t kStructFieldsOffset = 16;
        constexpr size_t kStructFieldSize = 16;

            uint8_t* payload = reinterpret_cast<uint8_t*>(header) + sizeof(GCHeader);
            size_t payloadSize = header->size();
            if (payloadSize >= sizeof(uint32_t)) {
                uint32_t magic = *reinterpret_cast<const uint32_t*>(payload);
                if (magic == 0x4E455641) { // "NEVA" string contains no nested heap pointers
            return;
                }
                if (magic == 0x41525259) { // "ARRY" JITArray: trace only live reference elements or forwarding pointer
                    if (payloadSize >= kArrayDataOffset) {
                        int64_t capacity = *reinterpret_cast<const int64_t*>(payload + 8);
                        int64_t size = *reinterpret_cast<const int64_t*>(payload + 16);
                        if (size < 0) {
                            void* forwarded = *reinterpret_cast<void* const*>(payload + kArrayDataOffset);
                            if (forwarded) scanCandidatePointer(forwarded);
                        } else if (size > 0) {
                            uint32_t arrayElemType = *reinterpret_cast<const uint32_t*>(payload + 4);
                            if (capacity <= 0 || capacity >= (1ll << 40)) capacity = size;
                            if (size > capacity) size = capacity;
                            if (arrayElemType == 254u || arrayElemType == 0u || arrayElemType == 1u || arrayElemType == 2u || arrayElemType == 3u) {
                        return;
                            }
                            size_t maxSlots = (payloadSize - kArrayDataOffset) / sizeof(void*);
                            if (static_cast<size_t>(size) > maxSlots) size = static_cast<int64_t>(maxSlots);
                            const uint8_t* data = payload + kArrayDataOffset;
                            if (arrayElemType == 255u) {
                                size_t tagsOffset = kArrayDataOffset + static_cast<size_t>(capacity) * sizeof(void*);
                                size_t tagCount = payloadSize > tagsOffset ? payloadSize - tagsOffset : 0;
                                if (static_cast<size_t>(size) > tagCount) size = static_cast<int64_t>(tagCount);
                                for (int64_t i = 0; i < size; ++i) {
                                    uint8_t elemType = payload[tagsOffset + static_cast<size_t>(i)];
                                    if (elemType >= 4 && elemType <= 7) {
                                        void* slotVal = *reinterpret_cast<void* const*>(data + static_cast<size_t>(i) * sizeof(void*));
                                        if (slotVal) scanCandidatePointer(slotVal);
                                    }
                                }
                            } else {
                                for (int64_t i = 0; i < size; ++i) {
                                    void* slotVal = *reinterpret_cast<void* const*>(data + static_cast<size_t>(i) * sizeof(void*));
                                    if (slotVal) scanCandidatePointer(slotVal);
                                }
                            }
                        }
                    }
            return;
                }
                if (magic == 0x4D415053) { // "MAPS" JITMap: trace occupied keys/values or a forwarding pointer
                    if (payloadSize >= kMapEntriesOffset + sizeof(void*)) {
                        int64_t capacity = *reinterpret_cast<const int64_t*>(payload + 8);
                        int64_t size = *reinterpret_cast<const int64_t*>(payload + 16);
                        if (size < 0) {
                            void* forwarded = *reinterpret_cast<void* const*>(payload + kMapEntriesOffset);
                            if (forwarded) scanCandidatePointer(forwarded);
                    return;
                        }
                        if (capacity > 0 && size > 0 && capacity < (1ll << 40)) {
                            size_t maxEntries = (payloadSize - kMapEntriesOffset) / kMapEntrySize;
                            if (static_cast<size_t>(capacity) > maxEntries) capacity = static_cast<int64_t>(maxEntries);
                            if (size > capacity) size = capacity;
                            int64_t occupied = 0;
                            for (int64_t i = 0; i < capacity; ++i) {
                                const uint8_t* entry = payload + kMapEntriesOffset + static_cast<size_t>(i) * kMapEntrySize;
                                if (entry[kMapEntryStateOffset] != 1) continue;
                                ++occupied;
                                int8_t keyType = static_cast<int8_t>(entry[kMapEntryKeyTypeOffset]);
                                int8_t valType = static_cast<int8_t>(entry[kMapEntryValTypeOffset]);
                                if (isReferenceTypeTag(keyType)) {
                                    int64_t key = *reinterpret_cast<const int64_t*>(entry);
                                    if (key) scanCandidatePointer(reinterpret_cast<void*>(static_cast<intptr_t>(key)));
                                }
                                if (isReferenceTypeTag(valType)) {
                                    int64_t value = *reinterpret_cast<const int64_t*>(entry + 8);
                                    if (value) scanCandidatePointer(reinterpret_cast<void*>(static_cast<intptr_t>(value)));
                                }
                                if (occupied >= size) break;
                            }
                        }
                    }
            return;
                }
                if (magic == 0x53545255) { // "STRU" JITStruct: trace reference-typed field values only
                    if (payloadSize >= kStructFieldsOffset + 4) {
                        uint32_t count = *reinterpret_cast<const uint32_t*>(payload + 4);
                        size_t maxFields = (payloadSize - kStructFieldsOffset) / kStructFieldSize;
                        size_t fields = std::min<size_t>(count, maxFields);
                        for (size_t i = 0; i < fields; ++i) {
                            const uint8_t* field = payload + kStructFieldsOffset + i * kStructFieldSize;
                            int64_t value = *reinterpret_cast<const int64_t*>(field);
                            int64_t type = *reinterpret_cast<const int64_t*>(field + 8);
                            markTypedSlot(value, type);
                        }
                    }
            return;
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

    void drainMarkWorklist() {
        while (!markWorklist.empty()) {
            GCHeader* header = markWorklist.back();
            markWorklist.pop_back();
            scanObjectChildren(header);
        }
    }

    static bool payloadMayContainReferences(GCHeader* header) {
        if (!header || header->size() < sizeof(uint32_t)) return true;
        const uint8_t* payload = reinterpret_cast<const uint8_t*>(header) + sizeof(GCHeader);
        uint32_t magic = *reinterpret_cast<const uint32_t*>(payload);
        if (magic == 0x4E455641) return false; // "NEVA" immutable string
        return true;
    }

    void releaseDeadObject(GCHeader* dead) {
        const size_t deadSize = dead->size();
        liveBytes -= deadSize;
        --liveObjects;
        if (dead->isArenaObject()) {
            const uintptr_t arenaBaseAddr = reinterpret_cast<uintptr_t>(arenaBase);
            const uintptr_t payloadAddr = reinterpret_cast<uintptr_t>(dead) + sizeof(GCHeader);
            arenaBitmap[(payloadAddr - arenaBaseAddr) >> 4] = 0;
            const size_t totalSize = sizeof(GCHeader) + deadSize;
            const size_t classSize = (totalSize + 15u) & ~static_cast<size_t>(15u);
            const size_t index = (classSize / 16u) - 1u;
            *reinterpret_cast<void**>(dead) = freeLists[index];
            freeLists[index] = reinterpret_cast<void*>(
                reinterpret_cast<uintptr_t>(dead) | static_cast<uintptr_t>(1));
        } else {
            const uintptr_t payloadAddr = reinterpret_cast<uintptr_t>(dead) + sizeof(GCHeader);
            erasePayloadHash(payloadAddr);
            rawFree(dead, sizeof(GCHeader) + deadSize);
        }
    }

    void maybeCompactPayloadTable() {
        if (usedSlots > 0 && (tombstoneCount > tableSize / 2 ||
                              (tableSize > 2048 && bucketCount * 4 < tableSize))) {
            rehashTable();
        }
    }

    void sweepYoung() {
        GCHeader* current = youngList;
        GCHeader* keptYoung = nullptr;
        youngList = nullptr;
        while (current) {
            GCHeader* next = current->next;
            if (current->marked()) {
                current->setMarked(false);
                if (current->aged()) {
                    current->setYoung(false);
                    current->next = oldList;
                    oldList = current;
                    youngObjects--;
                    youngBytes -= current->size();
                    if (payloadMayContainReferences(current)) oldContainers.push_back(current);
                } else {
                    current->setAge(true);
                    current->next = keptYoung;
                    keptYoung = current;
                }
            } else {
                youngObjects--;
                youngBytes -= current->size();
                releaseDeadObject(current);
            }
            current = next;
        }
        youngList = keptYoung;
        maybeCompactPayloadTable();
    }

    void sweepFull() {
        GCHeader* newOld = nullptr;
        auto sweepList = [&](GCHeader* list) {
            GCHeader* current = list;
            while (current) {
                GCHeader* next = current->next;
                if (current->marked()) {
                    current->setMarked(false);
                    current->setYoung(false);
                    current->next = newOld;
                    newOld = current;
                } else {
                    releaseDeadObject(current);
                }
                current = next;
            }
        };
        sweepList(youngList);
        youngList = nullptr;
        sweepList(oldList);
        oldList = newOld;
        youngObjects = 0;
        youngBytes = 0;
        oldContainers.clear();
        for (GCHeader* cur = oldList; cur; cur = cur->next) {
            if (payloadMayContainReferences(cur)) oldContainers.push_back(cur);
        }
        maybeCompactPayloadTable();
    }

    /**
     * Collect unreachable objects from explicit roots, precise JIT frame maps,
     * and an optional register snapshot captured at a JIT safepoint.
     */
    void collectWithPreciseRoots(bool full, const uintptr_t* regs = nullptr, size_t regCount = 0) {
        nevaarize::ResourceBudget::instance().refreshIfDue();
        syncByteBudget();
        if (isGCLocked()) return;
        collectCount++;
        markWorklist.clear();
        markingYoungOnly = !full;
        markFromRoots();
        markPreciseFrames(regs, regCount);
        if (!full) {
            for (GCHeader* container : oldContainers) {
                if (container) scanObjectChildren(container);
            }
        }
        drainMarkWorklist();
        if (full) {
            sweepFull();
            minorsSinceFull = 0;
        } else {
            sweepYoung();
            minorsSinceFull++;
        }
        markingYoungOnly = false;
        allocsSinceCollect = 0;
        bytesSinceCollect = 0;
        deferredGcRequested = false;
        const bool adaptive = adaptiveThresholdsActive(byteBudget);
        const size_t allocFloor = adaptive ? INITIAL_ALLOC_THRESHOLD : LARGE_ALLOC_THRESHOLD;
        const size_t byteFloor = adaptive ? INITIAL_BYTE_THRESHOLD : LARGE_BYTE_THRESHOLD;
        size_t adaptiveAlloc = liveObjects > (std::numeric_limits<size_t>::max() / 2)
            ? std::numeric_limits<size_t>::max() : liveObjects * 2;
        size_t adaptiveBytes = liveBytes > (std::numeric_limits<size_t>::max() / 2)
            ? std::numeric_limits<size_t>::max() : liveBytes * 2;
        allocLimit = adaptiveAlloc > allocFloor ? adaptiveAlloc : allocFloor;
        byteLimit = adaptiveBytes > byteFloor ? adaptiveBytes : byteFloor;
        nvaSafepointFlag = 0;
        verifyCollectInvariantsOrAbort();
    }

    void collectYoung() {
        if (nvaGcRuntimeGuardDepth != 0) return;
        if (minorsSinceFull + 1 >= MINOR_COLLECTIONS_PER_FULL) {
            collectWithPreciseRoots(true);
            return;
        }
        collectWithPreciseRoots(false);
    }

    void collectFull() {
        if (nvaGcRuntimeGuardDepth != 0) return;
        collectWithPreciseRoots(true);
    }

    bool shouldCollectAtSafepoint() const {
        if (scopeActive || isGCLocked() || nvaGcRuntimeGuardDepth != 0) return false;
        if (forceFullGcAtSafepoint) return true;
#ifdef NEVAARIZE_STRESS_GC
        if (allocsSinceCollect >= 2) return true;
        if (byteBudget != std::numeric_limits<size_t>::max()) {
            size_t remaining = byteBudget > liveBytes ? byteBudget - liveBytes : 0;
            if (remaining == 0 || bytesSinceCollect >= remaining / 2 ||
                liveBytes >= byteBudget / 8) return true;
        }
        return false;
#else
        if (byteBudget == std::numeric_limits<size_t>::max()) return false;
        if (bytesSinceCollect >= byteLimit || allocsSinceCollect >= allocLimit) return true;
        {
            size_t remaining = byteBudget > liveBytes ? byteBudget - liveBytes : 0;
            if (remaining == 0 || bytesSinceCollect >= remaining / 2) return true;
            if (liveBytes >= byteBudget / 8) return true;
        }
        return false;
#endif
    }

    void safepoint(const uintptr_t* regs, size_t regCount) {
        if (!shouldCollectAtSafepoint()) return;
        const bool forced = forceFullGcAtSafepoint;
        forceFullGcAtSafepoint = false;
        bool full = forced || (minorsSinceFull + 1 >= MINOR_COLLECTIONS_PER_FULL);
        if (byteBudget != std::numeric_limits<size_t>::max()) {
            size_t remaining = byteBudget > liveBytes ? byteBudget - liveBytes : 0;
            if (remaining == 0 || liveBytes >= byteBudget / 4 ||
                bytesSinceCollect >= remaining / 2) {
                full = true;
            }
        }
        collectWithPreciseRoots(full, regs, regCount);
    }

    /**
     * Mechanically check collector bookkeeping invariants. Used by tests and optional runtime verification.
     */
    bool verifyInvariants(std::string& error) const {
        if (markWorklist.empty() == false) {
            error = "mark worklist is not drained";
            return false;
        }
        size_t countedObjects = 0;
        size_t countedBytes = 0;
        size_t countedYoungObjects = 0;
        size_t countedYoungBytes = 0;
        auto verifyList = [&](GCHeader* head, bool expectYoung) -> bool {
            for (GCHeader* cur = head; cur; cur = cur->next) {
                if (cur->marked()) {
                    error = "mark bit remains set outside collection";
                    return false;
                }
                if (cur->isYoung() != expectYoung) {
                    error = "object generation bit diverges from list membership";
                    return false;
                }
                if (!expectYoung && cur->aged()) {
                    error = "old generation object retains age bit";
                    return false;
                }
                size_t size = cur->size();
                if (size >= static_cast<size_t>(GCHeader::AGE_BIT)) {
                    error = "object header size overflow";
                    return false;
                }
                if (!containsPayload(reinterpret_cast<uintptr_t>(cur) + sizeof(GCHeader))) {
                    error = "object payload missing from live lookup table";
                    return false;
                }
                countedObjects++;
                countedBytes += size;
                if (expectYoung) {
                    countedYoungObjects++;
                    countedYoungBytes += size;
                }
            }
            return true;
        };
        if (!verifyList(youngList, true)) return false;
        if (!verifyList(oldList, false)) return false;
        if (countedObjects != liveObjects) {
            error = "liveObjects count diverges from object lists";
            return false;
        }
        if (countedYoungObjects != youngObjects || countedYoungBytes != youngBytes) {
            error = "young generation counters diverge from young list";
            return false;
        }
        if (countedBytes != liveBytes) {
            error = "liveBytes count diverges from object list";
            return false;
        }
        size_t countedBuckets = 0;
        for (uintptr_t val : buckets) {
            if (val != EMPTY_BUCKET && val != TOMBSTONE_BUCKET) countedBuckets++;
        }
        if (countedBuckets != bucketCount) {
            error = "payload bucket count diverges from lookup table";
            return false;
        }
        size_t arenaCounted = 0;
        if (arenaBase) {
            const size_t usedSlots = arenaUsed >> 4;
            for (size_t slot = 0; slot < usedSlots; ++slot) {
                if (arenaBitmap[slot] != 0) ++arenaCounted;
            }
        }
        if (bucketCount + arenaCounted != liveObjects) {
            error = "live lookup structures do not match live object count";
            return false;
        }
        if (markWorklist.capacity() < 64) {
            error = "mark worklist capacity unexpectedly collapsed";
            return false;
        }
        return true;
    }

    void verifyCollectInvariantsOrAbort() const {
        static const bool verifyEnabled = parseBooleanishEnv("NEVAARIZE_GC_VERIFY");
        if (!verifyEnabled) return;
        std::string error;
        if (!verifyInvariants(error)) {
            constexpr const char prefix[] = "[Nevaarize GC] invariant violation: ";
            const char* parts[] = {prefix, error.c_str(), "\n"};
            for (const char* part : parts) {
                size_t length = std::strlen(part);
                size_t offset = 0;
                while (offset < length) {
                    ssize_t n = ::write(2, part + offset, length - offset);
                    if (n > 0) offset += static_cast<size_t>(n);
                    else if (n < 0 && errno == EINTR) continue;
                    else break;
                }
            }
            std::abort();
        }
    }

    size_t getTotalAllocated() const { return totalAllocated; }
    size_t getCollectCount() const { return collectCount; }
    size_t getRootCount() const { return roots.size(); }
    size_t getPreciseFrameDepth() const { return preciseFrames.size(); }
    size_t getLiveObjects() const { return liveObjects; }
    size_t getLiveBytes() const { return liveBytes; }
    bool isTrackedPayload(uintptr_t addr) const { return containsPayload(addr); }

    bool inAllocationScope() const { return scopeActive; }
    void deferSafepoint() { deferredGcRequested = true; }
    void enterAllocationScope(void* ownerRbp) {
        if (scopeActive) return;
        scopeActive = true;
        scopeOwner = ownerRbp;
        scopeChunkCursor = 0;
        for (ScopeChunk& chunk : scopeChunks) {
            if (chunk.tags && chunk.used > 0) {
                size_t slots = chunk.used >> 4;
                std::memset(chunk.tags, 0, (slots + 7u) / 8u);
            }
            chunk.used = 0;
        }
        scopeFastUsed = 0;
        if (!scopeChunks.empty()) {
            scopeFastBase = scopeChunks[0].data;
            scopeFastTags = scopeChunks[0].tags;
        }
    }
    void exitAllocationScopeIfOwner(void* ownerRbp) {
        if (scopeActive && ownerRbp && scopeOwner == ownerRbp) endAllocationScope();
    }
    void endAnyAllocationScope() {
        if (scopeActive) endAllocationScope();
    }

private:
    static bool adaptiveThresholdsActive(size_t budget) {
        return budget != std::numeric_limits<size_t>::max() && budget <= (64ULL << 20);
    }

    void syncByteBudget() {
        byteBudget = normalizeByteBudget(nevaarize::memoryBudgetBytes());
        budgetInitialized = true;
    }

    template <bool ZeroPayload>
    void* allocateDeferredImpl(size_t size) {
        if (size >= static_cast<size_t>(GCHeader::AGE_BIT)) return nullptr;
        if (scopeActive) return allocateScopedImpl(size, ZeroPayload);
#if defined(DEBUG)
        if (gcDebugShouldFailAllocation()) return nullptr;
#endif
        if (!budgetInitialized && totalAllocated + size >= (16ULL << 20)) syncByteBudget();
        if (--budgetRefreshCountdown == 0) {
            budgetRefreshCountdown = 1024;
            if (budgetInitialized) syncByteBudget();
        }
        size_t totalSize = sizeof(GCHeader) + size;
        if (liveBytes >= byteBudget) {
            if (size > 0) return nullptr;
        } else if (size > byteBudget - liveBytes) {
            return nullptr;
        }
        bool fromArena = false;
        void* ptr = rawAllocate(totalSize, fromArena);
        if (!ptr) return nullptr;
        GCHeader* header = static_cast<GCHeader*>(ptr);
        header->sizeAndMark = static_cast<uint64_t>(size) |
            GCHeader::YOUNG_BIT |
            (fromArena ? GCHeader::ARENA_BIT : 0);
        header->next = youngList;
        youngList = header;
        uint8_t* payload = static_cast<uint8_t*>(ptr) + sizeof(GCHeader);
        if constexpr (ZeroPayload) {
            if (totalSize < MMAP_THRESHOLD) {
                std::memset(payload, 0, size);
            }
        }
        insertPayload(reinterpret_cast<uintptr_t>(payload), fromArena);
        liveObjects++;
        liveBytes += size;
        youngObjects++;
        youngBytes += size;
        totalAllocated += size;
        allocsSinceCollect++;
        bytesSinceCollect += totalSize;
        markSafepointFlagIfNeeded(size);
        return payload;
    }

    [[gnu::always_inline]] inline void requestSafepoint(size_t allocationSize) {
        constexpr size_t kDeferredBytesCap = 8u * 1024u * 1024u;
        bool urgent = bytesSinceCollect >= kDeferredBytesCap ||
                      (allocationSize >= 1024 && byteBudget != std::numeric_limits<size_t>::max() &&
                       (liveBytes >= byteBudget / 8 || bytesSinceCollect >= byteBudget / 2));
        if (preciseFrames.size() <= 2 || urgent) {
            nvaSafepointFlag = 1;
        } else {
            deferredGcRequested = true;
        }
    }

    [[gnu::always_inline]] inline void markSafepointFlagIfNeeded(size_t allocationSize) {
#ifdef NEVAARIZE_STRESS_GC
        (void)allocationSize;
        if (allocsSinceCollect >= 2) {
            requestSafepoint(allocationSize);
            return;
        }
        if (byteBudget != std::numeric_limits<size_t>::max()) {
            size_t remaining = byteBudget > liveBytes ? byteBudget - liveBytes : 0;
            if (remaining == 0 || bytesSinceCollect >= remaining / 2 ||
                liveBytes >= byteBudget / 8) {
                requestSafepoint(allocationSize);
            }
        }
#else
        if (byteBudget == std::numeric_limits<size_t>::max()) return;
        if (allocsSinceCollect >= allocLimit || bytesSinceCollect >= byteLimit) {
            requestSafepoint(allocationSize);
            return;
        }
        if (allocationSize >= 1024) {
            size_t remaining = byteBudget > liveBytes ? byteBudget - liveBytes : 0;
            if (remaining == 0 || bytesSinceCollect >= remaining / 2 || liveBytes >= byteBudget / 8) {
                requestSafepoint(allocationSize);
            }
        }
#endif
    }

    static constexpr size_t POOL_MAX_TOTAL = 1024;
    static constexpr size_t POOL_CLASSES = POOL_MAX_TOTAL / 16;

    [[gnu::always_inline]] void* rawAllocate(size_t totalSize, bool& fromArena) {
        fromArena = false;
        if (totalSize <= POOL_MAX_TOTAL) {
            size_t classSize = (totalSize + 15u) & ~static_cast<size_t>(15u);
            size_t index = (classSize / 16u) - 1u;
            void*& head = freeLists[index];
            if (head) {
                uintptr_t entry = reinterpret_cast<uintptr_t>(head);
                fromArena = (entry & 1u) != 0;
                void* ptr = reinterpret_cast<void*>(entry & ~static_cast<uintptr_t>(1));
                head = *reinterpret_cast<void**>(ptr);
                return ptr;
            }
            if (arenaBase && arenaUsed + classSize <= ARENA_BYTES) {
                void* ptr = arenaBase + arenaUsed;
                arenaUsed += classSize;
                fromArena = true;
                return ptr;
            }
            if (!arenaBase && !arenaUnavailable && poolMallocCount < 64) {
                ++poolMallocCount;
                fromArena = false;
                return std::malloc(classSize);
            }
            ensureArena();
            if (arenaBase && arenaUsed + classSize <= ARENA_BYTES) {
                void* ptr = arenaBase + arenaUsed;
                arenaUsed += classSize;
                fromArena = true;
                return ptr;
            }
            return std::malloc(classSize);
        }
        return rawAllocateLarge(totalSize);
    }

    [[gnu::noinline]] void* rawAllocateLarge(size_t totalSize) {
#if defined(__linux__)
        if (totalSize >= MMAP_THRESHOLD) {
            void* ptr = ::mmap(nullptr, totalSize, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            return ptr == MAP_FAILED ? nullptr : ptr;
        }
#endif
        return std::malloc(totalSize);
    }

    void rawFree(void* ptr, size_t totalSize) {
        if (!ptr) return;
        if (totalSize <= POOL_MAX_TOTAL) {
            size_t classSize = (totalSize + 15u) & ~static_cast<size_t>(15u);
            size_t index = (classSize / 16u) - 1u;
            *reinterpret_cast<void**>(ptr) = freeLists[index];
            freeLists[index] = ptr;
            return;
        }
#if defined(__linux__)
        if (totalSize >= MMAP_THRESHOLD) {
            ::munmap(ptr, totalSize);
            return;
        }
#endif
        std::free(ptr);
    }

    static void rawRelease(void* ptr, size_t totalSize) {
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
        uint64_t x = static_cast<uint64_t>(addr >> 4);
        return static_cast<size_t>(x * 0x9E3779B97F4A7C15ULL);
    }

    void rehashTable(size_t requestedSize = 0) {
        size_t newSize = requestedSize;
        if (newSize == 0) {
            newSize = 2048;
            while (newSize < liveObjects * 4) {
                newSize *= 2;
            }
        }
        if (newSize == tableSize) {
            if (bucketCount == 0) {
                std::fill(buckets.begin(), buckets.end(), EMPTY_BUCKET);
                tombstoneCount = 0;
                usedSlots = 0;
                tableLoadLimit = (tableSize * 7) / 10;
                return;
            }
            liveScratch.clear();
            for (uintptr_t val : buckets) {
                if (val != EMPTY_BUCKET && val != TOMBSTONE_BUCKET) {
                    liveScratch.push_back(val);
                }
            }
            std::fill(buckets.begin(), buckets.end(), EMPTY_BUCKET);
            size_t mask = tableSize - 1;
            size_t newCount = 0;
            for (uintptr_t val : liveScratch) {
                size_t idx = hashPtr(val) & mask;
                while (buckets[idx] != EMPTY_BUCKET) {
                    idx = (idx + 1) & mask;
                }
                buckets[idx] = val;
                newCount++;
            }
            bucketCount = newCount;
            tombstoneCount = 0;
            usedSlots = newCount;
            tableLoadLimit = (tableSize * 7) / 10;
            return;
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
        tableLoadLimit = (newSize * 7) / 10;
        bucketCount = newCount;
        usedSlots = newCount;
        tombstoneCount = 0;
    }

    static constexpr size_t ARENA_BYTES = 8 * 1024 * 1024;
    static constexpr size_t ARENA_BITMAP_BYTES = ARENA_BYTES / 16;

    bool isArenaBlock(const void* ptr) const {
        if (!arenaBase || !ptr) return false;
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        return p >= arenaBase && p < arenaBase + ARENA_BYTES;
    }

    void ensureArena() {
        if (arenaBase || arenaUnavailable) return;
#if defined(__linux__)
        void* base = ::mmap(nullptr, ARENA_BYTES, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (base == MAP_FAILED) {
            arenaUnavailable = true;
            return;
        }
        void* bits = ::mmap(nullptr, ARENA_BITMAP_BYTES, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (bits == MAP_FAILED) {
            ::munmap(base, ARENA_BYTES);
            arenaUnavailable = true;
            return;
        }
        arenaBase = static_cast<uint8_t*>(base);
        arenaBitmap = static_cast<uint8_t*>(bits);
#else
        arenaUnavailable = true;
#endif
    }

    void releaseArena() {
#if defined(__linux__)
        if (arenaBitmap) ::munmap(arenaBitmap, ARENA_BITMAP_BYTES);
        if (arenaBase) ::munmap(arenaBase, ARENA_BYTES);
#endif
        arenaBitmap = nullptr;
        arenaBase = nullptr;
        arenaUsed = 0;
    }

    [[gnu::always_inline]] void insertPayload(uintptr_t addr, bool fromArena) {
        if (fromArena) {
            const uintptr_t base = reinterpret_cast<uintptr_t>(arenaBase);
            arenaBitmap[(addr - base) >> 4] = 1;
            return;
        }
        insertPayloadHash(addr);
    }

    [[gnu::noinline]] void insertPayloadHash(uintptr_t addr) {
        if (tableSize == 0) {
            tableSize = 2048;
            tableLoadLimit = (tableSize * 7) / 10;
            buckets.assign(tableSize, EMPTY_BUCKET);
        } else if (usedSlots >= tableLoadLimit) {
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
        if (buckets[target] == TOMBSTONE_BUCKET) {
            if (tombstoneCount > 0) tombstoneCount--;
        } else {
            usedSlots++;
        }
        buckets[target] = addr;
        bucketCount++;
    }

    [[gnu::noinline]] void erasePayloadHash(uintptr_t addr) {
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

    [[gnu::always_inline]] bool containsPayload(uintptr_t addr) const {
        if (scopeActive) {
            if (scopeFastBase && addr >= reinterpret_cast<uintptr_t>(scopeFastBase)) {
                uintptr_t off = addr - reinterpret_cast<uintptr_t>(scopeFastBase);
                if (off < scopeFastUsed && (off & 15u) == 0) {
                    size_t slot = static_cast<size_t>(off >> 4);
                    if ((scopeFastTags[slot >> 3] & static_cast<uint8_t>(1u << (slot & 7u))) != 0) return true;
                }
            }
            if (scopeChunks.size() > 1) {
                for (size_t si = 1; si < scopeChunks.size(); ++si) {
                    const ScopeChunk& chunk = scopeChunks[si];
                    if (!chunk.data || addr < reinterpret_cast<uintptr_t>(chunk.data)) continue;
                    uintptr_t off = addr - reinterpret_cast<uintptr_t>(chunk.data);
                    if (off < chunk.used && (off & 15u) == 0 && chunk.tags) {
                        size_t slot = static_cast<size_t>(off >> 4);
                        if ((chunk.tags[slot >> 3] & static_cast<uint8_t>(1u << (slot & 7u))) != 0) return true;
                    }
                }
            }
        }
        if (arenaBase != nullptr) {
            const uintptr_t base = reinterpret_cast<uintptr_t>(arenaBase);
            if (addr >= base && addr < base + arenaUsed) {
                if ((addr & 15u) != 0) return false;
                return arenaBitmap[(addr - base) >> 4] != 0;
            }
        }
        if (usedSlots == 0) return false;
        return containsPayloadHash(addr);
    }

    [[gnu::noinline]] bool containsPayloadHash(uintptr_t addr) const {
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
    size_t allocLimit;
    size_t byteLimit;
    GCHeader* youngList = nullptr;
    GCHeader* oldList = nullptr;
    std::vector<GCHeader*> oldContainers;
    size_t youngObjects = 0;
    size_t youngBytes = 0;
    size_t minorsSinceFull = 0;
    bool markingYoungOnly = false;
    bool deferredGcRequested = false;
    bool forceFullGcAtSafepoint = false;
    static constexpr size_t MINOR_COLLECTIONS_PER_FULL = 8;
    std::vector<void**> roots;
    std::vector<GCHeader*> markWorklist;
    struct PreciseFrame {
        void* rbp;
        size_t bytes;
    };
    std::vector<PreciseFrame> preciseFrames;
    size_t gcInhibitCount;
    std::vector<uintptr_t> buckets;
    std::vector<uintptr_t> liveScratch;
    void* freeLists[POOL_CLASSES] = {};
    size_t bucketCount;
    size_t usedSlots;
    size_t tombstoneCount = 0;
    size_t tableSize;
    size_t tableLoadLimit;
    size_t byteBudget = 0;
    bool budgetInitialized = false;
    size_t budgetRefreshCountdown = 1024;
    uint8_t* arenaBase;
    uint8_t* arenaBitmap;
    size_t arenaUsed;
    size_t poolMallocCount = 0;
    bool arenaUnavailable;
    struct ScopeChunk {
        uint8_t* data = nullptr;
        uint8_t* tags = nullptr;
        size_t capacity = 0;
        size_t used = 0;
    };
    std::vector<ScopeChunk> scopeChunks;
    size_t scopeChunkCursor = 0;
    void* scopeOwner = nullptr;
    bool scopeActive = false;
    uint8_t* scopeFastBase = nullptr;
    uint8_t* scopeFastTags = nullptr;
    size_t scopeFastUsed = 0;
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

/**
 * Explicit single-value GC root handle. The handle is non-copyable and must be
 * constructed before the allocation that needs it to remain live.
 */
class RootHandle {
public:
    RootHandle(GarbageCollector& collector, void* value = nullptr)
        : gc(collector)
        , rootValue(value)
        , registered(nvaGcRuntimeGuardDepth == 0) {
        if (registered) gc.addRoot(&rootValue);
    }

    ~RootHandle() {
        if (registered) gc.removeRoot(&rootValue);
    }

    RootHandle(const RootHandle&) = delete;
    RootHandle& operator=(const RootHandle&) = delete;
    RootHandle(RootHandle&&) = delete;
    RootHandle& operator=(RootHandle&&) = delete;

    void set(void* value) { rootValue = value; }
    void* get() const { return rootValue; }
    bool empty() const { return rootValue == nullptr; }

private:
    GarbageCollector& gc;
    void* rootValue;
    bool registered;
};

/**
 * Dynamically sized set of explicit GC roots. Entries stay rooted until clear()
 * or destruction and are safe to update after an allocation/reallocation.
 */
class RootSet {
public:
    explicit RootSet(GarbageCollector& collector) : gc(collector) {}

    size_t add(void* value = nullptr) {
        handles.push_back(std::make_unique<RootHandle>(gc, value));
        return handles.size() - 1;
    }

    void set(size_t index, void* value) {
        if (index < handles.size()) handles[index]->set(value);
    }

    void* get(size_t index) const {
        return index < handles.size() ? handles[index]->get() : nullptr;
    }

    void clear() {
        handles.clear();
    }

    size_t size() const { return handles.size(); }

private:
    GarbageCollector& gc;
    std::vector<std::unique_ptr<RootHandle>> handles;
};

} // namespace nevaarize

#endif // NEVAARIZE_GC_HPP
