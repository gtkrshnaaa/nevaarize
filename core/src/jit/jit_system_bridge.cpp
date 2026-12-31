#include "jit_internal.hpp"
#include "system.hpp"
#include "net.hpp"
#include "sync.hpp"

#include <cstdlib>

using nevaarize::stdlib::NetPacket;
using nevaarize::stdlib::NetRuntime;
using nevaarize::stdlib::ParsedCliArgs;
using nevaarize::stdlib::ProcessResult;
using nevaarize::stdlib::SyncRuntime;
using nevaarize::stdlib::SystemRuntime;

namespace {

std::string bridgeStringArg(const char* ptr) {
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(const_cast<void*>(static_cast<const void*>(ptr)), data, length);
    return std::string(data ? data : "", length);
}

void* bridgeStringArrayTry(const std::vector<std::string>& values, bool& failed) {
    void* arr = jit_try_alloc_typed_array(static_cast<int64_t>(values.size()), 4);
    if (!arr) {
        failed = true;
        return nullptr;
    }
    for (size_t i = 0; i < values.size(); ++i) {
        void* element = jit_try_alloc_string_copy(values[i].data(), values[i].size());
        if (!element) {
            failed = true;
            return arr;
        }
        arr = jit_array_set_typed(arr, static_cast<int64_t>(i),
                                  reinterpret_cast<int64_t>(element), 4);
    }
    return arr;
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
        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(jit_array_load_value(arr, i))), data, length);
        values.emplace_back(data ? data : "", length);
    }
    return values;
}

void mapSetStringTry(void*& map, const char* key, const std::string& value, bool& failed) {
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    void* valuePtr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!keyPtr || !valuePtr) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr),
                            reinterpret_cast<int64_t>(valuePtr), 4, 4);
}

void mapSetIntTry(void*& map, const char* key, int64_t value, int64_t type, bool& failed) {
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!keyPtr) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr), value, 4, type);
}

} // namespace

extern "C" int64_t jit_sys_file_open(const char* path, int64_t mode) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().fileOpen(bridgeStringArg(path), mode);
}

extern "C" void* jit_sys_file_read(int64_t handle, int64_t count) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string text = SystemRuntime::instance().fileRead(handle, count);
        packed = jit_try_alloc_string_copy(text.data(), text.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_sys_file_write(int64_t handle, const char* data) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().fileWrite(handle, bridgeStringArg(data));
}

extern "C" int64_t jit_sys_file_seek(int64_t handle, int64_t offset, int64_t whence) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().fileSeek(handle, offset, whence);
}

extern "C" int64_t jit_sys_file_close(int64_t handle) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().fileClose(handle);
}

extern "C" int64_t jit_sys_file_flush(int64_t handle) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().fileFlush(handle);
}

extern "C" int64_t jit_sys_file_size(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().fileSize(bridgeStringArg(path));
}

extern "C" int64_t jit_sys_file_exists(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().fileExists(bridgeStringArg(path));
}

extern "C" int64_t jit_sys_is_dir(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().isDir(bridgeStringArg(path));
}

extern "C" int64_t jit_sys_is_file(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().isFile(bridgeStringArg(path));
}

extern "C" void* jit_sys_list_dir(const char* path) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<std::string> entries = SystemRuntime::instance().listDir(bridgeStringArg(path));
        result = bridgeStringArrayTry(entries, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating array");
    return result;
}

extern "C" int64_t jit_sys_mkdir(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().mkdir(bridgeStringArg(path));
}

extern "C" int64_t jit_sys_mkdir_all(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().mkdirAll(bridgeStringArg(path));
}

extern "C" int64_t jit_sys_remove(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().remove(bridgeStringArg(path));
}

extern "C" int64_t jit_sys_remove_all(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().removeAll(bridgeStringArg(path));
}

extern "C" int64_t jit_sys_rename(const char* oldPath, const char* newPath) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().rename(bridgeStringArg(oldPath), bridgeStringArg(newPath));
}

extern "C" void* jit_sys_cwd() {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string path = SystemRuntime::instance().cwd();
        packed = jit_try_alloc_string_copy(path.data(), path.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_sys_chdir(const char* path) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().chdir(bridgeStringArg(path));
}

extern "C" void* jit_sys_args() {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<std::string> args = SystemRuntime::instance().programArgs();
        result = bridgeStringArrayTry(args, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating array");
    return result;
}

extern "C" void* jit_sys_which(const char* program) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string value = SystemRuntime::instance().which(bridgeStringArg(program));
        packed = jit_try_alloc_string_copy(value.data(), value.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_env(const char* name) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string value = SystemRuntime::instance().envGet(bridgeStringArg(name));
        packed = jit_try_alloc_string_copy(value.data(), value.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_sys_set_env(const char* name, const char* value) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().envSet(bridgeStringArg(name), bridgeStringArg(value));
}

extern "C" int64_t jit_sys_pid() {
    JITExecutionGuard guard;
    return SystemRuntime::instance().processId();
}

extern "C" int64_t jit_sys_wait_signal(int64_t timeoutMs) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().waitSignal(timeoutMs);
}

extern "C" void jit_sys_exit(int64_t code) {
    std::exit(static_cast<int>(code & 0xFF));
}

extern "C" void* jit_sys_run_process(const char* program, void* argsPtr,
                                     const char* input, int64_t timeoutMs) {
    JITExecutionGuard guard;
    if (timeoutMs == 0) timeoutMs = 30000;
    void* map = nullptr;
    bool failed = false;
    {
        ProcessResult result = SystemRuntime::instance().runProcess(
            bridgeStringArg(program), bridgeArrayToStrings(argsPtr), bridgeStringArg(input), timeoutMs);
        map = jit_try_alloc_map(4);
        if (!map) {
            failed = true;
        } else {
            mapSetIntTry(map, "exitCode", result.exitCode, 0, failed);
            mapSetIntTry(map, "timedOut", result.timedOut ? 1 : 0, 2, failed);
            mapSetStringTry(map, "stdout", result.stdoutText, failed);
            mapSetStringTry(map, "stderr", result.stderrText, failed);
        }
    }
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating process result");
    return map;
}

extern "C" void* jit_sys_path_join(const char* base, const char* child) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().pathJoin(bridgeStringArg(base), bridgeStringArg(child));
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_path_dirname(const char* path) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().pathDirname(bridgeStringArg(path));
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_path_basename(const char* path) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().pathBasename(bridgeStringArg(path));
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_path_ext(const char* path) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().pathExt(bridgeStringArg(path));
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_path_normalize(const char* path) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().pathNormalize(bridgeStringArg(path));
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_path_abs(const char* path) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().pathAbs(bridgeStringArg(path));
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_sys_copy(const char* src, const char* dst) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().copyFile(bridgeStringArg(src), bridgeStringArg(dst));
}

extern "C" int64_t jit_sys_move(const char* src, const char* dst) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().moveFile(bridgeStringArg(src), bridgeStringArg(dst));
}

extern "C" void* jit_sys_temp_dir() {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().tempDir();
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_temp_file(const char* prefix) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string out = SystemRuntime::instance().tempFile(bridgeStringArg(prefix));
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_sys_read_lines(const char* path) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<std::string> lines = SystemRuntime::instance().readLines(bridgeStringArg(path));
        result = bridgeStringArrayTry(lines, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating array");
    return result;
}

extern "C" int64_t jit_sys_write_atomic(const char* path, const char* content) {
    JITExecutionGuard guard;
    return SystemRuntime::instance().writeAtomic(bridgeStringArg(path), bridgeStringArg(content));
}

extern "C" void* jit_sys_walk(const char* root) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<std::string> entries = SystemRuntime::instance().walkDir(bridgeStringArg(root));
        result = bridgeStringArrayTry(entries, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating array");
    return result;
}

extern "C" void* jit_sys_glob(const char* pattern) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::vector<std::string> entries = SystemRuntime::instance().globPaths(bridgeStringArg(pattern));
        result = bridgeStringArrayTry(entries, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating array");
    return result;
}

extern "C" void* jit_sys_parse_args(void* argsPtr) {
    JITExecutionGuard guard;
    void* map = nullptr;
    bool failed = false;
    {
        ParsedCliArgs parsed = nevaarize::stdlib::parseCliArgs(bridgeArrayToStrings(argsPtr));
        void* posArr = bridgeStringArrayTry(parsed.positionals, failed);
        void* flagsMap = jit_try_alloc_map(static_cast<int64_t>(parsed.values.size() + parsed.booleans.size() + 1));
        if (!posArr || !flagsMap) {
            failed = true;
        } else {
            for (const auto& [k, v] : parsed.booleans) {
                void* kp = jit_try_alloc_string_copy(k.data(), k.size());
                if (!kp) { failed = true; break; }
                flagsMap = jit_map_set_typed(flagsMap, reinterpret_cast<int64_t>(kp), v ? 1 : 0, 4, 2);
            }
            for (const auto& [k, v] : parsed.values) {
                if (failed) break;
                void* kp = jit_try_alloc_string_copy(k.data(), k.size());
                void* vp = jit_try_alloc_string_copy(v.data(), v.size());
                if (!kp || !vp) { failed = true; break; }
                flagsMap = jit_map_set_typed(flagsMap, reinterpret_cast<int64_t>(kp), reinterpret_cast<int64_t>(vp), 4, 4);
            }
            map = jit_try_alloc_map(4);
            if (!map || failed) {
                failed = true;
            } else {
                mapSetIntTry(map, "positionals", reinterpret_cast<int64_t>(posArr), 5, failed);
                mapSetIntTry(map, "flags", reinterpret_cast<int64_t>(flagsMap), 6, failed);
                mapSetIntTry(map, "help", parsed.help ? 1 : 0, 2, failed);
                mapSetStringTry(map, "error", parsed.error, failed);
            }
        }
    }
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating parsed args");
    return map;
}

static std::unordered_map<std::string, std::string> bridgeMapToStringSpecs(void* specsPtr) {
    std::unordered_map<std::string, std::string> specs;
    if (!specsPtr) return specs;
    JITMap* m = jit_map_from_entries_checked(specsPtr);
    if (!m || m->magic != JIT_MAP_MAGIC || m->capacity <= 0) return specs;
    for (int64_t i = 0; i < m->capacity; ++i) {
        const JITMapEntry& e = m->entries[i];
        if (e.state != 1 || e.keyType != 4) continue;
        const char* kd = nullptr;
        size_t kl = 0;
        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(e.key)), kd, kl);
        if (!kd || kl == 0) continue;
        std::string val;
        if (e.valType == 4 && e.value != 0) {
            const char* vd = nullptr;
            size_t vl = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(e.value)), vd, vl);
            if (vd) val.assign(vd, vl);
        }
        specs.emplace(std::string(kd, kl), std::move(val));
    }
    return specs;
}

extern "C" void* jit_sys_parse_command(void* argsPtr, void* specsPtr) {
    JITExecutionGuard guard;
    void* map = nullptr;
    bool failed = false;
    {
        std::vector<std::string> raw = bridgeArrayToStrings(argsPtr);
        std::unordered_map<std::string, std::string> specs = bridgeMapToStringSpecs(specsPtr);
        nevaarize::stdlib::ParsedCliCommand parsed = nevaarize::stdlib::parseCliCommand(raw, specs);
        void* posArr = bridgeStringArrayTry(parsed.args, failed);
        void* flagsMap = jit_try_alloc_map(static_cast<int64_t>(parsed.values.size() + parsed.booleans.size() + 1));
        if (!posArr || !flagsMap) {
            failed = true;
        } else {
            for (const auto& [k, v] : parsed.booleans) {
                void* kp = jit_try_alloc_string_copy(k.data(), k.size());
                if (!kp) { failed = true; break; }
                flagsMap = jit_map_set_typed(flagsMap, reinterpret_cast<int64_t>(kp), v ? 1 : 0, 4, 2);
            }
            for (const auto& [k, v] : parsed.values) {
                if (failed) break;
                void* kp = jit_try_alloc_string_copy(k.data(), k.size());
                void* vp = jit_try_alloc_string_copy(v.data(), v.size());
                if (!kp || !vp) { failed = true; break; }
                flagsMap = jit_map_set_typed(flagsMap, reinterpret_cast<int64_t>(kp), reinterpret_cast<int64_t>(vp), 4, 4);
            }
            map = jit_try_alloc_map(6);
            if (!map || failed) {
                failed = true;
            } else {
                mapSetStringTry(map, "command", parsed.command, failed);
                mapSetIntTry(map, "args", reinterpret_cast<int64_t>(posArr), 5, failed);
                mapSetIntTry(map, "flags", reinterpret_cast<int64_t>(flagsMap), 6, failed);
                mapSetIntTry(map, "help", parsed.help ? 1 : 0, 2, failed);
                mapSetIntTry(map, "known", parsed.known ? 1 : 0, 2, failed);
                mapSetStringTry(map, "error", parsed.error, failed);
            }
        }
    }
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating parsed command");
    return map;
}

extern "C" void* jit_sys_format_help(const char* appName, const char* description, void* specsPtr) {
    JITExecutionGuard guard;
    std::string out = nevaarize::stdlib::formatCliHelp(
        bridgeStringArg(appName), bridgeStringArg(description), bridgeMapToStringSpecs(specsPtr));
    void* str = jit_try_alloc_string_copy(out.data(), out.size());
    if (!str) jit_raise_runtime_error("Out of memory while formatting help text");
    return str;
}

extern "C" void* jit_sys_capture(const char* program, void* argsPtr, int64_t timeoutMs) {
    return jit_sys_run_process(program, argsPtr, nullptr, timeoutMs);
}

extern "C" int64_t jit_net_tcp_listen(const char* host, int64_t port) {
    JITExecutionGuard guard;
    return NetRuntime::instance().tcpListen(bridgeStringArg(host), port);
}

extern "C" int64_t jit_net_tcp_connect(const char* host, int64_t port) {
    JITExecutionGuard guard;
    return NetRuntime::instance().tcpConnect(bridgeStringArg(host), port);
}

extern "C" int64_t jit_net_tcp_accept(int64_t listenerHandle) {
    JITExecutionGuard guard;
    return NetRuntime::instance().tcpAccept(listenerHandle);
}

extern "C" int64_t jit_net_unix_listen(const char* path) {
    JITExecutionGuard guard;
    return NetRuntime::instance().unixListen(bridgeStringArg(path));
}

extern "C" int64_t jit_net_unix_connect(const char* path) {
    JITExecutionGuard guard;
    return NetRuntime::instance().unixConnect(bridgeStringArg(path));
}

extern "C" int64_t jit_net_unix_accept(int64_t listenerHandle) {
    JITExecutionGuard guard;
    return NetRuntime::instance().unixAccept(listenerHandle);
}

extern "C" int64_t jit_net_send(int64_t handle, const char* data) {
    JITExecutionGuard guard;
    return NetRuntime::instance().sendData(handle, bridgeStringArg(data));
}

extern "C" void* jit_net_recv(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string data = NetRuntime::instance().recvData(handle, maxBytes);
        packed = jit_try_alloc_string_copy(data.data(), data.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_net_close(int64_t handle) {
    JITExecutionGuard guard;
    return NetRuntime::instance().closeSocket(handle);
}

extern "C" int64_t jit_net_local_port(int64_t handle) {
    JITExecutionGuard guard;
    return NetRuntime::instance().localPort(handle);
}

extern "C" int64_t jit_net_set_timeout(int64_t handle, int64_t timeoutMs) {
    JITExecutionGuard guard;
    return NetRuntime::instance().setTimeout(handle, timeoutMs);
}

extern "C" int64_t jit_net_udp_bind(const char* host, int64_t port) {
    JITExecutionGuard guard;
    return NetRuntime::instance().udpBind(bridgeStringArg(host), port);
}

extern "C" int64_t jit_net_udp_send_to(int64_t handle, const char* host, int64_t port, const char* data) {
    JITExecutionGuard guard;
    return NetRuntime::instance().udpSendTo(handle, bridgeStringArg(host), port, bridgeStringArg(data));
}

extern "C" void* jit_net_udp_recv_from(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    void* map = nullptr;
    bool failed = false;
    {
        NetPacket packet = NetRuntime::instance().udpRecvFrom(handle, maxBytes);
        map = jit_try_alloc_map(3);
        if (!map) {
            failed = true;
        } else {
            mapSetStringTry(map, "data", packet.data, failed);
            mapSetStringTry(map, "host", packet.host, failed);
            mapSetIntTry(map, "port", packet.port, 0, failed);
        }
    }
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating UDP packet");
    return map;
}

extern "C" int64_t jit_sync_mutex_create() {
    JITExecutionGuard guard;
    return SyncRuntime::instance().mutexCreate();
}

extern "C" int64_t jit_sync_mutex_lock(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().mutexLock(handle);
}

extern "C" int64_t jit_sync_mutex_unlock(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().mutexUnlock(handle);
}

extern "C" int64_t jit_sync_mutex_free(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().mutexFree(handle);
}

extern "C" int64_t jit_sync_mutex_is_locked(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().mutexIsLocked(handle);
}

extern "C" int64_t jit_sync_sem_create(int64_t initial) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().semCreate(initial);
}

extern "C" int64_t jit_sync_sem_wait(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().semWait(handle);
}

extern "C" int64_t jit_sync_sem_post(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().semPost(handle);
}

extern "C" int64_t jit_sync_sem_free(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().semFree(handle);
}

extern "C" int64_t jit_sync_channel_create(int64_t capacity) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().channelCreate(capacity);
}

extern "C" int64_t jit_sync_channel_send(int64_t handle, int64_t value) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().channelSend(handle, value);
}

extern "C" int64_t jit_sync_channel_recv(int64_t handle) {
    JITExecutionGuard guard;
    auto result = SyncRuntime::instance().channelRecv(handle, true);
    return result.first ? result.second : 0;
}

extern "C" int64_t jit_sync_channel_try_recv(int64_t handle) {
    JITExecutionGuard guard;
    auto result = SyncRuntime::instance().channelRecv(handle, false);
    return result.first ? result.second : -1;
}

extern "C" int64_t jit_sync_channel_close(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().channelClose(handle);
}

extern "C" int64_t jit_sync_channel_free(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().channelFree(handle);
}

extern "C" int64_t jit_sync_channel_size(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().channelSize(handle);
}

extern "C" int64_t jit_sync_cancel_create() {
    JITExecutionGuard guard;
    return SyncRuntime::instance().cancelCreate();
}

extern "C" int64_t jit_sync_cancel_set(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().cancelSet(handle);
}

extern "C" int64_t jit_sync_cancel_is_set(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().cancelIsSet(handle);
}

extern "C" int64_t jit_sync_cancel_free(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().cancelFree(handle);
}

extern "C" int64_t jit_sync_atomic_create(int64_t initial) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().atomicCreate(initial);
}

extern "C" int64_t jit_sync_atomic_add(int64_t handle, int64_t delta) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().atomicAdd(handle, delta);
}

extern "C" int64_t jit_sync_atomic_get(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().atomicGet(handle);
}

extern "C" int64_t jit_sync_atomic_set(int64_t handle, int64_t value) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().atomicSet(handle, value);
}

extern "C" int64_t jit_sync_atomic_cas(int64_t handle, int64_t expected, int64_t desired) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().atomicCompareSwap(handle, expected, desired);
}

extern "C" int64_t jit_sync_rwlock_create() {
    JITExecutionGuard guard;
    return SyncRuntime::instance().rwlockCreate();
}

extern "C" int64_t jit_sync_rwlock_lock_read(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().rwlockLockRead(handle);
}

extern "C" int64_t jit_sync_rwlock_lock_write(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().rwlockLockWrite(handle);
}

extern "C" int64_t jit_sync_rwlock_unlock_read(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().rwlockUnlockRead(handle);
}

extern "C" int64_t jit_sync_rwlock_unlock_write(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().rwlockUnlockWrite(handle);
}

extern "C" int64_t jit_sync_rwlock_free(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().rwlockFree(handle);
}

extern "C" int64_t jit_sync_rwlock_is_locked(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().rwlockIsLocked(handle);
}

extern "C" int64_t jit_sync_waitgroup_create() {
    JITExecutionGuard guard;
    return SyncRuntime::instance().waitGroupCreate();
}

extern "C" int64_t jit_sync_waitgroup_add(int64_t handle, int64_t delta) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().waitGroupAdd(handle, delta);
}

extern "C" int64_t jit_sync_waitgroup_done(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().waitGroupDone(handle);
}

extern "C" int64_t jit_sync_waitgroup_wait(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().waitGroupWait(handle);
}

extern "C" int64_t jit_sync_waitgroup_count(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().waitGroupCount(handle);
}

extern "C" int64_t jit_sync_waitgroup_free(int64_t handle) {
    JITExecutionGuard guard;
    return SyncRuntime::instance().waitGroupFree(handle);
}
