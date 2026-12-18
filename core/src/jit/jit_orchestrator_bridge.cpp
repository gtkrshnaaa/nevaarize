#include "jit_internal.hpp"
#include "orchestrator.hpp"

#include <string>
#include <vector>

using nevaarize::stdlib::OrchestratorHealth;
using nevaarize::stdlib::OrchestratorRuntime;
using nevaarize::stdlib::OrchestratorStatus;

namespace {

void* bridgeString(const std::string& value) {
    return jit_alloc_string_n(value.data(), static_cast<int64_t>(value.size()));
}

std::string bridgeStringArg(const char* ptr) {
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(const_cast<void*>(static_cast<const void*>(ptr)), data, length);
    return std::string(data ? data : "", length);
}

std::vector<std::string> bridgeArrayToStrings(void* arrayPtr) {
    std::vector<std::string> values;
    if (!arrayPtr) return values;
    JITArray* arr = jit_array_from_data(arrayPtr);
    if (!arr || arr->magic != JIT_ARRAY_MAGIC) return values;
    values.reserve(static_cast<size_t>(arr->size > 0 ? arr->size : 0));
    for (int64_t i = 0; i < arr->size; ++i) {
        if (jit_array_elem_type(arr, i) != 4) continue;
        const char* data = nullptr;
        size_t length = 0;
        jit_extract_string_view(
            reinterpret_cast<void*>(static_cast<intptr_t>(jit_array_load_value(arr, i))),
            data, length);
        values.emplace_back(data ? data : "", length);
    }
    return values;
}

void mapSetString(void*& map, const char* key, const std::string& value) {
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(bridgeString(key)),
                            reinterpret_cast<int64_t>(bridgeString(value)), 4, 4);
}

void mapSetInt(void*& map, const char* key, int64_t value) {
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(bridgeString(key)), value, 4, 0);
}

void mapSetBool(void*& map, const char* key, bool value) {
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(bridgeString(key)),
                            value ? 1 : 0, 4, 2);
}

void* statusMap(const OrchestratorStatus& status) {
    void* map = jit_alloc_map(17);
    mapSetInt(map, "handle", status.handle);
    mapSetString(map, "state", status.state);
    mapSetBool(map, "finished", status.finished);
    mapSetBool(map, "running", status.running);
    mapSetInt(map, "pid", status.pid);
    mapSetInt(map, "exitCode", status.exitCode);
    mapSetInt(map, "signal", status.signal);
    mapSetBool(map, "timedOut", status.timedOut);
    mapSetBool(map, "cancelled", status.cancelled);
    mapSetBool(map, "outputTruncated", status.outputTruncated);
    mapSetInt(map, "outputDroppedBytes", status.outputDroppedBytes);
    mapSetInt(map, "stdoutBytes", status.stdoutBytes);
    mapSetInt(map, "stderrBytes", status.stderrBytes);
    mapSetInt(map, "stdoutBuffered", status.stdoutBuffered);
    mapSetInt(map, "stderrBuffered", status.stderrBuffered);
    mapSetInt(map, "elapsedMs", status.elapsedMs);
    mapSetString(map, "error", status.error);
    return map;
}

void* healthMap(const OrchestratorHealth& health) {
    void* map = jit_alloc_map(13);
    mapSetBool(map, "healthy", health.healthy);
    mapSetInt(map, "activeJobs", health.activeJobs);
    mapSetInt(map, "runningJobs", health.runningJobs);
    mapSetInt(map, "openJobs", health.openJobs);
    mapSetInt(map, "maxJobs", health.maxJobs);
    mapSetInt(map, "maxOutputBytes", health.maxOutputBytes);
    mapSetInt(map, "defaultTimeoutMs", health.defaultTimeoutMs);
    mapSetInt(map, "shutdownGraceMs", health.shutdownGraceMs);
    mapSetInt(map, "totalStarted", health.totalStarted);
    mapSetInt(map, "totalFinished", health.totalFinished);
    mapSetInt(map, "totalTimedOut", health.totalTimedOut);
    mapSetInt(map, "totalCancelled", health.totalCancelled);
    mapSetInt(map, "droppedOutputBytes", health.droppedOutputBytes);
    return map;
}

} // namespace

extern "C" int64_t jit_orch_create(const char* program, void* argsPtr) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().create(
        bridgeStringArg(program), bridgeArrayToStrings(argsPtr));
}

extern "C" int64_t jit_orch_set_cwd(int64_t handle, const char* path) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().setCwd(handle, bridgeStringArg(path));
}

extern "C" int64_t jit_orch_set_env(int64_t handle, const char* name, const char* value) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().setEnv(
        handle, bridgeStringArg(name), bridgeStringArg(value));
}

extern "C" int64_t jit_orch_set_capabilities(int64_t handle, int64_t mask) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().setCapabilities(handle, mask);
}

extern "C" int64_t jit_orch_set_timeout(int64_t handle, int64_t timeoutMs) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().setTimeout(handle, timeoutMs);
}

extern "C" int64_t jit_orch_set_max_output(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().setMaxOutputBytes(handle, maxBytes);
}

extern "C" int64_t jit_orch_set_cancel_token(int64_t handle, int64_t tokenHandle) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().setCancelToken(handle, tokenHandle);
}

extern "C" int64_t jit_orch_start(int64_t handle) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().start(handle);
}

extern "C" void* jit_orch_status(int64_t handle) {
    JITExecutionGuard guard;
    return statusMap(OrchestratorRuntime::instance().status(handle));
}

extern "C" void* jit_orch_wait(int64_t handle, int64_t timeoutMs) {
    JITExecutionGuard guard;
    return statusMap(OrchestratorRuntime::instance().wait(handle, timeoutMs));
}

extern "C" void* jit_orch_read_stdout(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    return bridgeString(OrchestratorRuntime::instance().readStdout(handle, maxBytes));
}

extern "C" void* jit_orch_read_stderr(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    return bridgeString(OrchestratorRuntime::instance().readStderr(handle, maxBytes));
}

extern "C" int64_t jit_orch_signal(int64_t handle, int64_t signalNumber) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().signal(handle, signalNumber);
}

extern "C" void* jit_orch_cancel(int64_t handle, int64_t graceMs) {
    JITExecutionGuard guard;
    return statusMap(OrchestratorRuntime::instance().cancel(handle, graceMs));
}

extern "C" int64_t jit_orch_close(int64_t handle) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().close(handle);
}

extern "C" int64_t jit_orch_active_count() {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().activeCount();
}

extern "C" void* jit_orch_health() {
    JITExecutionGuard guard;
    return healthMap(OrchestratorRuntime::instance().health());
}
