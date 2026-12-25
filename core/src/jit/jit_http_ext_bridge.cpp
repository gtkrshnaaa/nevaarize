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

void httpExtCopyError(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) return;
    size_t pos = 0;
    while (source && *source && pos + 1 < capacity) destination[pos++] = *source++;
    destination[pos] = '\0';
}

} // namespace

extern "C" int64_t jit_http_stream_start(int64_t status, void* headersPtr) {
    JITExecutionGuard guard;
    char error[160];
    error[0] = '\0';
    int64_t handle = -1;
    try {
        auto headers = httpExtStringMap(headersPtr);
        std::vector<std::pair<std::string, std::string>> list;
        list.reserve(headers.size());
        for (const auto& entry : headers) list.push_back(entry);
        handle = nevaarize::httpStreamStart(static_cast<int>(status), list);
    } catch (const std::exception& e) {
        httpExtCopyError(error, sizeof(error), e.what());
    } catch (...) {
        httpExtCopyError(error, sizeof(error), "HTTP stream start failed");
    }
    if (error[0]) jit_raise_runtime_error(error);
    return handle;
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
    char error[160];
    error[0] = '\0';
    void* ptr = nullptr;
    try {
        std::string result = nevaarize::httpCookieSerialize(
            httpExtStringArg(name), httpExtStringArg(value), httpExtStringMap(attrsPtr));
        ptr = jit_try_alloc_string_copy(result.data(), result.size());
        if (!ptr) httpExtCopyError(error, sizeof(error), "Out of memory while allocating HTTP cookie string");
    } catch (const std::exception& e) {
        httpExtCopyError(error, sizeof(error), e.what());
    } catch (...) {
        httpExtCopyError(error, sizeof(error), "HTTP cookie serialization failed");
    }
    if (error[0]) jit_raise_runtime_error(error);
    return ptr;
}

extern "C" void* jit_http_parse_multipart(const char* body, const char* contentType) {
    JITExecutionGuard guard;
    char error[160];
    error[0] = '\0';
    void* result = nullptr;
    try {
        std::vector<nevaarize::HTTPMultipartPart> parts =
            nevaarize::httpParseMultipart(httpExtStringArg(body), httpExtStringArg(contentType));
        result = jit_alloc_empty_array();
        for (const auto& part : parts) {
            void* map = jit_try_alloc_map(4);
            if (!map) {
                result = nullptr;
                httpExtCopyError(error, sizeof(error), "Out of memory while allocating multipart map");
                break;
            }
            map = httpExtMapSet(map, "name", part.name);
            map = httpExtMapSet(map, "filename", part.filename);
            map = httpExtMapSet(map, "contentType", part.contentType);
            map = httpExtMapSet(map, "data", part.data);
            result = jit_array_push_typed(result, reinterpret_cast<int64_t>(map), 6);
        }
    } catch (const std::exception& e) {
        result = nullptr;
        httpExtCopyError(error, sizeof(error), e.what());
    } catch (...) {
        result = nullptr;
        httpExtCopyError(error, sizeof(error), "HTTP multipart parsing failed");
    }
    if (error[0]) jit_raise_runtime_error(error);
    return result;
}
