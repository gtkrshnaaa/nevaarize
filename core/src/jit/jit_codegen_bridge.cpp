/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * jit_codegen_bridge.cpp - JIT runtime bridge for stdlib codegen.
 */

#include "jit_internal.hpp"
#include "codegen.hpp"

#include <cstring>
#include <string>
#include <vector>

using nevaarize::stdlib::CodegenInjectResult;
using nevaarize::stdlib::CodegenLifecycleResult;
using nevaarize::stdlib::CodegenPlanResult;
using nevaarize::stdlib::CodegenTreeResult;
using nevaarize::stdlib::CodegenValKind;
using nevaarize::stdlib::CodegenValue;

namespace {

constexpr int kMaxBridgeDepth = 64;

std::string cgStringArg(const char* ptr) {
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(const_cast<void*>(static_cast<const void*>(ptr)), data, length);
    return std::string(data ? data : "", length);
}

void* cgAllocString(const std::string& value) {
    void* ptr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!ptr) jit_raise_runtime_error("Out of memory while allocating codegen string");
    return ptr;
}

void cgMapSetStr(void*& map, const char* key, const std::string& value, bool& failed) {
    if (failed) return;
    void* k = jit_try_alloc_string_copy(key, std::strlen(key));
    void* v = jit_try_alloc_string_copy(value.data(), value.size());
    if (!k || !v) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(k), reinterpret_cast<int64_t>(v), 4, 4);
}

void cgMapSetBool(void*& map, const char* key, bool value, bool& failed) {
    if (failed) return;
    void* k = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!k) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(k), value ? 1 : 0, 4, 2);
}

void cgMapSetInt(void*& map, const char* key, int64_t value, bool& failed) {
    if (failed) return;
    void* k = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!k) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(k), value, 4, 0);
}

void* cgStringVecToArray(const std::vector<std::string>& items) {
    void* arr = jit_try_alloc_typed_array(static_cast<int64_t>(items.size()), 4);
    if (!arr) jit_raise_runtime_error("Out of memory while allocating codegen string array");
    for (size_t i = 0; i < items.size(); ++i) {
        void* s = cgAllocString(items[i]);
        arr = jit_array_set_typed(arr, static_cast<int64_t>(i), reinterpret_cast<int64_t>(s), 4);
    }
    return arr;
}

void cgMapSetPtr(void*& map, const char* key, void* valPtr, int64_t valType, bool& failed) {
    if (failed) return;
    void* k = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!k) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(k), reinterpret_cast<int64_t>(valPtr), 4, valType);
}

CodegenValue jitSlotToCodegen(int64_t raw, int64_t type, int depth);

CodegenValue jitArrayToCodegen(void* arrayPtr, int depth) {
    if (!arrayPtr || depth > kMaxBridgeDepth) return CodegenValue::makeArr({});
    uintptr_t raw = reinterpret_cast<uintptr_t>(arrayPtr);
    if (raw < 0x400000 || (raw & 0x7) != 0 || raw > 0x7fffffffffff) return CodegenValue::makeArr({});
    JITArray* arr = jit_array_from_data(arrayPtr);
    if (!arr || !jit_is_tracked_header(reinterpret_cast<uintptr_t>(arr)) || arr->magic != JIT_ARRAY_MAGIC) {
        return CodegenValue::makeArr({});
    }
    std::vector<CodegenValue> items;
    items.reserve(static_cast<size_t>(arr->size > 0 ? arr->size : 0));
    for (int64_t i = 0; i < arr->size; ++i) {
        int64_t et = jit_array_elem_type(arr, i);
        int64_t ev = jit_array_load_value(arr, i);
        items.push_back(jitSlotToCodegen(ev, et, depth + 1));
    }
    return CodegenValue::makeArr(std::move(items));
}

CodegenValue jitMapToCodegen(void* mapPtr, int depth) {
    if (!mapPtr || depth > kMaxBridgeDepth) return CodegenValue::makeMap({});
    JITMap* map = jit_map_from_entries_checked(mapPtr);
    if (!map || map->magic != JIT_MAP_MAGIC || map->capacity <= 0) {
        return CodegenValue::makeMap({});
    }
    std::map<std::string, CodegenValue> out;
    for (int64_t i = 0; i < map->capacity; ++i) {
        const JITMapEntry& e = map->entries[i];
        if (e.state != 1) continue;
        std::string key;
        if (e.keyType == 4) {
            const char* data = nullptr;
            size_t len = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(e.key)), data, len);
            key.assign(data ? data : "", len);
        } else if (e.keyType == 0) {
            key = std::to_string(e.key);
        } else {
            continue;
        }
        out[std::move(key)] = jitSlotToCodegen(e.value, e.valType, depth + 1);
    }
    return CodegenValue::makeMap(std::move(out));
}

CodegenValue jitSlotToCodegen(int64_t raw, int64_t type, int depth) {
    if (depth > kMaxBridgeDepth) return CodegenValue::makeNil();
    if (type == 0) return CodegenValue::makeInt(raw);
    if (type == 2) return CodegenValue::makeBool(raw != 0);
    if (type == 3) return CodegenValue::makeNil();
    if (type == 4) {
        const char* data = nullptr;
        size_t len = 0;
        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(raw)), data, len);
        return CodegenValue::makeStr(std::string(data ? data : "", len));
    }
    if (type == 5) {
        return jitArrayToCodegen(reinterpret_cast<void*>(static_cast<intptr_t>(raw)), depth + 1);
    }
    if (type == 6) {
        return jitMapToCodegen(reinterpret_cast<void*>(static_cast<intptr_t>(raw)), depth + 1);
    }
    return CodegenValue::makeNil();
}

CodegenValue jitAnySpecToCodegen(void* ptr) {
    if (!ptr) return CodegenValue::makeNil();
    // Try map first, then string, then array using header validation helpers.
    if (jit_map_from_entries_checked(ptr)) {
        return jitMapToCodegen(ptr, 0);
    }
    JITArray* arr = jit_array_from_data(ptr);
    if (arr && jit_is_tracked_header(reinterpret_cast<uintptr_t>(arr)) && arr->magic == JIT_ARRAY_MAGIC) {
        return jitArrayToCodegen(ptr, 0);
    }
    const char* data = nullptr;
    size_t len = 0;
    jit_extract_string_view(ptr, data, len);
    return CodegenValue::makeStr(std::string(data ? data : "", len));
}

void* codegenValueToJitMap(const CodegenValue& val) {
    if (val.kind != CodegenValKind::MAP) {
        void* empty = jit_try_alloc_map(0);
        if (!empty) jit_raise_runtime_error("Out of memory while allocating codegen manifest map");
        return empty;
    }
    void* map = jit_try_alloc_map(static_cast<int64_t>(val.mapVal.size()));
    bool failed = (map == nullptr);
    for (const auto& kv : val.mapVal) {
        if (kv.second.kind == CodegenValKind::STRING) {
            cgMapSetStr(map, kv.first.c_str(), kv.second.strVal, failed);
        }
    }
    if (failed || !map) jit_raise_runtime_error("Out of memory while populating codegen manifest map");
    return map;
}

void* cgTreeResultToMap(const CodegenTreeResult& res) {
    void* map = jit_try_alloc_map(6);
    bool failed = (map == nullptr);
    cgMapSetBool(map, "ok", res.ok, failed);
    cgMapSetBool(map, "dryRun", res.dryRun, failed);
    cgMapSetPtr(map, "dirs", cgStringVecToArray(res.dirs), 5, failed);
    cgMapSetPtr(map, "created", cgStringVecToArray(res.created), 5, failed);
    cgMapSetPtr(map, "skipped", cgStringVecToArray(res.skipped), 5, failed);
    cgMapSetStr(map, "error", res.error, failed);
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating codegen tree result");
    return map;
}

void* cgEmitOrThrow(const std::string& out, const std::string& err) {
    if (!err.empty()) {
        jit_raise_runtime_error(err.c_str());
    }
    return cgAllocString(out);
}

} // namespace

extern "C" void* jit_codegen_languages() {
    JITExecutionGuard guard;
    return cgStringVecToArray(nevaarize::stdlib::codegenLanguages());
}

extern "C" int64_t jit_codegen_has_language(const char* lang) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::codegenHasLanguage(cgStringArg(lang));
}

extern "C" void* jit_codegen_presets() {
    JITExecutionGuard guard;
    return cgStringVecToArray(nevaarize::stdlib::codegenPresets());
}

extern "C" void* jit_codegen_module(const char* lang, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenModule(cgStringArg(lang), jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_class(const char* lang, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenClass(cgStringArg(lang), jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_fn(const char* lang, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenFn(cgStringArg(lang), jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_if_else(const char* lang, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenIfElse(cgStringArg(lang), jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_match(const char* lang, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenMatch(cgStringArg(lang), jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_loop(const char* lang, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenLoop(cgStringArg(lang), jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_try_catch(const char* lang, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenTryCatch(cgStringArg(lang), jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_html(void* nodePtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenHtml(jitAnySpecToCodegen(nodePtr), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_css(void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    std::string out = nevaarize::stdlib::codegenCss(jitMapToCodegen(specPtr, 0), err);
    return cgEmitOrThrow(out, err);
}

extern "C" void* jit_codegen_project(const char* preset, void* specPtr) {
    JITExecutionGuard guard;
    std::string err;
    CodegenValue manifest;
    if (!nevaarize::stdlib::codegenProject(cgStringArg(preset), jitMapToCodegen(specPtr, 0), manifest, err)) {
        jit_raise_runtime_error(err.c_str());
    }
    return codegenValueToJitMap(manifest);
}

void* cgLifecycleResultToMap(const CodegenLifecycleResult& res) {
    void* map = jit_try_alloc_map(9);
    bool failed = (map == nullptr);
    cgMapSetBool(map, "ok", res.ok, failed);
    cgMapSetBool(map, "dryRun", res.dryRun, failed);
    cgMapSetInt(map, "expiresAtMs", res.expiresAtMs, failed);
    cgMapSetInt(map, "ttlMs", res.ttlMs, failed);
    cgMapSetPtr(map, "created", cgStringVecToArray(res.created), 5, failed);
    cgMapSetPtr(map, "removed", cgStringVecToArray(res.removed), 5, failed);
    cgMapSetPtr(map, "skipped", cgStringVecToArray(res.skipped), 5, failed);
    cgMapSetPtr(map, "kept", cgStringVecToArray(res.kept), 5, failed);
    cgMapSetStr(map, "error", res.error, failed);
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating codegen lifecycle result");
    return map;
}

extern "C" void* jit_codegen_tree(const char* rootDir, void* manifestPtr, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    return cgTreeResultToMap(nevaarize::stdlib::codegenTree(
        cgStringArg(rootDir), jitMapToCodegen(manifestPtr, 0), opts));
}

extern "C" void* jit_codegen_remove(const char* rootDir, void* targetsPtr, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    return cgLifecycleResultToMap(nevaarize::stdlib::codegenRemove(
        cgStringArg(rootDir), jitArrayToCodegen(targetsPtr, 0), opts));
}

extern "C" void* jit_codegen_ephemeral(const char* rootDir, void* manifestPtr, int64_t ttlMs, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    return cgLifecycleResultToMap(nevaarize::stdlib::codegenEphemeral(
        cgStringArg(rootDir), jitMapToCodegen(manifestPtr, 0), ttlMs, opts));
}

void* cgStrMapToJitMap(const std::map<std::string, std::string>& m) {
    void* map = jit_try_alloc_map(static_cast<int64_t>(m.size()));
    bool failed = (map == nullptr);
    for (const auto& kv : m) {
        cgMapSetStr(map, kv.first.c_str(), kv.second, failed);
    }
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating codegen string map");
    return map;
}

extern "C" void* jit_codegen_sweep(const char* rootDir, void* ledgerPtr, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    return cgLifecycleResultToMap(nevaarize::stdlib::codegenSweep(
        cgStringArg(rootDir), jitMapToCodegen(ledgerPtr, 0), opts));
}

extern "C" void* jit_codegen_plan(const char* rootDir, void* manifestPtr, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    CodegenPlanResult res = nevaarize::stdlib::codegenPlan(
        cgStringArg(rootDir), jitMapToCodegen(manifestPtr, 0), opts);
    void* map = jit_try_alloc_map(7);
    bool failed = (map == nullptr);
    cgMapSetBool(map, "ok", res.ok, failed);
    cgMapSetPtr(map, "creates", cgStringVecToArray(res.creates), 5, failed);
    cgMapSetPtr(map, "updates", cgStringVecToArray(res.updates), 5, failed);
    cgMapSetPtr(map, "skips", cgStringVecToArray(res.skips), 5, failed);
    cgMapSetPtr(map, "unchanged", cgStringVecToArray(res.unchanged), 5, failed);
    cgMapSetPtr(map, "diffs", cgStrMapToJitMap(res.diffs), 6, failed);
    cgMapSetStr(map, "error", res.error, failed);
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating codegen plan result");
    return map;
}

extern "C" void* jit_codegen_rollback(const char* rootDir, void* ledgerPtr, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    return cgLifecycleResultToMap(nevaarize::stdlib::codegenRollback(
        cgStringArg(rootDir), jitAnySpecToCodegen(ledgerPtr), opts));
}

extern "C" void* jit_codegen_inject(const char* path, void* specPtr, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    CodegenInjectResult res = nevaarize::stdlib::codegenInject(
        cgStringArg(path), jitMapToCodegen(specPtr, 0), opts);
    void* map = jit_try_alloc_map(5);
    bool failed = (map == nullptr);
    cgMapSetBool(map, "ok", res.ok, failed);
    cgMapSetBool(map, "changed", res.changed, failed);
    cgMapSetBool(map, "dryRun", res.dryRun, failed);
    cgMapSetStr(map, "diff", res.diff, failed);
    cgMapSetStr(map, "error", res.error, failed);
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating codegen inject result");
    return map;
}

extern "C" void* jit_codegen_crud(const char* stack, const char* entity, const char* fields, void* optsPtr) {
    JITExecutionGuard guard;
    CodegenValue opts = optsPtr ? jitMapToCodegen(optsPtr, 0) : CodegenValue::makeMap({});
    CodegenValue manifest;
    std::string err;
    if (!nevaarize::stdlib::codegenCrud(
            cgStringArg(stack), cgStringArg(entity), cgStringArg(fields), opts, manifest, err)) {
        jit_raise_runtime_error(err.c_str());
    }
    return codegenValueToJitMap(manifest);
}
