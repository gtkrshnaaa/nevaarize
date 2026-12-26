#include "jit_internal.hpp"
#include "wal_store.hpp"
#include "harness.hpp"

#include <string>

namespace {

std::string storeArg(void* ptr) {
    if (!ptr) return "";
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(ptr, data, length);
    return std::string(data ? data : "", length);
}

void requireStoreCapabilities() {
    auto& harness = nevaarize::stdlib::HarnessRuntime::instance();
    if (!harness.hasCapability(1) || !harness.hasCapability(2)) {
        jit_raise_runtime_error("Filesystem capability denied");
    }
}

void* storeString(const std::string& value) {
    void* out = jit_try_alloc_string_copy(value.data(), value.size());
    if (!out) jit_raise_runtime_error("Out of memory while allocating store result");
    return out;
}

} // namespace

extern "C" int64_t jit_harness_store_open(void* pathPtr) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().open(storeArg(pathPtr));
}

extern "C" int64_t jit_harness_store_close(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::WalStoreRuntime::instance().close(handle);
}

extern "C" int64_t jit_harness_store_sync(int64_t handle) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().sync(handle);
}

extern "C" int64_t jit_harness_store_compact(int64_t handle) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().compact(handle);
}

extern "C" void* jit_harness_store_stats(int64_t handle) {
    JITExecutionGuard guard;
    return storeString(nevaarize::stdlib::WalStoreRuntime::instance().stats(handle));
}

extern "C" void* jit_harness_store_last_error() {
    JITExecutionGuard guard;
    return storeString(nevaarize::stdlib::WalStoreRuntime::instance().lastError());
}

extern "C" int64_t jit_harness_cache_set(int64_t handle, void* keyPtr, void* valuePtr, int64_t ttlMs) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().cacheSet(
        handle, storeArg(keyPtr), storeArg(valuePtr), ttlMs);
}

extern "C" void* jit_harness_cache_get(int64_t handle, void* keyPtr) {
    JITExecutionGuard guard;
    return storeString(nevaarize::stdlib::WalStoreRuntime::instance().cacheGet(handle, storeArg(keyPtr)));
}

extern "C" int64_t jit_harness_cache_delete(int64_t handle, void* keyPtr) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().cacheDelete(handle, storeArg(keyPtr));
}

extern "C" int64_t jit_harness_session_set(int64_t handle, void* keyPtr, void* valuePtr) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().sessionSet(
        handle, storeArg(keyPtr), storeArg(valuePtr));
}

extern "C" void* jit_harness_session_get(int64_t handle, void* keyPtr) {
    JITExecutionGuard guard;
    return storeString(nevaarize::stdlib::WalStoreRuntime::instance().sessionGet(handle, storeArg(keyPtr)));
}

extern "C" int64_t jit_harness_session_delete(int64_t handle, void* keyPtr) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().sessionDelete(handle, storeArg(keyPtr));
}

extern "C" int64_t jit_harness_queue_push(int64_t handle, void* queuePtr, void* payloadPtr) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().queuePush(
        handle, storeArg(queuePtr), storeArg(payloadPtr));
}

extern "C" void* jit_harness_queue_claim(int64_t handle, void* queuePtr, int64_t visibilityMs) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return storeString(nevaarize::stdlib::WalStoreRuntime::instance().queueClaim(
        handle, storeArg(queuePtr), visibilityMs));
}

extern "C" int64_t jit_harness_queue_last_claim_id(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::WalStoreRuntime::instance().queueLastClaimId(handle);
}

extern "C" int64_t jit_harness_queue_ack(int64_t handle, int64_t id) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().queueAck(handle, id);
}

extern "C" int64_t jit_harness_queue_nack(int64_t handle, int64_t id) {
    JITExecutionGuard guard;
    requireStoreCapabilities();
    return nevaarize::stdlib::WalStoreRuntime::instance().queueNack(handle, id);
}
