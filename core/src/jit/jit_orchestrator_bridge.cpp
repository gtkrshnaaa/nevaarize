#include "jit_internal.hpp"
#include "orchestrator.hpp"

#include <string>
#include <vector>

using nevaarize::stdlib::OrchestratorHealth;
using nevaarize::stdlib::OrchestratorRuntime;
using nevaarize::stdlib::OrchestratorStatus;

namespace {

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

void mapSetStringTry(void*& map, const char* key, const std::string& value, bool& failed) {
    if (failed) return;
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    void* valuePtr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!keyPtr || !valuePtr) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr),
                            reinterpret_cast<int64_t>(valuePtr), 4, 4);
}

void mapSetIntTry(void*& map, const char* key, int64_t value, bool& failed) {
    if (failed) return;
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!keyPtr) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr), value, 4, 0);
}

void mapSetBoolTry(void*& map, const char* key, bool value, bool& failed) {
    if (failed) return;
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!keyPtr) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr), value ? 1 : 0, 4, 2);
}

void* statusMapTry(const OrchestratorStatus& status, bool& failed) {
    void* map = jit_try_alloc_map(17);
    if (!map) {
        failed = true;
        return nullptr;
    }
    mapSetIntTry(map, "handle", status.handle, failed);
    mapSetStringTry(map, "state", status.state, failed);
    mapSetBoolTry(map, "finished", status.finished, failed);
    mapSetBoolTry(map, "running", status.running, failed);
    mapSetIntTry(map, "pid", status.pid, failed);
    mapSetIntTry(map, "exitCode", status.exitCode, failed);
    mapSetIntTry(map, "signal", status.signal, failed);
    mapSetBoolTry(map, "timedOut", status.timedOut, failed);
    mapSetBoolTry(map, "cancelled", status.cancelled, failed);
    mapSetBoolTry(map, "outputTruncated", status.outputTruncated, failed);
    mapSetIntTry(map, "outputDroppedBytes", status.outputDroppedBytes, failed);
    mapSetIntTry(map, "stdoutBytes", status.stdoutBytes, failed);
    mapSetIntTry(map, "stderrBytes", status.stderrBytes, failed);
    mapSetIntTry(map, "stdoutBuffered", status.stdoutBuffered, failed);
    mapSetIntTry(map, "stderrBuffered", status.stderrBuffered, failed);
    mapSetIntTry(map, "elapsedMs", status.elapsedMs, failed);
    mapSetStringTry(map, "error", status.error, failed);
    return map;
}

void* healthMapTry(const OrchestratorHealth& health, bool& failed) {
    void* map = jit_try_alloc_map(13);
    if (!map) {
        failed = true;
        return nullptr;
    }
    mapSetBoolTry(map, "healthy", health.healthy, failed);
    mapSetIntTry(map, "activeJobs", health.activeJobs, failed);
    mapSetIntTry(map, "runningJobs", health.runningJobs, failed);
    mapSetIntTry(map, "openJobs", health.openJobs, failed);
    mapSetIntTry(map, "maxJobs", health.maxJobs, failed);
    mapSetIntTry(map, "maxOutputBytes", health.maxOutputBytes, failed);
    mapSetIntTry(map, "defaultTimeoutMs", health.defaultTimeoutMs, failed);
    mapSetIntTry(map, "shutdownGraceMs", health.shutdownGraceMs, failed);
    mapSetIntTry(map, "totalStarted", health.totalStarted, failed);
    mapSetIntTry(map, "totalFinished", health.totalFinished, failed);
    mapSetIntTry(map, "totalTimedOut", health.totalTimedOut, failed);
    mapSetIntTry(map, "totalCancelled", health.totalCancelled, failed);
    mapSetIntTry(map, "droppedOutputBytes", health.droppedOutputBytes, failed);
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
    void* result = nullptr;
    bool failed = false;
    {
        OrchestratorStatus status = OrchestratorRuntime::instance().status(handle);
        result = statusMapTry(status, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating orchestrator status");
    return result;
}

extern "C" void* jit_orch_wait(int64_t handle, int64_t timeoutMs) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        OrchestratorStatus status = OrchestratorRuntime::instance().wait(handle, timeoutMs);
        result = statusMapTry(status, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating orchestrator status");
    return result;
}

extern "C" void* jit_orch_read_stdout(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string text = OrchestratorRuntime::instance().readStdout(handle, maxBytes);
        packed = jit_try_alloc_string_copy(text.data(), text.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_orch_read_stderr(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string text = OrchestratorRuntime::instance().readStderr(handle, maxBytes);
        packed = jit_try_alloc_string_copy(text.data(), text.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_orch_write_stdin(int64_t handle, const char* data) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().writeStdin(handle, bridgeStringArg(data));
}

extern "C" int64_t jit_orch_close_stdin(int64_t handle) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().closeStdin(handle);
}

extern "C" int64_t jit_orch_signal(int64_t handle, int64_t signalNumber) {
    JITExecutionGuard guard;
    return OrchestratorRuntime::instance().signal(handle, signalNumber);
}

extern "C" void* jit_orch_cancel(int64_t handle, int64_t graceMs) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        OrchestratorStatus status = OrchestratorRuntime::instance().cancel(handle, graceMs);
        result = statusMapTry(status, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating orchestrator status");
    return result;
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
    void* result = nullptr;
    bool failed = false;
    {
        OrchestratorHealth health = OrchestratorRuntime::instance().health();
        result = healthMapTry(health, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating orchestrator health");
    return result;
}
