#include "jit_internal.hpp"
#include "regex_engine.hpp"

#include <string>
#include <vector>

namespace {

std::string regexStringArg(const char* ptr) {
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(const_cast<void*>(static_cast<const void*>(ptr)), data, length);
    return std::string(data ? data : "", length);
}

void* regexAllocString(const std::string& value) {
    void* ptr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!ptr) jit_raise_runtime_error("Out of memory while allocating regex result");
    return ptr;
}

} // namespace

extern "C" int64_t jit_regex_is_valid(const char* pattern) {
    JITExecutionGuard guard;
    std::string error;
    return nevaarize::stdlib::regexValidatePattern(regexStringArg(pattern), error) ? 1 : 0;
}

extern "C" int64_t jit_regex_is_match(const char* pattern, const char* text) {
    JITExecutionGuard guard;
    auto result = nevaarize::stdlib::regexSearch(regexStringArg(pattern), regexStringArg(text));
    if (!result.ok) jit_raise_runtime_error(result.error.c_str());
    return result.matched ? 1 : 0;
}

extern "C" int64_t jit_regex_full_match(const char* pattern, const char* text) {
    JITExecutionGuard guard;
    auto result = nevaarize::stdlib::regexFullMatch(regexStringArg(pattern), regexStringArg(text));
    if (!result.ok) jit_raise_runtime_error(result.error.c_str());
    return result.matched ? 1 : 0;
}

extern "C" void* jit_regex_find(const char* pattern, const char* text) {
    JITExecutionGuard guard;
    std::string subject = regexStringArg(text);
    auto result = nevaarize::stdlib::regexSearch(regexStringArg(pattern), subject);
    if (!result.ok) jit_raise_runtime_error(result.error.c_str());
    if (!result.matched) return regexAllocString("");
    return regexAllocString(subject.substr(result.start, result.end - result.start));
}

extern "C" void* jit_regex_replace_all(const char* pattern, const char* text,
                                       const char* replacement) {
    JITExecutionGuard guard;
    std::string output;
    std::string error;
    if (!nevaarize::stdlib::regexReplaceAll(regexStringArg(pattern), regexStringArg(text),
                                             regexStringArg(replacement), output, error)) {
        jit_raise_runtime_error(error.c_str());
    }
    return regexAllocString(output);
}

namespace {

void* regexAllocStringArray(const std::vector<std::string>& items) {
    void* arr = jit_try_alloc_typed_array(static_cast<int64_t>(items.size()), 4);
    if (!arr) jit_raise_runtime_error("Out of memory while allocating regex array");
    for (size_t i = 0; i < items.size(); ++i) {
        void* s = jit_try_alloc_string_copy(items[i].data(), items[i].size());
        if (!s) jit_raise_runtime_error("Out of memory while allocating regex array element");
        arr = jit_array_set_typed(arr, static_cast<int64_t>(i), reinterpret_cast<int64_t>(s), 4);
    }
    return arr;
}

} // namespace

extern "C" void* jit_regex_find_all(const char* pattern, const char* text) {
    JITExecutionGuard guard;
    std::vector<std::string> matches;
    std::string error;
    if (!nevaarize::stdlib::regexFindAll(regexStringArg(pattern), regexStringArg(text), matches, error)) {
        jit_raise_runtime_error(error.c_str());
    }
    return regexAllocStringArray(matches);
}

extern "C" void* jit_regex_split(const char* pattern, const char* text) {
    JITExecutionGuard guard;
    std::vector<std::string> parts;
    std::string error;
    if (!nevaarize::stdlib::regexSplit(regexStringArg(pattern), regexStringArg(text), parts, error)) {
        jit_raise_runtime_error(error.c_str());
    }
    return regexAllocStringArray(parts);
}
