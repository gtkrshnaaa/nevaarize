#include "jit_internal.hpp"
#include "baremetal.hpp"

#include <cstring>

using nevaarize::stdlib::BaremetalRuntime;
using nevaarize::stdlib::RlimitInfo;

namespace {

std::string bmStringArg(const char* ptr) {
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(const_cast<void*>(static_cast<const void*>(ptr)), data, length);
    return std::string(data ? data : "", length);
}

void* bmIntArrayTry(const std::vector<int64_t>& values, bool& failed) {
    void* arr = jit_try_alloc_typed_array(static_cast<int64_t>(values.size()), 0);
    if (!arr) {
        failed = true;
        return nullptr;
    }
    for (size_t i = 0; i < values.size(); ++i) {
        arr = jit_array_set_typed(arr, static_cast<int64_t>(i), values[i], 0);
    }
    return arr;
}

std::vector<int64_t> bmArrayToInts(void* arrayPtr) {
    std::vector<int64_t> values;
    if (!arrayPtr) return values;
    JITArray* arr = jit_array_from_data(arrayPtr);
    if (!arr || arr->magic != JIT_ARRAY_MAGIC) return values;
    values.reserve(static_cast<size_t>(arr->size > 0 ? arr->size : 0));
    for (int64_t i = 0; i < arr->size; ++i) {
        if (jit_array_elem_type(arr, i) != 0) continue;
        values.push_back(jit_array_load_value(arr, i));
    }
    return values;
}

void bmMapSetIntTry(void*& map, const char* key, int64_t value, int64_t type, bool& failed) {
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!keyPtr) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr), value, 4, type);
}

} // namespace

// Phase 1: Virtual memory and typed raw regions
extern "C" int64_t jit_bm_mmap(int64_t size, int64_t protFlags) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().mmapRegion(size, protFlags);
}
extern "C" int64_t jit_bm_munmap(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().munmapRegion(handle);
}
extern "C" int64_t jit_bm_mprotect(int64_t handle, int64_t protFlags) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().mprotectRegion(handle, protFlags);
}
extern "C" int64_t jit_bm_mmap_exec(int64_t size) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().mmapExec(size);
}
extern "C" int64_t jit_bm_protect_rx(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().protectRx(handle);
}
extern "C" int64_t jit_bm_protect_rw(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().protectRw(handle);
}
extern "C" int64_t jit_bm_munmap_exec(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().munmapExec(handle);
}
extern "C" int64_t jit_bm_call_fn0(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().callFn0(handle);
}
extern "C" int64_t jit_bm_call_fn1(int64_t handle, int64_t a0) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().callFn1(handle, a0);
}
extern "C" int64_t jit_bm_call_fn2(int64_t handle, int64_t a0, int64_t a1) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().callFn2(handle, a0, a1);
}
extern "C" int64_t jit_bm_call_fn3(int64_t handle, int64_t a0, int64_t a1, int64_t a2) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().callFn3(handle, a0, a1, a2);
}
extern "C" int64_t jit_bm_call_fn4(int64_t handle, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().callFn4(handle, a0, a1, a2, a3);
}
extern "C" int64_t jit_bm_madvise(int64_t handle, int64_t advice) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().madviseRegion(handle, advice);
}
extern "C" int64_t jit_bm_memfd_create(const char* name) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().memfdCreate(bmStringArg(name));
}
extern "C" int64_t jit_bm_region_size(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().regionSize(handle);
}
extern "C" int64_t jit_bm_read_byte(int64_t handle, int64_t offset) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().readByte(handle, offset);
}
extern "C" int64_t jit_bm_write_byte(int64_t handle, int64_t offset, int64_t value) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().writeByte(handle, offset, value);
}
extern "C" int64_t jit_bm_read_i32(int64_t handle, int64_t offset) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().readI32(handle, offset);
}
extern "C" int64_t jit_bm_write_i32(int64_t handle, int64_t offset, int64_t value) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().writeI32(handle, offset, value);
}
extern "C" int64_t jit_bm_read_u32(int64_t handle, int64_t offset) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().readU32(handle, offset);
}
extern "C" int64_t jit_bm_write_u32(int64_t handle, int64_t offset, int64_t value) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().writeU32(handle, offset, value);
}
extern "C" int64_t jit_bm_read_u64(int64_t handle, int64_t offset) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().readU64(handle, offset);
}
extern "C" int64_t jit_bm_write_u64(int64_t handle, int64_t offset, int64_t value) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().writeU64(handle, offset, value);
}
extern "C" int64_t jit_bm_read_f32_bits(int64_t handle, int64_t offset) {
    JITExecutionGuard guard;
    double dv = BaremetalRuntime::instance().readF32(handle, offset);
    int64_t bits = 0;
    std::memcpy(&bits, &dv, sizeof(bits));
    return bits;
}
extern "C" int64_t jit_bm_write_f32_bits(int64_t handle, int64_t offset, int64_t bits) {
    JITExecutionGuard guard;
    double dv = 0.0;
    std::memcpy(&dv, &bits, sizeof(dv));
    return BaremetalRuntime::instance().writeF32(handle, offset, dv);
}

// Phase 2: CPU, scheduler, and kernel introspection
extern "C" int64_t jit_bm_page_size() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().pageSize();
}
extern "C" int64_t jit_bm_cpu_count() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().cpuCount();
}
extern "C" int64_t jit_bm_numa_nodes() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().numaNodes();
}
extern "C" void* jit_bm_get_affinity() {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<int64_t> cpus = BaremetalRuntime::instance().getAffinity();
        result = bmIntArrayTry(cpus, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating affinity array");
    return result;
}
extern "C" int64_t jit_bm_set_affinity(void* cpusPtr) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().setAffinity(bmArrayToInts(cpusPtr));
}
extern "C" int64_t jit_bm_monotonic_ns() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().monotonicNs();
}
extern "C" int64_t jit_bm_monotonic_raw_ns() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().monotonicRawNs();
}
extern "C" void* jit_bm_get_rlimit(int64_t resource) {
    JITExecutionGuard guard;
    void* map = nullptr;
    bool failed = false;
    {
        RlimitInfo info = BaremetalRuntime::instance().getRlimit(resource);
        map = jit_try_alloc_map(3);
        if (!map) {
            failed = true;
        } else {
            bmMapSetIntTry(map, "ok", info.ok ? 1 : 0, 2, failed);
            bmMapSetIntTry(map, "soft", info.soft, 0, failed);
            bmMapSetIntTry(map, "hard", info.hard, 0, failed);
        }
    }
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating rlimit map");
    return map;
}
extern "C" int64_t jit_bm_set_rlimit(int64_t resource, int64_t soft, int64_t hard) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().setRlimit(resource, soft, hard);
}

// Phase 3: Kernel events and zero-copy I/O
extern "C" int64_t jit_bm_eventfd(int64_t initial, int64_t flags) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().eventfdCreate(initial, flags);
}
extern "C" int64_t jit_bm_eventfd_write(int64_t handle, int64_t value) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().eventfdWrite(handle, value);
}
extern "C" int64_t jit_bm_eventfd_read(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().eventfdRead(handle);
}
extern "C" int64_t jit_bm_timerfd(int64_t intervalMs) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().timerfdCreate(intervalMs);
}
extern "C" int64_t jit_bm_timerfd_drain(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().timerfdDrain(handle);
}
extern "C" int64_t jit_bm_signalfd(int64_t sigNum) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().signalfdCreate(sigNum);
}
extern "C" int64_t jit_bm_epoll_create() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().epollCreate();
}
extern "C" int64_t jit_bm_epoll_ctl(int64_t epHandle, int64_t op, int64_t fdHandle, int64_t events) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().epollCtl(epHandle, op, fdHandle, events);
}
extern "C" void* jit_bm_epoll_wait(int64_t epHandle, int64_t timeoutMs) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<int64_t> ready = BaremetalRuntime::instance().epollWait(epHandle, timeoutMs);
        result = bmIntArrayTry(ready, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating epoll array");
    return result;
}
extern "C" void* jit_bm_pipe_pair() {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<int64_t> pair = BaremetalRuntime::instance().pipePair();
        result = bmIntArrayTry(pair, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating pipe array");
    return result;
}
extern "C" int64_t jit_bm_write_fd(int64_t handle, const char* data) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().writeFd(handle, bmStringArg(data));
}
extern "C" void* jit_bm_read_fd(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = BaremetalRuntime::instance().readFd(handle, maxBytes);
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}
extern "C" int64_t jit_bm_sendfile(int64_t outHandle, int64_t inHandle, int64_t count) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().sendfileZeroCopy(outHandle, inHandle, count);
}
extern "C" int64_t jit_bm_splice(int64_t inHandle, int64_t outHandle, int64_t count) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().spliceZeroCopy(inHandle, outHandle, count);
}
extern "C" int64_t jit_bm_close_fd(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().closeFd(handle);
}
extern "C" int64_t jit_bm_active_regions() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().activeRegionCount();
}
extern "C" int64_t jit_bm_active_fds() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().activeFdCount();
}
extern "C" int64_t jit_bm_read_i64(int64_t handle, int64_t offset) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().readI64(handle, offset);
}
extern "C" int64_t jit_bm_write_i64(int64_t handle, int64_t offset, int64_t value) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().writeI64(handle, offset, value);
}
extern "C" int64_t jit_bm_read_f64_bits(int64_t handle, int64_t offset) {
    JITExecutionGuard guard;
    double dv = BaremetalRuntime::instance().readF64(handle, offset);
    int64_t bits = 0;
    std::memcpy(&bits, &dv, sizeof(bits));
    return bits;
}
extern "C" int64_t jit_bm_write_f64_bits(int64_t handle, int64_t offset, int64_t bits) {
    JITExecutionGuard guard;
    double dv = 0.0;
    std::memcpy(&dv, &bits, sizeof(dv));
    return BaremetalRuntime::instance().writeF64(handle, offset, dv);
}
extern "C" int64_t jit_bm_zero_region(int64_t handle) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().zeroRegion(handle);
}
extern "C" int64_t jit_bm_fill_region(int64_t handle, int64_t offset, int64_t length, int64_t byteValue) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().fillRegion(handle, offset, length, byteValue);
}
extern "C" int64_t jit_bm_copy_region(int64_t dstHandle, int64_t dstOffset, int64_t srcHandle, int64_t srcOffset, int64_t length) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().copyRegion(dstHandle, dstOffset, srcHandle, srcOffset, length);
}
extern "C" int64_t jit_bm_write_bytes(int64_t handle, int64_t offset, const char* data) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().writeBytes(handle, offset, bmStringArg(data));
}
extern "C" void* jit_bm_read_bytes(int64_t handle, int64_t offset, int64_t length) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = BaremetalRuntime::instance().readBytes(handle, offset, length);
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}
extern "C" int64_t jit_bm_cpu_cache_line() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().cpuCacheLine();
}
extern "C" int64_t jit_bm_yield_cpu() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().yieldCpu();
}
extern "C" int64_t jit_bm_realtime_ns() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().realtimeNs();
}
extern "C" int64_t jit_bm_sleep_ns(int64_t durationNs) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().sleepNs(durationNs);
}
extern "C" int64_t jit_bm_last_errno() {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().lastErrno();
}
extern "C" void* jit_bm_errno_name(int64_t code) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = BaremetalRuntime::instance().errnoName(code);
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}
extern "C" int64_t jit_bm_ftruncate_fd(int64_t handle, int64_t length) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().ftruncateFd(handle, length);
}
extern "C" int64_t jit_bm_lseek_fd(int64_t handle, int64_t offset, int64_t whence) {
    JITExecutionGuard guard;
    return BaremetalRuntime::instance().lseekFd(handle, offset, whence);
}
