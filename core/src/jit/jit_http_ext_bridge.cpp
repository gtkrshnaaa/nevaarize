#include "jit_internal.hpp"
#include "http.hpp"

#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

std::string httpExtStringArg(const char* ptr) {
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(const_cast<void*>(static_cast<const void*>(ptr)), data, length);
    return std::string(data ? data : "", length);
}

std::unordered_map<std::string, std::string> httpExtStringMap(void* mapPtr) {
    std::unordered_map<std::string, std::string> result;
    if (!mapPtr) return result;
    JITMap* map = jit_map_from_entries_checked(mapPtr);
    if (!map || map->magic != JIT_MAP_MAGIC) return result;
    for (int64_t i = 0; i < map->capacity; ++i) {
        const JITMapEntry& entry = map->entries[i];
        if (entry.state != 1 || entry.keyType != 4 || entry.valType != 4) continue;
        const char* keyData = nullptr;
        size_t keyLength = 0;
        const char* valData = nullptr;
        size_t valLength = 0;
        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)), keyData, keyLength);
        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.value)), valData, valLength);
        result.emplace(std::string(keyData ? keyData : "", keyLength),
                       std::string(valData ? valData : "", valLength));
    }
    return result;
}

void* httpExtAllocString(const std::string& value) {
    void* ptr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!ptr) jit_raise_runtime_error("Out of memory while allocating HTTP extension string");
    return ptr;
}

void* httpExtMapSet(void* map, const char* key, const std::string& value) {
    void* keyPtr = httpExtAllocString(key);
    void* valuePtr = httpExtAllocString(value);
    return jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr),
                             reinterpret_cast<int64_t>(valuePtr), 4, 4);
}

} // namespace

extern "C" int64_t jit_http_stream_start(int64_t status, void* headersPtr) {
    JITExecutionGuard guard;
    try {
        auto headers = httpExtStringMap(headersPtr);
        std::vector<std::pair<std::string, std::string>> list;
        list.reserve(headers.size());
        for (const auto& entry : headers) list.push_back(entry);
        return nevaarize::httpStreamStart(static_cast<int>(status), list);
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    }
}

extern "C" int64_t jit_http_stream_write(int64_t handle, const char* data) {
    JITExecutionGuard guard;
    return nevaarize::httpStreamWrite(handle, httpExtStringArg(data));
}

extern "C" int64_t jit_http_stream_event(int64_t handle, const char* event,
                                            const char* data, const char* id) {
    JITExecutionGuard guard;
    return nevaarize::httpStreamEvent(handle, httpExtStringArg(event),
                                      httpExtStringArg(data), httpExtStringArg(id));
}

extern "C" int64_t jit_http_stream_end(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::httpStreamEnd(handle);
}

extern "C" int64_t jit_http_next() {
    return -2026;
}

extern "C" void* jit_http_cookie_parse(const char* header) {
    JITExecutionGuard guard;
    auto cookies = nevaarize::httpCookieParse(httpExtStringArg(header));
    void* map = jit_try_alloc_map(static_cast<int64_t>(cookies.size()));
    if (!map) jit_raise_runtime_error("Out of memory while allocating cookie map");
    for (const auto& [name, value] : cookies) {
        map = httpExtMapSet(map, name.c_str(), value);
    }
    return map;
}

extern "C" void* jit_http_cookie_serialize(const char* name, const char* value, void* attrsPtr) {
    JITExecutionGuard guard;
    std::string result;
    try {
        result = nevaarize::httpCookieSerialize(
            httpExtStringArg(name), httpExtStringArg(value), httpExtStringMap(attrsPtr));
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    }
    void* ptr = httpExtAllocString(result);
    return ptr;
}

extern "C" void* jit_http_parse_multipart(const char* body, const char* contentType) {
    JITExecutionGuard guard;
    std::vector<nevaarize::HTTPMultipartPart> parts;
    try {
        parts = nevaarize::httpParseMultipart(httpExtStringArg(body), httpExtStringArg(contentType));
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    }
    void* result = jit_alloc_empty_array();
    for (const auto& part : parts) {
        void* map = jit_try_alloc_map(4);
        if (!map) jit_raise_runtime_error("Out of memory while allocating multipart map");
        map = httpExtMapSet(map, "name", part.name);
        map = httpExtMapSet(map, "filename", part.filename);
        map = httpExtMapSet(map, "contentType", part.contentType);
        map = httpExtMapSet(map, "data", part.data);
        result = jit_array_push_typed(result, reinterpret_cast<int64_t>(map), 6);
    }
    return result;
}
