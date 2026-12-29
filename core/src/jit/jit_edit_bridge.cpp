#include "jit_internal.hpp"
#include "edit.hpp"

#include <cstring>
#include <string>

using nevaarize::stdlib::EditResult;

namespace {

std::string editStringArg(const char* ptr) {
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(const_cast<void*>(static_cast<const void*>(ptr)), data, length);
    return std::string(data ? data : "", length);
}

void* editAllocString(const std::string& value) {
    void* ptr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!ptr) jit_raise_runtime_error("Out of memory while allocating edit string");
    return ptr;
}

void mapSetStr(void*& map, const char* key, const std::string& value, bool& failed) {
    if (failed) return;
    void* k = jit_try_alloc_string_copy(key, std::strlen(key));
    void* v = jit_try_alloc_string_copy(value.data(), value.size());
    if (!k || !v) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(k), reinterpret_cast<int64_t>(v), 4, 4);
}

void mapSetBool(void*& map, const char* key, bool value, bool& failed) {
    if (failed) return;
    void* k = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!k) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(k), value ? 1 : 0, 4, 2);
}

void mapSetInt(void*& map, const char* key, int64_t value, bool& failed) {
    if (failed) return;
    void* k = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!k) {
        failed = true;
        return;
    }
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(k), value, 4, 0);
}

void* editResultToMap(const EditResult& res) {
    void* map = jit_try_alloc_map(5);
    bool failed = (map == nullptr);
    mapSetBool(map, "ok", res.ok, failed);
    mapSetBool(map, "changed", res.changed, failed);
    mapSetInt(map, "count", res.count, failed);
    mapSetStr(map, "diff", res.diff, failed);
    mapSetStr(map, "error", res.error, failed);
    if (failed || !map) jit_raise_runtime_error("Out of memory while allocating edit result map");
    return map;
}

} // namespace

extern "C" void* jit_edit_replace_exact(const char* path, const char* target, const char* replacement) {
    JITExecutionGuard guard;
    return editResultToMap(nevaarize::stdlib::editReplaceExact(
        editStringArg(path), editStringArg(target), editStringArg(replacement)));
}

extern "C" void* jit_edit_replace_unique(const char* path, const char* target, const char* replacement) {
    JITExecutionGuard guard;
    return editResultToMap(nevaarize::stdlib::editReplaceUnique(
        editStringArg(path), editStringArg(target), editStringArg(replacement)));
}

extern "C" void* jit_edit_preview_replace(const char* path, const char* target, const char* replacement) {
    JITExecutionGuard guard;
    return editResultToMap(nevaarize::stdlib::editPreviewReplace(
        editStringArg(path), editStringArg(target), editStringArg(replacement)));
}

extern "C" void* jit_edit_replace_regex(const char* path, const char* pattern, const char* replacement) {
    JITExecutionGuard guard;
    return editResultToMap(nevaarize::stdlib::editReplaceRegex(
        editStringArg(path), editStringArg(pattern), editStringArg(replacement)));
}

extern "C" void* jit_edit_replace_range(const char* path, int64_t startLine, int64_t endLine, const char* replacement) {
    JITExecutionGuard guard;
    return editResultToMap(nevaarize::stdlib::editReplaceRange(
        editStringArg(path), startLine, endLine, editStringArg(replacement)));
}

extern "C" void* jit_edit_insert_lines(const char* path, int64_t afterLine, const char* text) {
    JITExecutionGuard guard;
    return editResultToMap(nevaarize::stdlib::editInsertLines(
        editStringArg(path), afterLine, editStringArg(text)));
}

extern "C" void* jit_edit_delete_range(const char* path, int64_t startLine, int64_t endLine) {
    JITExecutionGuard guard;
    return editResultToMap(nevaarize::stdlib::editDeleteRange(
        editStringArg(path), startLine, endLine));
}

extern "C" void* jit_edit_read_lines(const char* path, int64_t startLine, int64_t endLine) {
    JITExecutionGuard guard;
    return editAllocString(nevaarize::stdlib::editReadLines(
        editStringArg(path), startLine, endLine));
}

extern "C" void* jit_edit_diff_text(const char* oldText, const char* newText, const char* label) {
    JITExecutionGuard guard;
    return editAllocString(nevaarize::stdlib::editDiffText(
        editStringArg(oldText), editStringArg(newText), editStringArg(label)));
}

extern "C" void* jit_edit_diff_file(const char* path, const char* newText) {
    JITExecutionGuard guard;
    return editAllocString(nevaarize::stdlib::editDiffFile(
        editStringArg(path), editStringArg(newText)));
}
