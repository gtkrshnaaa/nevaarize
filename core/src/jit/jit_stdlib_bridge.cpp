#include "jit_internal.hpp"
#include "local_time.hpp"
#include "ascii_ctype.hpp"
#include "random_seed.hpp"
#include "console.hpp"
#include "numeric_text.hpp"
#include "job_store.hpp"
#include "stdio_io.hpp"
#include "path_util.hpp"
#include "time_format.hpp"
#include "time_iso.hpp"
#include "code_layout.hpp"
#include "simd.hpp"
#include <charconv>
#include <climits>
#include <cstring>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif
#include <ctime>
#include <stdexcept>
#include <unordered_set>

// ============================================================================
// STDLIB FFI: STRING
// ============================================================================

static inline JITString* jitRequireString(void* ptr, const char* message) {
    JITString* str = jit_string_from_data_checked(ptr);
    if (!str) jit_raise_runtime_error(message);
    return str;
}

static inline JITArray* jitRequireArray(void* ptr) {
    JITArray* arr = jit_array_from_data_checked(ptr);
    if (!arr) jit_raise_runtime_error("Array operation requires an array receiver");
    return arr;
}

static inline JITMap* jitRequireMap(void* ptr) {
    JITMap* map = jit_map_from_entries_checked(ptr);
    if (!map) jit_raise_runtime_error("Map operation requires a map receiver");
    return map;
}

extern "C" void* jit_string_to_upper(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = jitRequireString(strPtr, "String method requires a string value");
    nevaarize::RootHandle srcRoot(jitGC, strPtr);
    void* newStrPtr = jit_alloc_string_len(str->length);
    if (!newStrPtr) return nullptr;
    char* newData = static_cast<char*>(newStrPtr);
    for (int64_t i = 0; i < str->length; ++i) {
        newData[i] = nevaarize::ascii::toUpper(static_cast<unsigned char>(str->data[i]));
    }
    newData[str->length] = '\0';
    return newStrPtr;
}

extern "C" void* jit_string_to_lower(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = jitRequireString(strPtr, "String method requires a string value");
    nevaarize::RootHandle srcRoot(jitGC, strPtr);
    void* newStrPtr = jit_alloc_string_len(str->length);
    if (!newStrPtr) return nullptr;
    char* newData = static_cast<char*>(newStrPtr);
    for (int64_t i = 0; i < str->length; ++i) {
        newData[i] = nevaarize::ascii::toLower(static_cast<unsigned char>(str->data[i]));
    }
    newData[str->length] = '\0';
    return newStrPtr;
}

extern "C" void* jit_string_trim(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = jitRequireString(strPtr, "String method requires a string value");
    nevaarize::RootHandle srcRoot(jitGC, strPtr);
    int64_t start = 0;
    while (start < str->length && nevaarize::ascii::isSpace(static_cast<unsigned char>(str->data[start]))) start++;
    int64_t end = str->length - 1;
    while (end >= start && nevaarize::ascii::isSpace(static_cast<unsigned char>(str->data[end]))) end--;
    int64_t newLen = (end >= start) ? (end - start + 1) : 0;
    void* newStrPtr = jit_alloc_string_len(newLen);
    if (!newStrPtr) return nullptr;
    if (newLen > 0) {
        memcpy(newStrPtr, str->data + start, newLen);
    }
    static_cast<char*>(newStrPtr)[newLen] = '\0';
    return newStrPtr;
}

static inline void* jitAllocStringUninitLen(int64_t len) {
    size_t totalBytes = jit_string_alloc_bytes(len);
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = len;
    str->length = len;
    str->data[len] = '\0';
    return static_cast<void*>(str->data);
}

extern "C" void* jit_string_split(void* strPtr, void* delimPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !delimPtr) return jit_alloc_array(0);
    JITString* str = jitRequireString(strPtr, "String method requires a string value");
    JITString* delim = jitRequireString(delimPtr, "String delimiter must be a string value");
    const char* text = str->data;
    size_t textLen = static_cast<size_t>(str->length);
    const char* delimiter = delim->data;
    size_t delimLen = static_cast<size_t>(delim->length);

    size_t tokenCount = 0;
    if (delimLen == 0) {
        tokenCount = textLen;
    } else {
        size_t scan = 0;
        while (scan + delimLen <= textLen) {
            if (text[scan] == delimiter[0] &&
                (delimLen == 1 || std::memcmp(text + scan, delimiter, delimLen) == 0)) {
                tokenCount++;
                scan += delimLen;
            } else {
                ++scan;
            }
        }
        tokenCount++;
    }

    void* arrPtr = jit_alloc_typed_array_uninit(static_cast<int64_t>(tokenCount), 4);
    if (!arrPtr) return nullptr;
    JITArray* arr = reinterpret_cast<JITArray*>(
        static_cast<char*>(arrPtr) - offsetof(JITArray, data));
    size_t outIndex = 0;
    auto storeToken = [&](const char* data, size_t len) {
        void* tokenPtr = jitAllocStringUninitLen(static_cast<int64_t>(len));
        if (len > 0 && data) std::memcpy(tokenPtr, data, len);
        static_cast<char*>(tokenPtr)[len] = '\0';
        arr->data[outIndex] = reinterpret_cast<int64_t>(tokenPtr);
        outIndex++;
    };
    if (delimLen == 0) {
        for (size_t i = 0; i < textLen; ++i) storeToken(text + i, 1);
    } else {
        size_t scan = 0;
        size_t segmentStart = 0;
        while (scan + delimLen <= textLen) {
            if (text[scan] == delimiter[0] &&
                (delimLen == 1 || std::memcmp(text + scan, delimiter, delimLen) == 0)) {
                storeToken(text + segmentStart, scan - segmentStart);
                scan += delimLen;
                segmentStart = scan;
            } else {
                ++scan;
            }
        }
        storeToken(text + segmentStart, textLen - segmentStart);
    }
    return arrPtr;
}

extern "C" void* jit_string_replace(void* strPtr, void* oldPtr, void* newPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !oldPtr || !newPtr) return strPtr;
    JITString* str = jitRequireString(strPtr, "replace requires string values");
    JITString* oldS = jitRequireString(oldPtr, "replace requires string values");
    JITString* newS = jitRequireString(newPtr, "replace requires string values");
    nevaarize::RootHandle strRoot(jitGC, strPtr);
    nevaarize::RootHandle oldRoot(jitGC, oldPtr);
    nevaarize::RootHandle newRoot(jitGC, newPtr);
    const char* source = str->data;
    size_t sourceLen = static_cast<size_t>(str->length);
    const char* fromData = oldS->data;
    size_t fromLen = static_cast<size_t>(oldS->length);
    const char* toData = newS->data;
    size_t toLen = static_cast<size_t>(newS->length);

    if (fromLen == 0) {
        void* result = jit_alloc_string_len(static_cast<int64_t>(sourceLen));
        if (result) {
            if (sourceLen > 0) std::memcpy(result, source, sourceLen);
            static_cast<char*>(result)[sourceLen] = '\0';
        }
        return result;
    }

    void* resPtr = nullptr;
    {
        std::string out;
        out.reserve(sourceLen);
        size_t scan = 0;
        size_t segmentStart = 0;
        while (scan + fromLen <= sourceLen) {
            if (source[scan] == fromData[0] &&
                (fromLen == 1 || std::memcmp(source + scan, fromData, fromLen) == 0)) {
                out.append(source + segmentStart, scan - segmentStart);
                out.append(toData, toLen);
                scan += fromLen;
                segmentStart = scan;
            } else {
                ++scan;
            }
        }
        out.append(source + segmentStart, sourceLen - segmentStart);
        resPtr = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!resPtr) jit_raise_runtime_error("Out of memory while allocating string");
    return resPtr;
}

extern "C" void* jit_string_substring(void* strPtr, int64_t start, int64_t length) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = jitRequireString(strPtr, "substring requires a string receiver");
    nevaarize::RootHandle srcRoot(jitGC, strPtr);
    if (start < 0) start = 0;
    if (start >= str->length) return jit_alloc_string_len(0);
    if (length < 0) length = 0;
    
    int64_t actualLen = std::min(length, str->length - start);
    void* newStrPtr = jit_alloc_string_len(actualLen);
    if (newStrPtr) {
        memcpy(newStrPtr, str->data + start, actualLen);
        static_cast<char*>(newStrPtr)[actualLen] = '\0';
    }
    return newStrPtr;
}

extern "C" void* jit_string_char_at(void* strPtr, int64_t index) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = jitRequireString(strPtr, "charAt requires a string receiver");
    nevaarize::RootHandle srcRoot(jitGC, strPtr);
    if (index < 0 || index >= str->length) return jit_alloc_string_len(0);
    void* newStrPtr = jit_alloc_string_len(1);
    if (newStrPtr) {
        static_cast<char*>(newStrPtr)[0] = str->data[index];
        static_cast<char*>(newStrPtr)[1] = '\0';
    }
    return newStrPtr;
}

extern "C" int64_t jit_string_byte_sum(void* strPtr, int64_t start, int64_t end) {
    if (!strPtr || end <= start || start < 0) return 0;
    JITString* str = jit_string_from_data_checked(strPtr);
    if (!str) return 0;
    if (end > str->length) end = str->length;
    int64_t sum = 0;
    for (int64_t i = start; i < end; ++i) {
        sum += static_cast<unsigned char>(str->data[i]);
    }
    return sum;
}

extern "C" int64_t jit_string_poly_hash(void* strPtr, int64_t start, int64_t end, int64_t initial, int64_t base, int64_t mod) {
    if (!strPtr || mod <= 0 || start < 0 || end < start) return initial;
    JITString* str = jit_string_from_data_checked(strPtr);
    if (!str) return initial;
    if (end > str->length) end = str->length;
    uint64_t m = static_cast<uint64_t>(mod);
    uint64_t h = static_cast<uint64_t>(initial) % m;
    uint64_t b = static_cast<uint64_t>(base) % m;
    uint64_t inv = static_cast<uint64_t>((static_cast<unsigned __int128>(1) << 64) / m);
    const unsigned char* data = reinterpret_cast<const unsigned char*>(str->data);
    int maxSteps = 0;
    uint64_t bound = m;
    while (maxSteps < 8) {
        if (bound > (UINT64_MAX - 255) / (b == 0 ? 1 : b)) break;
        bound = bound * b + 255;
        ++maxSteps;
    }
    int64_t i = start;
    if (maxSteps >= 8) {
        for (; i + 8 <= end; i += 8) {
            uint64_t x = h;
            x = x * b + data[i];
            x = x * b + data[i + 1];
            x = x * b + data[i + 2];
            x = x * b + data[i + 3];
            x = x * b + data[i + 4];
            x = x * b + data[i + 5];
            x = x * b + data[i + 6];
            x = x * b + data[i + 7];
            uint64_t q = static_cast<uint64_t>((static_cast<unsigned __int128>(x) * inv) >> 64);
            uint64_t r = x - q * m;
            if (r >= m) r -= m;
            h = r;
        }
    }
    for (; i < end; ++i) {
        uint64_t x = h * b + data[i];
        uint64_t q = static_cast<uint64_t>((static_cast<unsigned __int128>(x) * inv) >> 64);
        uint64_t r = x - q * m;
        if (r >= m) r -= m;
        h = r;
    }
    return static_cast<int64_t>(h);
}

extern "C" JITArrayGetResult jit_map_get_string_fast(void* entriesPtr, void* keyPtr) {
    if (!entriesPtr || !keyPtr) return {0, 0};
    JITMap* map = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    if (map->magic != JIT_MAP_MAGIC || map->size < 0 || map->capacity <= 0) {
        return jit_map_get_key_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), 4);
    }
    JITString* key = reinterpret_cast<JITString*>(static_cast<char*>(keyPtr) - offsetof(JITString, data));
    if (key->magic != JIT_STRING_MAGIC || key->length < 0 || key->length > (1ll << 30)) {
        return jit_map_get_key_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), 4);
    }
    uint32_t hash = key->padding;
    if (hash == 0) {
        hash = jitHashBytes32(key->data, static_cast<size_t>(key->length));
        key->padding = hash;
    }
    const int64_t mask = map->capacity - 1;
    int64_t slot = static_cast<int64_t>(hash & static_cast<uint32_t>(mask));
    int64_t probes = 0;
    while (map->entries[slot].state != 0 && probes < map->capacity) {
        JITMapEntry& entry = map->entries[slot];
        if (entry.state == 1 && entry.keyType == 4) {
            if (entry.key == reinterpret_cast<int64_t>(keyPtr)) {
                entry.hash = hash;
                return {entry.value, static_cast<int64_t>(entry.valType)};
            }
            if (entry.hash != 0 && entry.hash != hash) {
                slot = (slot + 1) & mask;
                ++probes;
                continue;
            }
            const JITString* stored = reinterpret_cast<const JITString*>(
                static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(entry.key))) - offsetof(JITString, data));
            if (stored->magic == JIT_STRING_MAGIC && stored->length == key->length) {
                uint32_t storedHash = stored->padding;
                if (storedHash == 0) {
                    storedHash = jitHashBytes32(stored->data, static_cast<size_t>(stored->length));
                    const_cast<JITString*>(stored)->padding = storedHash;
                }
                if (storedHash == hash &&
                    (key->length == 0 ||
                     std::memcmp(stored->data, key->data, static_cast<size_t>(key->length)) == 0)) {
                    entry.hash = hash;
                    return {entry.value, static_cast<int64_t>(entry.valType)};
                }
            }
        }
        slot = (slot + 1) & mask;
        ++probes;
    }
    if (probes >= map->capacity) {
        return jit_map_get_key_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), 4);
    }
    return {0, 0};
}

extern "C" void* jit_map_set_string_fast(void* entriesPtr, void* keyPtr, int64_t value) {
    JITExecutionGuard guard;
    if (!entriesPtr || !keyPtr) return nullptr;
    JITMap* map = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    if (map->magic != JIT_MAP_MAGIC || map->size < 0 || map->capacity <= 0) {
        return jit_map_set_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), value, 4, 0);
    }
    JITString* key = reinterpret_cast<JITString*>(static_cast<char*>(keyPtr) - offsetof(JITString, data));
    if (key->magic != JIT_STRING_MAGIC || key->length < 0 || key->length > (1ll << 30)) {
        return jit_map_set_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), value, 4, 0);
    }
    map->padding |= JIT_MAP_REF_FLAG;
    if (map->size * 5 >= map->capacity * 4) {
        return jit_map_set_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), value, 4, 0);
    }
    uint32_t hash = key->padding;
    if (hash == 0) {
        hash = jitHashBytes32(key->data, static_cast<size_t>(key->length));
        key->padding = hash;
    }
    const int64_t mask = map->capacity - 1;
    int64_t slot = static_cast<int64_t>(hash & static_cast<uint32_t>(mask));
    int64_t firstTombstone = -1;
    int64_t probes = 0;
    while (map->entries[slot].state != 0 && probes < map->capacity) {
        JITMapEntry& entry = map->entries[slot];
        if (entry.state == 1) {
            if (entry.keyType != 4) {
                return jit_map_set_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), value, 4, 0);
            }
            if (entry.key == reinterpret_cast<int64_t>(keyPtr)) {
                entry.value = value;
                entry.valType = 0;
                entry.hash = hash;
                return entriesPtr;
            }
            if (entry.hash != 0 && entry.hash != hash) {
                slot = (slot + 1) & mask;
                ++probes;
                continue;
            }
            const JITString* stored = reinterpret_cast<const JITString*>(
                static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(entry.key))) - offsetof(JITString, data));
            if (stored->magic == JIT_STRING_MAGIC && stored->length == key->length) {
                uint32_t storedHash = stored->padding;
                if (storedHash == 0) {
                    storedHash = jitHashBytes32(stored->data, static_cast<size_t>(stored->length));
                    const_cast<JITString*>(stored)->padding = storedHash;
                }
                if (storedHash == hash &&
                    (key->length == 0 ||
                     std::memcmp(stored->data, key->data, static_cast<size_t>(key->length)) == 0)) {
                    entry.value = value;
                    entry.valType = 0;
                    entry.hash = hash;
                    return entriesPtr;
                }
            }
        } else if (entry.state == -1 && firstTombstone < 0) {
            firstTombstone = slot;
        }
        slot = (slot + 1) & mask;
        ++probes;
    }
    if (probes >= map->capacity) {
        return jit_map_set_typed(entriesPtr, reinterpret_cast<int64_t>(keyPtr), value, 4, 0);
    }
    int64_t insertSlot = firstTombstone >= 0 ? firstTombstone : slot;
    JITMapEntry& target = map->entries[insertSlot];
    target.key = reinterpret_cast<int64_t>(keyPtr);
    target.value = value;
    target.state = 1;
    target.keyType = 4;
    target.valType = 0;
    target.hash = hash;
    map->size++;
    return entriesPtr;
}

extern "C" JITArrayGetResult jit_index_get_typed(void* container, int64_t containerType, int64_t key, int64_t keyType) {
    if (containerType == 5) {
        if (keyType != 0) jit_raise_index_access_error();
        return jit_array_get(container, key);
    }
    if (containerType == 6) {
        return jit_map_get_key_typed(container, key, keyType);
    }
    jit_raise_index_access_error();
    return {0, 0};
}

extern "C" int64_t jit_string_char_code_at(void* strPtr, int64_t index) {
    JITExecutionGuard guard;
    if (!strPtr) return -1;
    JITString* str = jitRequireString(strPtr, "charCodeAt requires a string receiver");
    if (index < 0 || index >= str->length) return -1;
    return static_cast<int64_t>(static_cast<unsigned char>(str->data[index]));
}

extern "C" NEVAARIZE_HOT_CODE int64_t jit_string_eq(void* strPtr1, void* strPtr2) {
    JITExecutionGuard guard;
    if (!strPtr1 || !strPtr2) return strPtr1 == strPtr2 ? 1 : 0;
    JITString* s1 = jitRequireString(strPtr1, "String equality requires string operands");
    JITString* s2 = jitRequireString(strPtr2, "String equality requires string operands");
    if (s1 == s2) return 1;
    if (s1->length != s2->length) return 0;
    return (memcmp(s1->data, s2->data, s1->length) == 0) ? 1 : 0;
}

static size_t findBytes(const char* haystack, size_t hayLen, const char* needle, size_t needleLen) {
    if (needleLen == 0) return 0;
    if (needleLen > hayLen) return SIZE_MAX;
    if (needleLen == 1) {
        const void* found = std::memchr(haystack, needle[0], hayLen);
        return found ? static_cast<size_t>(static_cast<const char*>(found) - haystack) : SIZE_MAX;
    }
    const size_t last = hayLen - needleLen;
    for (size_t i = 0; i <= last; ++i) {
        if (haystack[i] == needle[0] && std::memcmp(haystack + i + 1, needle + 1, needleLen - 1) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

extern "C" int64_t jit_string_contains(void* strPtr, void* subPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !subPtr) return 0;
    JITString* str = jitRequireString(strPtr, "contains requires string operands");
    JITString* sub = jitRequireString(subPtr, "contains requires string operands");
    return findBytes(str->data, static_cast<size_t>(str->length),
                     sub->data, static_cast<size_t>(sub->length)) != SIZE_MAX ? 1 : 0;
}

extern "C" int64_t jit_string_index_of(void* strPtr, void* subPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !subPtr) return -1;
    JITString* str = jitRequireString(strPtr, "indexOf requires string operands");
    JITString* sub = jitRequireString(subPtr, "indexOf requires string operands");
    size_t pos = findBytes(str->data, static_cast<size_t>(str->length),
                           sub->data, static_cast<size_t>(sub->length));
    return (pos == SIZE_MAX) ? -1 : static_cast<int64_t>(pos);
}

extern "C" NEVAARIZE_HOT_CODE int64_t jit_string_starts_with(void* strPtr, void* prefixPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !prefixPtr) return 0;
    JITString* str = jitRequireString(strPtr, "startsWith requires string operands");
    JITString* prefix = jitRequireString(prefixPtr, "startsWith requires string operands");
    if (prefix->length > str->length) return 0;
    return (memcmp(str->data, prefix->data, prefix->length) == 0) ? 1 : 0;
}

extern "C" int64_t jit_string_ends_with(void* strPtr, void* suffixPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !suffixPtr) return 0;
    JITString* str = jitRequireString(strPtr, "endsWith requires string operands");
    JITString* suffix = jitRequireString(suffixPtr, "endsWith requires string operands");
    if (suffix->length > str->length) return 0;
    return (memcmp(str->data + (str->length - suffix->length), suffix->data, suffix->length) == 0) ? 1 : 0;
}

extern "C" int64_t jit_string_length(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return 0;
    uintptr_t raw = reinterpret_cast<uintptr_t>(strPtr);
    if (raw < 0x400000 || (raw & 0x7) != 0 || raw > 0x7fffffffffff) {
        jit_raise_runtime_error("length requires array, map, or string receiver");
    }
    uintptr_t headerAddr = raw - offsetof(JITString, data);
    if (!jit_is_tracked_header(headerAddr)) {
        jit_raise_runtime_error("length requires array, map, or string receiver");
    }
    JITString* str = reinterpret_cast<JITString*>(headerAddr);
    if (str->magic == JIT_STRING_MAGIC) {
        if (str->length < 0 || str->length > (1ll << 50)) {
            jit_raise_runtime_error("length requires array, map, or string receiver");
        }
        return str->length;
    }
    if (str->magic == JIT_ARRAY_MAGIC) {
        JITArray* arr = jit_array_from_data_checked(strPtr);
        if (!arr) jit_raise_runtime_error("length requires array, map, or string receiver");
        return arr->size;
    }
    if (str->magic == JIT_MAP_MAGIC) {
        JITMap* map = jit_map_from_entries_checked(strPtr);
        if (!map) jit_raise_runtime_error("length requires array, map, or string receiver");
        return map->size;
    }
    jit_raise_runtime_error("length requires array, map, or string receiver");
}

extern "C" void* jit_string_join_parts_fast(void* strPtr, void* splitPtr, void* joinPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return jit_alloc_string("");
    JITString* text = jitRequireString(strPtr, "splitJoin requires a string value");
    JITString* split = jitRequireString(splitPtr, "splitJoin split delimiter must be a string value");
    JITString* join = jitRequireString(joinPtr, "splitJoin join delimiter must be a string value");
    const size_t textLen = static_cast<size_t>(text->length);
    const size_t splitLen = static_cast<size_t>(split->length);
    const size_t joinLen = static_cast<size_t>(join->length);
    if (splitLen == 1 && joinLen == 1) {
        size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(textLen));
        void* mem = jitGC.allocateDeferredNoZero(totalBytes);
        if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
        JITString* res = static_cast<JITString*>(mem);
        res->magic = JIT_STRING_MAGIC;
        res->padding = 0;
        res->capacity = static_cast<int64_t>(textLen);
        res->length = static_cast<int64_t>(textLen);
        const char from = split->data[0];
        const char to = join->data[0];
        for (size_t i = 0; i < textLen; ++i) {
            char c = text->data[i];
            res->data[i] = c == from ? to : c;
        }
        res->data[textLen] = '\0';
        return static_cast<void*>(res->data);
    }
    size_t outputLen = 0;
    size_t count = 0;
    if (splitLen == 0) {
        count = textLen > 0 ? textLen - 1 : 0;
        if (joinLen > 0 && count > (SIZE_MAX - textLen) / joinLen) {
            jit_raise_runtime_error("splitJoin result length overflow");
        }
        outputLen = textLen + count * joinLen;
    } else {
        size_t scan = 0;
        while (scan + splitLen <= textLen) {
            bool match = text->data[scan] == split->data[0] &&
                (splitLen == 1 || std::memcmp(text->data + scan, split->data, splitLen) == 0);
            if (match) {
                count++;
                scan += splitLen;
            } else {
                ++scan;
            }
        }
        size_t removed = count * splitLen;
        size_t added = (joinLen > 0 && count > 0 && count > (SIZE_MAX - (textLen - removed)) / joinLen)
            ? SIZE_MAX : count * joinLen;
        if (removed > textLen || added == SIZE_MAX || (textLen - removed) > SIZE_MAX - added) {
            jit_raise_runtime_error("splitJoin result length overflow");
        }
        outputLen = textLen - removed + added;
    }
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(outputLen));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = static_cast<int64_t>(outputLen);
    res->length = static_cast<int64_t>(outputLen);
    char* dst = res->data;
    size_t pos = 0;
    if (splitLen == 0) {
        for (size_t i = 0; i < textLen; ++i) {
            if (i > 0 && joinLen > 0) {
                std::memcpy(dst + pos, join->data, joinLen);
                pos += joinLen;
            }
            dst[pos++] = text->data[i];
        }
    } else {
        size_t scan = 0;
        size_t segmentStart = 0;
        while (scan + splitLen <= textLen) {
            bool match = text->data[scan] == split->data[0] &&
                (splitLen == 1 || std::memcmp(text->data + scan, split->data, splitLen) == 0);
            if (match) {
                size_t chunk = scan - segmentStart;
                if (chunk > 0) {
                    std::memcpy(dst + pos, text->data + segmentStart, chunk);
                    pos += chunk;
                }
                if (joinLen > 0) {
                    std::memcpy(dst + pos, join->data, joinLen);
                    pos += joinLen;
                }
                scan += splitLen;
                segmentStart = scan;
            } else {
                ++scan;
            }
        }
        size_t tail = textLen - segmentStart;
        if (tail > 0) {
            std::memcpy(dst + pos, text->data + segmentStart, tail);
            pos += tail;
        }
    }
    dst[pos] = '\0';
    return static_cast<void*>(dst);
}

extern "C" void* jit_string_join(void* arrayPtr, void* delimPtr) {
    JITExecutionGuard guard;
    if (!arrayPtr || !delimPtr) return jit_alloc_string("");
    JITArray* arr = jitRequireArray(arrayPtr);
    if (!arr) jit_raise_runtime_error("join requires an array receiver");
    JITString* delim = jitRequireString(delimPtr, "String join delimiter must be a string value");
    nevaarize::RootHandle arrInputRoot(jitGC, arrayPtr);
    nevaarize::RootHandle delimRoot(jitGC, delimPtr);
    const char* delimData = delim->data;
    size_t delimLen = static_cast<size_t>(delim->length);
    const bool homogeneousInts = arr->elemType == 0 || arr->elemType == JIT_ARRAY_PACKED_INT;
    if (homogeneousInts) {
        const bool packed = arr->elemType == JIT_ARRAY_PACKED_INT;
        const int32_t* packedData = reinterpret_cast<const int32_t*>(arr->data);
        size_t upperBound = arr->size > 0 ? static_cast<size_t>(arr->size) * (22 + delimLen) : 0;
        if (upperBound <= 8192) {
            char temp[8192];
            size_t pos = 0;
            for (int64_t i = 0; i < arr->size; ++i) {
                if (i > 0 && delimLen > 0) {
                    std::memcpy(temp + pos, delimData, delimLen);
                    pos += delimLen;
                }
                int64_t value = packed ? static_cast<int64_t>(packedData[i]) : arr->data[i];
                char digits[24];
                size_t len = 0;
                if (value < 0) {
                    temp[pos++] = '-';
                    uint64_t mag = static_cast<uint64_t>(-(value + 1)) + 1u;
                    do { digits[len++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
                } else {
                    uint64_t mag = static_cast<uint64_t>(value);
                    do { digits[len++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
                }
                while (len > 0) temp[pos++] = digits[--len];
            }
            size_t totalLen = pos;
            size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(totalLen));
            void* mem = jitGC.allocateDeferredNoZero(totalBytes);
            if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
            JITString* res = static_cast<JITString*>(mem);
            res->magic = JIT_STRING_MAGIC;
            res->padding = 0;
            res->capacity = static_cast<int64_t>(totalLen);
            res->length = static_cast<int64_t>(totalLen);
            if (totalLen > 0) std::memcpy(res->data, temp, totalLen);
            res->data[totalLen] = '\0';
            return static_cast<void*>(res->data);
        }
        size_t totalLen = arr->size > 1 ? static_cast<size_t>(arr->size - 1) * delimLen : 0;
        char numbers[32];
        for (int64_t i = 0; i < arr->size; ++i) {
            int64_t value = packed ? static_cast<int64_t>(packedData[i]) : arr->data[i];
            int len = 0;
            uint64_t mag = 0;
            if (value < 0) {
                numbers[len++] = '-';
                mag = static_cast<uint64_t>(-(value + 1)) + 1u;
            } else {
                mag = static_cast<uint64_t>(value);
            }
            char digits[24];
            int d = 0;
            do { digits[d++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
            while (d > 0) numbers[len++] = digits[--d];
            totalLen += static_cast<size_t>(len);
        }
        size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(totalLen));
        void* mem = jitGC.allocateDeferredNoZero(totalBytes);
        if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
        JITString* res = static_cast<JITString*>(mem);
        res->magic = JIT_STRING_MAGIC;
        res->padding = 0;
        res->capacity = static_cast<int64_t>(totalLen);
        res->length = static_cast<int64_t>(totalLen);
        char* dst = res->data;
        size_t pos = 0;
        for (int64_t i = 0; i < arr->size; ++i) {
            if (i > 0 && delimLen > 0) {
                std::memcpy(dst + pos, delimData, delimLen);
                pos += delimLen;
            }
            int64_t value = packed ? static_cast<int64_t>(packedData[i]) : arr->data[i];
            int len = 0;
            uint64_t mag = 0;
            if (value < 0) {
                numbers[len++] = '-';
                mag = static_cast<uint64_t>(-(value + 1)) + 1u;
            } else {
                mag = static_cast<uint64_t>(value);
            }
            char digits[24];
            int d = 0;
            do { digits[d++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
            while (d > 0) numbers[len++] = digits[--d];
            std::memcpy(dst + pos, numbers, static_cast<size_t>(len));
            pos += static_cast<size_t>(len);
        }
        dst[pos] = '\0';
        return static_cast<void*>(dst);
    }
    size_t estimated = 0;
    const bool homogeneousStrings = arr->elemType == 4;
    auto elemString = [&](int64_t i) -> JITString* {
        int64_t elemVal = 0;
        if (homogeneousStrings) {
            elemVal = arr->data[i];
        } else {
            if (jit_array_elem_type(arr, i) != 4) return nullptr;
            elemVal = jit_array_load_value(arr, i);
        }
        if (elemVal == 0) return nullptr;
        JITString* part = reinterpret_cast<JITString*>(
            static_cast<char*>(reinterpret_cast<void*>(static_cast<intptr_t>(elemVal))) -
            offsetof(JITString, data));
        if (part->magic != JIT_STRING_MAGIC || part->length < 0) return nullptr;
        return part;
    };
    if (arr->size > 0) estimated = static_cast<size_t>(arr->size - 1) * delimLen;
    for (int64_t i = 0; i < arr->size; ++i) {
        JITString* part = elemString(i);
        if (part) estimated += static_cast<size_t>(part->length);
    }
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(estimated));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = static_cast<int64_t>(estimated);
    res->length = static_cast<int64_t>(estimated);
    char* dst = res->data;
    size_t pos = 0;
    for (int64_t i = 0; i < arr->size; ++i) {
        if (i > 0 && delimLen > 0) {
            std::memcpy(dst + pos, delimData, delimLen);
            pos += delimLen;
        }
        JITString* part = elemString(i);
        if (part && part->length > 0) {
            size_t len = static_cast<size_t>(part->length);
            std::memcpy(dst + pos, part->data, len);
            pos += len;
        }
    }
    dst[pos] = '\0';
    return static_cast<void*>(dst);
}

extern "C" void* jit_string_repeat(void* strPtr, int64_t count) {
    JITExecutionGuard guard;
    if (!strPtr) return jit_alloc_string("");
    JITString* str = jitRequireString(strPtr, "repeat requires a string receiver");
    if (count <= 0) return jit_alloc_string("");
    nevaarize::RootHandle srcRoot(jitGC, strPtr);
    const size_t unit = static_cast<size_t>(str->length);
    if (unit > 0 && static_cast<size_t>(count) > (std::numeric_limits<size_t>::max() / 2) / unit) {
        jit_raise_runtime_error("String repetition length overflow");
    }
    size_t total = unit * static_cast<size_t>(count);
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(total));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
    JITString* repeated = static_cast<JITString*>(mem);
    repeated->magic = JIT_STRING_MAGIC;
    repeated->padding = 0;
    repeated->capacity = static_cast<int64_t>(total);
    repeated->length = static_cast<int64_t>(total);
    void* result = repeated->data;
    char* dst = static_cast<char*>(result);
    if (unit == 1) {
        if (total > 0) std::memset(dst, str->data[0], total);
    } else if (unit > 0) {
        size_t filled = std::min(unit, total);
        std::memcpy(dst, str->data, filled);
        while (filled < total) {
            size_t chunk = std::min(filled, total - filled);
            std::memcpy(dst + filled, dst, chunk);
            filled += chunk;
        }
    }
    dst[total] = '\0';
    return result;
}

static bool isValidUtf8Bytes(const unsigned char* data, size_t len) {
    size_t i = 0;
    while (i < len) {
        unsigned char c = data[i];
        if (c <= 0x7F) {
            i += 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= len || (data[i + 1] & 0xC0) != 0x80) return false;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= len) return false;
            unsigned char c1 = data[i + 1];
            unsigned char c2 = data[i + 2];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 >= 0xA0) return false;
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= len) return false;
            unsigned char c1 = data[i + 1];
            unsigned char c2 = data[i + 2];
            unsigned char c3 = data[i + 3];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 >= 0x90) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

extern "C" int64_t jit_string_is_valid_utf8(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return 0;
    JITString* str = jitRequireString(strPtr, "isValidUtf8 requires a string receiver");
    return isValidUtf8Bytes(reinterpret_cast<const unsigned char*>(str->data),
                            static_cast<size_t>(str->length)) ? 1 : 0;
}

static int jitDecodeUtf8(const unsigned char* data, size_t len, size_t pos, uint32_t& cp) {
    if (pos >= len) return 0;
    unsigned char c = data[pos];
    if (c <= 0x7F) { cp = c; return 1; }
    if (c >= 0xC2 && c <= 0xDF) {
        if (pos + 1 >= len || (data[pos + 1] & 0xC0) != 0x80) return -1;
        cp = ((c & 0x1F) << 6) | (data[pos + 1] & 0x3F);
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        if (pos + 2 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return -1;
        if (c == 0xE0 && c1 < 0xA0) return -1;
        if (c == 0xED && c1 >= 0xA0) return -1;
        cp = ((c & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (pos + 3 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2], c3 = data[pos + 3];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return -1;
        if (c == 0xF0 && c1 < 0x90) return -1;
        if (c == 0xF4 && c1 >= 0x90) return -1;
        cp = ((c & 0x07) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
        return 4;
    }
    return -1;
}

extern "C" int64_t jit_string_codepoint_count(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return 0;
    JITString* str = jitRequireString(strPtr, "codePointCount requires a string receiver");
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(str->data);
    size_t length = static_cast<size_t>(str->length);
    int64_t count = 0;
    size_t pos = 0;
    while (pos < length) {
        uint32_t cp = 0;
        int step = jitDecodeUtf8(bytes, length, pos, cp);
        pos += step > 0 ? static_cast<size_t>(step) : 1;
        ++count;
    }
    return count;
}

extern "C" int64_t jit_string_codepoint_at(void* strPtr, int64_t byteOffset) {
    JITExecutionGuard guard;
    if (!strPtr) return -1;
    JITString* str = jitRequireString(strPtr, "codePointAt requires a string receiver");
    const char* data = str->data;
    size_t length = static_cast<size_t>(str->length);
    if (byteOffset < 0 || static_cast<size_t>(byteOffset) >= length) return -1;
    uint32_t cp = 0;
    int step = jitDecodeUtf8(reinterpret_cast<const unsigned char*>(data), length,
                             static_cast<size_t>(byteOffset), cp);
    return step > 0 ? static_cast<int64_t>(cp) : -1;
}

extern "C" void* jit_string_from_codepoint(int64_t codepoint) {
    JITExecutionGuard guard;
    if (codepoint < 0 || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
        jit_raise_runtime_error("Invalid Unicode code point");
    }
    uint32_t cp = static_cast<uint32_t>(codepoint);
    char encoded[4];
    size_t length = 0;
    if (cp <= 0x7F) {
        encoded[0] = static_cast<char>(cp);
        length = 1;
    } else if (cp <= 0x7FF) {
        encoded[0] = static_cast<char>(0xC0 | (cp >> 6));
        encoded[1] = static_cast<char>(0x80 | (cp & 0x3F));
        length = 2;
    } else if (cp <= 0xFFFF) {
        encoded[0] = static_cast<char>(0xE0 | (cp >> 12));
        encoded[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        encoded[2] = static_cast<char>(0x80 | (cp & 0x3F));
        length = 3;
    } else {
        encoded[0] = static_cast<char>(0xF0 | (cp >> 18));
        encoded[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        encoded[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        encoded[3] = static_cast<char>(0x80 | (cp & 0x3F));
        length = 4;
    }
    return jit_alloc_string_n(encoded, static_cast<int64_t>(length));
}

static bool jitExtractString(void* strPtr, const char*& data, size_t& length);
static JITValueResult jit_value_to_result_try(const nevaarize::Value& val, bool& failed);

extern "C" int64_t jit_string_view_root(void* strPtr) {
    JITExecutionGuard guard;
    JITString* str = jitRequireString(strPtr, "viewRoot requires a string value");
    return nevaarize::stdlib::TextViewManager::instance().root(std::string(str->data, static_cast<size_t>(str->length)));
}

extern "C" int64_t jit_string_view_slice(int64_t handle, int64_t start, int64_t length) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().slice(handle, start, length);
}

extern "C" int64_t jit_string_view_length(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().length(handle);
}

extern "C" int64_t jit_string_view_byte_at(int64_t handle, int64_t index) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().byteAt(handle, index);
}

extern "C" void* jit_string_view_to_string(int64_t handle) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string out;
        if (!nevaarize::stdlib::TextViewManager::instance().materialize(handle, out)) {
            result = jit_try_alloc_string_copy("", 0);
        } else {
            result = jit_try_alloc_string_copy(out.data(), out.size());
        }
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_string_view_free(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().release(handle);
}

extern "C" int64_t jit_string_view_active_count() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().activeCount();
}

extern "C" int64_t jit_buffer_create(int64_t initialCapacity) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().create(initialCapacity);
}

extern "C" int64_t jit_buffer_free(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().release(handle);
}

extern "C" int64_t jit_buffer_clear(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().clear(handle);
}

extern "C" int64_t jit_buffer_reserve(int64_t handle, int64_t capacity) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().reserve(handle, capacity);
}

extern "C" int64_t jit_buffer_append(int64_t handle, void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return -1;
    JITString* str = jit_string_from_data_checked(strPtr);
    if (!str) return -1;
    return nevaarize::stdlib::BufferManager::instance().appendBytes(
        handle, str->data, static_cast<size_t>(str->length));
}

extern "C" int64_t jit_buffer_appendInt(int64_t handle, int64_t value) {
    JITExecutionGuard guard;
    std::string text = nevaarize::formatDecimal(value);
    return nevaarize::stdlib::BufferManager::instance().appendBytes(handle, text.data(), text.size());
}

extern "C" int64_t jit_buffer_appendChar(int64_t handle, int64_t codepoint) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().appendChar(handle, codepoint);
}

extern "C" int64_t jit_buffer_appendLine(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().appendLine(handle);
}

extern "C" int64_t jit_buffer_appendSpaces(int64_t handle, int64_t count) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().appendSpaces(handle, count);
}

extern "C" int64_t jit_buffer_length(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().length(handle);
}

extern "C" int64_t jit_buffer_capacity(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().capacity(handle);
}

extern "C" int64_t jit_buffer_getByte(int64_t handle, int64_t index) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().getByte(handle, index);
}

extern "C" void* jit_buffer_toString(int64_t handle) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string text;
        if (!nevaarize::stdlib::BufferManager::instance().copyToString(handle, text)) {
            result = jit_try_alloc_string_copy("", 0);
        } else {
            result = jit_try_alloc_string_copy(text.data(), text.size());
        }
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_buffer_activeCount() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().activeCount();
}

static NEVAARIZE_HOT_CODE bool jitExtractString(void* strPtr, const char*& data, size_t& length) {
    if (!strPtr) {
        data = "";
        length = 0;
        return false;
    }
    jit_extract_string_view(strPtr, data, length);
    return true;
}

extern "C" NEVAARIZE_HOT_CODE void* jit_harness_read_line() {
    JITExecutionGuard guard;
    auto& runtime = nevaarize::stdlib::HarnessRuntime::instance();
    const char* direct = nullptr;
    size_t directLen = 0;
    int directStatus = runtime.tryReadLineDirect(direct, directLen);
    if (directStatus == 1) {
        void* result = jit_alloc_string_len(static_cast<int64_t>(directLen));
        if (result) {
            if (directLen > 0) std::memcpy(result, direct, directLen);
            static_cast<char*>(result)[directLen] = '\0';
        }
        return result;
    }
    if (directStatus < 0) {
        return jit_alloc_immortal_string("");
    }
    static thread_local std::string line;
    if (!runtime.readLine(line)) {
        return jit_alloc_immortal_string("");
    }
    void* result = jit_alloc_string_len(static_cast<int64_t>(line.size()));
    if (result) {
        if (!line.empty()) std::memcpy(result, line.data(), line.size());
        static_cast<char*>(result)[line.size()] = '\0';
    }
    return result;
}

extern "C" int64_t jit_harness_eof() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().eof() ? 1 : 0;
}

extern "C" int64_t jit_harness_last_line_truncated() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().lastLineTruncated() ? 1 : 0;
}

extern "C" NEVAARIZE_HOT_CODE int64_t jit_harness_write_line(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return nevaarize::stdlib::HarnessRuntime::instance().writeLine(data, length);
}

extern "C" int64_t jit_harness_write(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return nevaarize::stdlib::HarnessRuntime::instance().writeRaw(data, length);
}

extern "C" int64_t jit_harness_flush() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().flushStreams();
}

extern "C" int64_t jit_harness_log(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return nevaarize::stdlib::HarnessRuntime::instance().logLine(data, length);
}

static std::string jitHttpJsonEscape(const std::string& input);

static std::string jitHarnessExtractString(void* ptr) {
    if (!ptr) return "";
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(ptr, data, length);
    return std::string(data ? data : "", length);
}

extern "C" int64_t jit_harness_logEvent(void* levelPtr, void* messagePtr, int64_t fieldsVal) {
    JITExecutionGuard guard;
    void* jsonPtr = nullptr;
    if (fieldsVal != 0) {
        if (jit_detect_type(fieldsVal) != 6) {
            return -1;
        }
        jsonPtr = jit_json_stringify(fieldsVal);
    }
    std::string level = jitHarnessExtractString(levelPtr);
    std::string message = jitHarnessExtractString(messagePtr);
    std::string fieldsJson = "{}";
    if (jsonPtr) fieldsJson = jitHarnessExtractString(jsonPtr);
    return nevaarize::stdlib::HarnessRuntime::instance().logEvent(level, message, fieldsJson);
}

extern "C" int64_t jit_harness_metricAdd(void* namePtr, int64_t delta) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricAdd(
        jitHarnessExtractString(namePtr), delta);
}

extern "C" int64_t jit_harness_metricSet(void* namePtr, int64_t value) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricSet(
        jitHarnessExtractString(namePtr), value);
}

extern "C" int64_t jit_harness_metricGet(void* namePtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricGet(
        jitHarnessExtractString(namePtr));
}

extern "C" void* jit_harness_metricRender() {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string rendered = nevaarize::stdlib::HarnessRuntime::instance().metricRender();
        result = jit_try_alloc_string_copy(rendered.data(), rendered.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_harness_metricReset() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricReset();
}

extern "C" int64_t jit_harness_bytesRead() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().bytesRead();
}

extern "C" int64_t jit_harness_bytesWritten() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().bytesWritten();
}

extern "C" int64_t jit_harness_linesRead() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().linesRead();
}

extern "C" int64_t jit_harness_resetMetrics() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().resetMetrics();
}

static std::string jitExtractStringValue(void* strPtr) {
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return std::string(data ? data : "", length);
}

static std::string jitStringArg(const char* ptr) {
    return jitExtractStringValue(const_cast<char*>(ptr));
}

extern "C" int64_t jit_harness_listenUnix(void* pathPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().listenUnix(jitExtractStringValue(pathPtr));
}

extern "C" int64_t jit_harness_acceptUnix() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().acceptUnix();
}

extern "C" int64_t jit_harness_closeUnix() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().closeUnix();
}

extern "C" void* jit_harness_env(void* namePtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string value = nevaarize::stdlib::HarnessRuntime::instance().env(jitExtractStringValue(namePtr));
        result = jit_try_alloc_string_copy(value.data(), value.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_harness_setCapabilities(int64_t mask) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().setCapabilities(mask);
}

extern "C" int64_t jit_harness_capabilities() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().capabilities();
}

extern "C" int64_t jit_harness_jobOpen(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobOpen(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobClose(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobClose(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobCancel(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobCancel(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobIsCancelled(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobIsCancelled(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobActiveCount() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobActiveCount();
}

extern "C" int64_t jit_harness_setMaxJobs(int64_t maxJobs) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().setMaxJobs(maxJobs);
}

extern "C" int64_t jit_harness_sessionOpen(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionOpen(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_sessionClose(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionClose(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_sessionExists(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionExists(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_sessionCount() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionCount();
}

extern "C" int64_t jit_harness_jobStoreInit(void* directoryPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::JobStore::instance().init(
        jitExtractStringValue(directoryPtr));
}

extern "C" void* jit_harness_jobStoreSubmit(void* scriptPtr, void* idempotencyKeyPtr,
                                            int64_t timeoutMs) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string result = nevaarize::stdlib::JobStore::instance().submit(
            jitExtractStringValue(scriptPtr),
            jitExtractStringValue(idempotencyKeyPtr),
            timeoutMs);
        packed = jit_try_alloc_string_copy(result.data(), result.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_harness_jobStoreGet(void* jobIdPtr) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string result = nevaarize::stdlib::JobStore::instance().get(
            jitExtractStringValue(jobIdPtr));
        packed = jit_try_alloc_string_copy(result.data(), result.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_harness_jobStoreList(int64_t limit, int64_t offset) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string result = nevaarize::stdlib::JobStore::instance().list(limit, offset);
        packed = jit_try_alloc_string_copy(result.data(), result.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_harness_jobStoreCancel(void* jobIdPtr, int64_t graceMs) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string result = nevaarize::stdlib::JobStore::instance().cancel(
            jitExtractStringValue(jobIdPtr), graceMs);
        packed = jit_try_alloc_string_copy(result.data(), result.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_harness_jobStoreHealth() {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string result = nevaarize::stdlib::JobStore::instance().health();
        packed = jit_try_alloc_string_copy(result.data(), result.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

static JITValueResult jit_value_to_result_try(const nevaarize::Value& val, bool& failed);

extern "C" void* jit_harness_runWorker(void* scriptPtr, void* inputPtr, int64_t timeoutMs) {
    JITExecutionGuard guard;
    JITValueResult converted{nullptr, 3};
    bool failed = false;
    {
        nevaarize::stdlib::WorkerResult res = nevaarize::stdlib::HarnessRuntime::instance().runWorker(
            jitExtractStringValue(scriptPtr), jitExtractStringValue(inputPtr), timeoutMs);
        auto mapInst = std::make_shared<nevaarize::MapInstance>();
        mapInst->entries[nevaarize::Value::fromString("exitCode")] = nevaarize::Value::fromInt(res.exitCode);
        mapInst->entries[nevaarize::Value::fromString("timedOut")] = nevaarize::Value::fromBool(res.timedOut);
        mapInst->entries[nevaarize::Value::fromString("stdout")] = nevaarize::Value::fromString(res.stdoutText);
        mapInst->entries[nevaarize::Value::fromString("stderr")] = nevaarize::Value::fromString(res.stderrText);
        nevaarize::Value value = nevaarize::Value::fromMap(mapInst);
        converted = jit_value_to_result_try(value, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting worker result");
    return converted.ptr;
}

// Global source directory for CSV path resolution (set per-compilation)
std::string jit_csv_source_dir;
std::string jit_json_source_dir;
std::string jit_claw_source_dir;


static JITValueResult jit_value_to_result_try(const nevaarize::Value& val, bool& failed);

// Convert JIT value to Nevaarize Value using explicit type tag when available
static nevaarize::Value jit_to_value_typed(int64_t val, int64_t explicitType) {
    int64_t type = (explicitType >= 0) ? explicitType : jit_detect_type(val);
    switch (type) {
        case 0:
            return nevaarize::Value::fromInt(val);
        case 1: {
            double d;
            std::memcpy(&d, &val, sizeof(d));
            return nevaarize::Value::fromFloat(d);
        }
        case 2:
            return nevaarize::Value::fromBool(val != 0);
        case 3:
            return nevaarize::Value::nil();
        case 4: {
            JITString* s = (JITString*)((char*)val - offsetof(JITString, data));
            return nevaarize::Value::fromString(std::string(s->data, s->length));
        }
        case 5: {
            JITArray* arr = jitRequireArray(reinterpret_cast<void*>(val));
            std::vector<nevaarize::Value> vec;
            vec.reserve(arr->size);
            for (int64_t i = 0; i < arr->size; ++i) {
                vec.push_back(jit_to_value_typed(jit_array_load_value(arr, i), static_cast<int64_t>(jit_array_elem_type(arr, i))));
            }
            return nevaarize::Value::fromArray(vec);
        }
        case 6: {
            JITMap* map = jitRequireMap(reinterpret_cast<void*>(val));
            auto mapInst = std::make_shared<nevaarize::MapInstance>();
            for (int64_t i = 0; i < map->capacity; ++i) {
                if (map->entries[i].state == 1) {
                    nevaarize::Value k = jit_to_value_typed(map->entries[i].key, static_cast<int64_t>(map->entries[i].keyType));
                    nevaarize::Value v = jit_to_value_typed(map->entries[i].value, static_cast<int64_t>(map->entries[i].valType));
                    mapInst->entries[k] = v;
                }
            }
            return nevaarize::Value::fromMap(mapInst);
        }
    }
    return nevaarize::Value::nil();
}

static nevaarize::Value jit_array_to_value(void* dataPtr) {
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) return nevaarize::Value::fromArray({});
    std::vector<nevaarize::Value> vec;
    vec.reserve(arr->size);

    for (int64_t i = 0; i < arr->size; ++i) {
        vec.push_back(jit_to_value_typed(jit_array_load_value(arr, i), static_cast<int64_t>(jit_array_elem_type(arr, i))));
    }
    return nevaarize::Value::fromArray(std::move(vec));
}

extern "C" void* jit_claw_crawl_file(const char* path) {
    JITExecutionGuard guard;
    if (!path) return jit_alloc_array(0);
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        std::string pathStr = jitStringArg(path);
        auto result = nevaarize::stdlib::parseHTMLFile(pathStr, jit_claw_source_dir);
        res = jit_value_to_result_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting claw result");
    return res.ptr;
}

extern "C" void* jit_claw_crawl_string(const char* content) {
    JITExecutionGuard guard;
    if (!content) return jit_alloc_array(0);
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        std::string contentStr = jitStringArg(content);
        auto result = nevaarize::stdlib::parseHTMLString(contentStr);
        res = jit_value_to_result_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting claw result");
    return res.ptr;
}

extern "C" void* jit_claw_select(void* elementsPtr, const char* selector) {
    JITExecutionGuard guard;
    if (!selector) return jit_alloc_array(0);
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        nevaarize::Value elements = jit_array_to_value(elementsPtr);
        std::string selectorStr = jitStringArg(selector);
        auto result = nevaarize::stdlib::selectElements(elements, selectorStr);
        res = jit_value_to_result_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting claw result");
    return res.ptr;
}

extern "C" int64_t jit_claw_save_csv(const char* path, void* elementsPtr) {
    JITExecutionGuard guard;
    if (!path) return 0;
    nevaarize::Value elements = jit_array_to_value(elementsPtr);
    std::string pathStr = jitStringArg(path);
    bool ok = nevaarize::stdlib::writeCSVFile(pathStr, elements, jit_claw_source_dir);
    return ok ? 1 : 0;
}

extern "C" int64_t jit_claw_save_json(const char* path, void* elementsPtr) {
    JITExecutionGuard guard;
    if (!path) return 0;
    nevaarize::Value elements = jit_array_to_value(elementsPtr);
    std::string pathStr = jitStringArg(path);
    bool ok = nevaarize::stdlib::writeJSONFile(pathStr, elements, jit_claw_source_dir);
    return ok ? 1 : 0;
}

#if defined(__linux__) && defined(__x86_64__)
extern "C" void* _dl_vdso_clock_gettime64 __attribute__((weak));
#endif

extern "C" void* g_jitClockFn = nullptr;

static bool g_jitUseTsc = false;
extern "C" uint64_t g_jitTscMul = 0;

#if defined(__linux__) && defined(__x86_64__)
static inline uint64_t jit_rdtsc() {
    uint32_t lo = 0;
    uint32_t hi = 0;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

static inline void jit_cpuid(uint32_t leaf, uint32_t& a, uint32_t& b,
                             uint32_t& c, uint32_t& d) {
    __asm__ volatile("cpuid"
                     : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(leaf), "c"(0));
}

static inline int64_t jit_tsc_to_ns(uint64_t ticks, uint64_t mul) {
    return static_cast<int64_t>((static_cast<unsigned __int128>(ticks) * mul) >> 64);
}
#endif

static bool g_jitClockCalibrated = false;

static inline void jit_set_clock_fallback() {
#if defined(__linux__) && defined(__x86_64__)
    void* raw = (&_dl_vdso_clock_gettime64 != nullptr) ? _dl_vdso_clock_gettime64 : nullptr;
    g_jitClockFn = raw ? raw : reinterpret_cast<void*>(&clock_gettime);
#else
    g_jitClockFn = reinterpret_cast<void*>(&clock_gettime);
#endif
}

extern "C" __attribute__((no_stack_protector)) NEVAARIZE_HOT_CODE void jit_init_clock_fn() {
    if (g_jitClockFn == nullptr) jit_set_clock_fallback();
#if defined(__linux__) && defined(__x86_64__)
    if (g_jitClockCalibrated) return;
    g_jitClockCalibrated = true;
    if (g_jitClockFn) {
        using ClockFn = int (*)(int, struct timespec*);
        ClockFn clk = reinterpret_cast<ClockFn>(g_jitClockFn);
        struct timespec t0;
        struct timespec t1;
        if (clk(CLOCK_MONOTONIC, &t0) == 0) {
            uint64_t startNs = static_cast<uint64_t>(t0.tv_sec) * 1000000000ULL +
                               static_cast<uint64_t>(t0.tv_nsec);
            uint64_t ticks0 = jit_rdtsc();
            uint64_t elapsedNs = 0;
            while (elapsedNs < 4000000ULL) {
                if (clk(CLOCK_MONOTONIC, &t1) != 0) {
                    elapsedNs = 0;
                    break;
                }
                uint64_t nowNs = static_cast<uint64_t>(t1.tv_sec) * 1000000000ULL +
                                 static_cast<uint64_t>(t1.tv_nsec);
                elapsedNs = nowNs - startNs;
            }
            uint64_t ticks1 = jit_rdtsc();
            uint64_t elapsedTicks = ticks1 - ticks0;
            if (elapsedNs >= 4000000ULL && elapsedTicks >= 1000000ULL) {
                unsigned __int128 numerator = static_cast<unsigned __int128>(elapsedNs) << 64;
                unsigned __int128 mul128 = (numerator + elapsedTicks / 2) / elapsedTicks;
                if (mul128 > 0 && mul128 <= static_cast<unsigned __int128>(~0ULL)) {
                    g_jitTscMul = static_cast<uint64_t>(mul128);
                    g_jitUseTsc = true;
                }
            }
        }
    }
#endif
}

extern "C" NEVAARIZE_HOT_CODE bool jit_tsc_timer_ready() {
    jit_init_clock_fn();
    return g_jitUseTsc;
}

__attribute__((no_stack_protector))
static inline int64_t jit_monotonic_nanos() {
    if (__builtin_expect(g_jitClockFn == nullptr, 0)) jit_set_clock_fallback();
#if defined(__linux__) && defined(__x86_64__)
    if (__builtin_expect(g_jitUseTsc, 1)) {
        return jit_tsc_to_ns(jit_rdtsc(), g_jitTscMul);
    }
#endif
    struct timespec ts;
    using VdsoClock = int (*)(int, struct timespec*);
    reinterpret_cast<VdsoClock>(g_jitClockFn)(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
}

extern "C" __attribute__((no_stack_protector)) int64_t jit_time_millis() {
    return jit_monotonic_nanos() / 1000000LL;
}

extern "C" __attribute__((no_stack_protector)) NEVAARIZE_HOT_CODE int64_t jit_time_nanos() {
    return jit_monotonic_nanos();
}

extern "C" __attribute__((no_stack_protector)) int64_t jit_time_micros() {
    return jit_monotonic_nanos() / 1000LL;
}

extern "C" uint64_t jit_time_clock() {
    JITExecutionGuard guard;
    auto now = std::chrono::high_resolution_clock::now();
    auto epoch = now.time_since_epoch();
    double seconds = std::chrono::duration<double>(epoch).count();
    uint64_t bits;
    std::memcpy(&bits, &seconds, sizeof(bits));
    return bits;
}

extern "C" void jit_time_sleep(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    int64_t ms = 0;
    if (type == 1) {
        double d;
        std::memcpy(&d, &bits, sizeof(double));
        ms = static_cast<int64_t>(d);
    } else {
        ms = static_cast<int64_t>(bits);
    }
    if (ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
}

extern "C" int64_t jit_time_timestamp() {
    auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
}

extern "C" void* jit_alloc_string(const char* s);

extern "C" void* jit_time_format(const char* fmtPtr) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string fmt = jitStringArg(fmtPtr);
        if (fmt.empty()) fmt = "%Y-%m-%d %H:%M:%S";
        auto now = std::chrono::system_clock::now();
        std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm tmBuf = nevaarize::local_time::toLocalTm(static_cast<int64_t>(t));
        std::string formatted = nevaarize::time_format::formatTm(tmBuf, fmt.c_str());
        packed = jit_try_alloc_string_copy(formatted.data(), formatted.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_time_parse_iso8601(const char* textPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::parseIso8601UtcMillis(jitStringArg(textPtr));
}

extern "C" void* jit_time_format_iso8601(int64_t epochMs) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string formatted = nevaarize::stdlib::formatIso8601UtcMillis(epochMs);
        packed = jit_try_alloc_string_copy(formatted.data(), formatted.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" int64_t jit_time_part(int64_t partId) {
    JITExecutionGuard guard;
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf = nevaarize::local_time::toLocalTm(static_cast<int64_t>(t));
    switch (partId) {
        case 0: return tmBuf.tm_year + 1900;
        case 1: return tmBuf.tm_mon + 1;
        case 2: return tmBuf.tm_mday;
        case 3: return tmBuf.tm_hour;
        case 4: return tmBuf.tm_min;
        case 5: return tmBuf.tm_sec;
        default: return 0;
    }
}

static inline double jit_to_double(uint64_t bits, int64_t type) {
    if (type == 0) {
        return static_cast<double>(static_cast<int64_t>(bits));
    }
    if (type == 1) {
        double d;
        std::memcpy(&d, &bits, sizeof(double));
        return d;
    }
    if (type == 2) {
        return (bits & 0xFF) != 0 ? 1.0 : 0.0;
    }
    jit_raise_runtime_error("Math functions require numeric arguments");
}

static inline uint64_t jit_from_double(double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, sizeof(double));
    return bits;
}

static uint64_t& jit_rng_state() {
    static thread_local uint64_t state = 0x9E3779B97F4A7C15ULL;
    return state;
}

static uint64_t jit_rng_next() {
    uint64_t& state = jit_rng_state();
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return state * 2685821657736338717ULL;
}

extern "C" int64_t jit_math_seed(int64_t seed) {
    JITExecutionGuard guard;
    uint64_t& state = jit_rng_state();
    state = static_cast<uint64_t>(seed);
    if (state == 0) state = 0x9E3779B97F4A7C15ULL;
    return 0;
}

extern "C" uint64_t jit_math_random() {
    JITExecutionGuard guard;
    double value = static_cast<double>(jit_rng_next() >> 11) * (1.0 / 9007199254740992.0);
    return jit_from_double(value);
}

extern "C" int64_t jit_math_random_int(uint64_t minBits, int64_t minType, uint64_t maxBits, int64_t maxType, int64_t numArgs) {
    JITExecutionGuard guard;
    int64_t minVal = 0;
    int64_t maxVal = 100;
    if (numArgs >= 2) {
        minVal = static_cast<int64_t>(jit_to_double(minBits, minType));
        maxVal = static_cast<int64_t>(jit_to_double(maxBits, maxType));
    } else if (numArgs == 1) {
        maxVal = static_cast<int64_t>(jit_to_double(minBits, minType));
    }
    if (minVal > maxVal) std::swap(minVal, maxVal);
    uint64_t span = static_cast<uint64_t>(maxVal) - static_cast<uint64_t>(minVal) + 1ULL;
    uint64_t r = jit_rng_next();
    if (span == 0) return static_cast<int64_t>(r);
    return static_cast<int64_t>(static_cast<uint64_t>(minVal) + (r % span));
}

extern "C" uint64_t jit_math_sqrt(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    double v = jit_to_double(bits, type);
    return jit_from_double(std::sqrt(v));
}

extern "C" uint64_t jit_math_abs(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    double v = jit_to_double(bits, type);
    return jit_from_double(std::abs(v));
}

extern "C" uint64_t jit_math_pow(uint64_t bBits, int64_t bType, uint64_t eBits, int64_t eType) {
    JITExecutionGuard guard;
    return jit_from_double(std::pow(jit_to_double(bBits, bType), jit_to_double(eBits, eType)));
}

extern "C" uint64_t jit_math_floor(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::floor(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_ceil(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::ceil(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_round(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::round(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_sin(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::sin(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_cos(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::cos(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_tan(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::tan(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_asin(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::asin(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_acos(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::acos(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_atan(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::atan(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_atan2(uint64_t yBits, int64_t yType, uint64_t xBits, int64_t xType) {
    JITExecutionGuard guard;
    return jit_from_double(std::atan2(jit_to_double(yBits, yType), jit_to_double(xBits, xType)));
}

extern "C" uint64_t jit_math_log(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::log(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_log10(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::log10(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_exp(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    return jit_from_double(std::exp(jit_to_double(bits, type)));
}

extern "C" uint64_t jit_math_min(uint64_t aBits, int64_t aType, uint64_t bBits, int64_t bType) {
    JITExecutionGuard guard;
    return jit_from_double(std::min(jit_to_double(aBits, aType), jit_to_double(bBits, bType)));
}

extern "C" uint64_t jit_math_max(uint64_t aBits, int64_t aType, uint64_t bBits, int64_t bType) {
    JITExecutionGuard guard;
    return jit_from_double(std::max(jit_to_double(aBits, aType), jit_to_double(bBits, bType)));
}

// ============================================================================
// SIMD Vector Operations Bridges
// ============================================================================

static inline bool jit_array_elem_is_float(const JITArray* arr, int64_t index) {
    if (arr->elemType == 1) return true;
    if (arr->elemType == 255) {
        return jit_array_type_tags(const_cast<JITArray*>(arr))[index] == 1;
    }
    return false;
}

static inline double jit_array_num_at(const JITArray* arr, int64_t index) {
    if (jit_array_elem_is_float(arr, index)) {
        double d = 0.0;
        int64_t bits = arr->data[index];
        std::memcpy(&d, &bits, sizeof(d));
        return d;
    }
    return static_cast<double>(jit_array_load_value(arr, index));
}

static inline bool jit_array_range_has_float(const JITArray* arr, int64_t count) {
    if (arr->elemType == 1) return true;
    if (arr->elemType != 255) return false;
    for (int64_t i = 0; i < count; ++i) {
        if (jit_array_elem_is_float(arr, i)) return true;
    }
    return false;
}

static inline bool jit_array_is_pure_int(const JITArray* arr) {
    return arr->elemType == 0;
}

static inline int64_t jit_double_bits(double d) {
    int64_t bits = 0;
    std::memcpy(&bits, &d, sizeof(double));
    return bits;
}

static JITArray* jit_simd_array_arg(void* ptr) {
    if (!ptr) return nullptr;
    return jitRequireArray(ptr);
}

extern "C" char* jit_simd_detect() {
    JITExecutionGuard guard;
    nevaarize::SIMDLevel lvl = nevaarize::detectSIMD();
    const char* str = nevaarize::simdLevelToString(lvl);
    return static_cast<char*>(jit_alloc_string(str));
}

extern "C" int64_t jit_simd_level() {
    JITExecutionGuard guard;
    return static_cast<int64_t>(nevaarize::detectSIMD());
}

static void* jit_simd_binary(void* aPtr, void* bPtr, int op) {
    JITExecutionGuard guard;
    JITArray* arrA = jit_simd_array_arg(aPtr);
    JITArray* arrB = jit_simd_array_arg(bPtr);
    if (!arrA || !arrB) return nullptr;

    int64_t n = arrA->size < arrB->size ? arrA->size : arrB->size;
    bool resultFloat = jit_array_range_has_float(arrA, n) || jit_array_range_has_float(arrB, n);
    int64_t resultElemType = resultFloat ? 1 : 0;
    void* resData = jit_alloc_typed_array(n, resultElemType);
    if (!resData) return nullptr;
    JITArray* resArr = jit_simd_array_arg(resData);
    if (n == 0) return resData;

    if (!resultFloat) {
        if (jit_array_is_pure_int(arrA) && jit_array_is_pure_int(arrB)) {
            if (op == 0) nevaarize::vecAdd_i64(resArr->data, arrA->data, arrB->data, static_cast<size_t>(n));
            else if (op == 1) nevaarize::vecSub_i64(resArr->data, arrA->data, arrB->data, static_cast<size_t>(n));
            else nevaarize::vecMul_i64(resArr->data, arrA->data, arrB->data, static_cast<size_t>(n));
            return resData;
        }
        for (int64_t i = 0; i < n; ++i) {
            int64_t a = static_cast<int64_t>(jit_array_num_at(arrA, i));
            int64_t b = static_cast<int64_t>(jit_array_num_at(arrB, i));
            if (op == 0) resArr->data[i] = a + b;
            else if (op == 1) resArr->data[i] = a - b;
            else resArr->data[i] = a * b;
        }
        return resData;
    }

    if (arrA->elemType == 1 && arrB->elemType == 1) {
        if (op == 0) nevaarize::vecAdd_f64(reinterpret_cast<double*>(resArr->data),
                                           reinterpret_cast<const double*>(arrA->data),
                                           reinterpret_cast<const double*>(arrB->data), static_cast<size_t>(n));
        else if (op == 1) nevaarize::vecSub_f64(reinterpret_cast<double*>(resArr->data),
                                                reinterpret_cast<const double*>(arrA->data),
                                                reinterpret_cast<const double*>(arrB->data), static_cast<size_t>(n));
        else nevaarize::vecMul_f64(reinterpret_cast<double*>(resArr->data),
                                   reinterpret_cast<const double*>(arrA->data),
                                   reinterpret_cast<const double*>(arrB->data), static_cast<size_t>(n));
        return resData;
    }

    double* out = reinterpret_cast<double*>(resArr->data);
    for (int64_t i = 0; i < n; ++i) {
        double a = jit_array_num_at(arrA, i);
        double b = jit_array_num_at(arrB, i);
        if (op == 0) out[i] = a + b;
        else if (op == 1) out[i] = a - b;
        else out[i] = a * b;
    }
    return resData;
}

extern "C" void* jit_simd_add(void* aPtr, void* bPtr) {
    return jit_simd_binary(aPtr, bPtr, 0);
}

extern "C" void* jit_simd_sub(void* aPtr, void* bPtr) {
    return jit_simd_binary(aPtr, bPtr, 1);
}

extern "C" void* jit_simd_mul(void* aPtr, void* bPtr) {
    return jit_simd_binary(aPtr, bPtr, 2);
}

extern "C" uint64_t jit_simd_dot(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITArray* arrA = jit_simd_array_arg(aPtr);
    JITArray* arrB = jit_simd_array_arg(bPtr);
    if (!arrA || !arrB) return 0;
    int64_t n = arrA->size < arrB->size ? arrA->size : arrB->size;
    if (arrA->elemType == 1 && arrB->elemType == 1) {
        double d = nevaarize::vecDot_f64(reinterpret_cast<const double*>(arrA->data),
                                         reinterpret_cast<const double*>(arrB->data),
                                         static_cast<size_t>(n));
        return static_cast<uint64_t>(jit_double_bits(d));
    }
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        sum += jit_array_num_at(arrA, i) * jit_array_num_at(arrB, i);
    }
    return static_cast<uint64_t>(jit_double_bits(sum));
}

extern "C" uint64_t jit_simd_sum(void* arrPtr) {
    JITExecutionGuard guard;
    JITArray* arr = jit_simd_array_arg(arrPtr);
    if (!arr) return 0;
    if (arr->elemType == 1) {
        double d = nevaarize::vecSum_f64(reinterpret_cast<const double*>(arr->data),
                                         static_cast<size_t>(arr->size));
        return static_cast<uint64_t>(jit_double_bits(d));
    }
    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        int64_t s = nevaarize::vecSum_i32(reinterpret_cast<const int32_t*>(arr->data),
                                          static_cast<size_t>(arr->size));
        return static_cast<uint64_t>(jit_double_bits(static_cast<double>(s)));
    }
    if (jit_array_is_pure_int(arr)) {
        int64_t s = nevaarize::vecSum_i64(arr->data, static_cast<size_t>(arr->size));
        return static_cast<uint64_t>(jit_double_bits(static_cast<double>(s)));
    }
    double sum = 0.0;
    for (int64_t i = 0; i < arr->size; ++i) sum += jit_array_num_at(arr, i);
    return static_cast<uint64_t>(jit_double_bits(sum));
}

extern "C" void* jit_simd_scale(void* arrPtr, uint64_t scalarBits, int64_t scalarType) {
    JITExecutionGuard guard;
    JITArray* arr = jit_simd_array_arg(arrPtr);
    if (!arr) return nullptr;
    int64_t n = arr->size;
    bool scalarFloat = scalarType == 1;
    bool resultFloat = scalarFloat || jit_array_range_has_float(arr, n);
    void* resData = jit_alloc_typed_array(n, resultFloat ? 1 : 0);
    if (!resData) return nullptr;
    JITArray* resArr = jit_simd_array_arg(resData);
    if (n == 0) return resData;

    if (!resultFloat) {
        int64_t s = (scalarType == 2 ? (scalarBits != 0 ? 1 : 0) : static_cast<int64_t>(scalarBits));
        if (arr->elemType == JIT_ARRAY_PACKED_INT && s >= INT32_MIN && s <= INT32_MAX) {
            nevaarize::vecMulAdd_i32_to_i64(reinterpret_cast<const int32_t*>(arr->data), s, 0,
                                            resArr->data, static_cast<size_t>(n));
            return resData;
        }
        for (int64_t i = 0; i < n; ++i) resArr->data[i] = jit_array_load_value(arr, i) * s;
        return resData;
    }

    double scalar = 0.0;
    if (scalarFloat) {
        std::memcpy(&scalar, &scalarBits, sizeof(double));
    } else {
        scalar = static_cast<double>(scalarType == 2 ? (scalarBits != 0 ? 1 : 0) : static_cast<int64_t>(scalarBits));
    }
    if (arr->elemType == 1) {
        nevaarize::vecScalarMul_f64(reinterpret_cast<double*>(resArr->data),
                                    reinterpret_cast<const double*>(arr->data), scalar, static_cast<size_t>(n));
        return resData;
    }
    double* out = reinterpret_cast<double*>(resArr->data);
    for (int64_t i = 0; i < n; ++i) out[i] = jit_array_num_at(arr, i) * scalar;
    return resData;
}

static double jit_numeric_scalar_double(uint64_t bits, int64_t type) {
    if (type == 1) {
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(d));
        return d;
    }
    if (type == 2) return bits != 0 ? 1.0 : 0.0;
    return static_cast<double>(static_cast<int64_t>(bits));
}

static int64_t jit_numeric_scalar_int(uint64_t bits, int64_t type) {
    if (type == 2) return bits != 0 ? 1 : 0;
    return static_cast<int64_t>(bits);
}

static void* jit_simd_affine(void* arrPtr, uint64_t mulBits, int64_t mulType,
                             uint64_t addBits, int64_t addType) {
    JITExecutionGuard guard;
    JITArray* arr = jit_simd_array_arg(arrPtr);
    if (!arr) return nullptr;
    if (mulType != 0 && mulType != 1 && mulType != 2) {
        jit_raise_runtime_error("Numeric array operation requires an integer or float multiplier");
    }
    if (addType != 0 && addType != 1 && addType != 2) {
        jit_raise_runtime_error("Numeric array operation requires an integer or float offset");
    }
    int64_t n = arr->size;
    bool resultFloat = mulType == 1 || addType == 1 || arr->elemType == 1 ||
                       (arr->elemType == 255 && jit_array_range_has_float(arr, n));
    if (!resultFloat) {
        int64_t mul = jit_numeric_scalar_int(mulBits, mulType);
        int64_t add = jit_numeric_scalar_int(addBits, addType);
        if (arr->elemType == JIT_ARRAY_PACKED_INT && n > 0 &&
            mul >= INT32_MIN && mul <= INT32_MAX) {
            void* packedData = jit_alloc_typed_array(n, JIT_ARRAY_PACKED_INT);
            if (!packedData) return nullptr;
            JITArray* packedArr = jit_simd_array_arg(packedData);
            if (nevaarize::vecMulAdd_i32_to_i32_checked(
                    reinterpret_cast<const int32_t*>(arr->data), mul, add,
                    reinterpret_cast<int32_t*>(packedArr->data), static_cast<size_t>(n))) {
                return packedData;
            }
        }
        void* resData = jit_alloc_typed_array(n, 0);
        if (!resData) return nullptr;
        JITArray* resArr = jit_simd_array_arg(resData);
        if (n == 0) return resData;
        if (arr->elemType == JIT_ARRAY_PACKED_INT && mul >= INT32_MIN && mul <= INT32_MAX) {
            nevaarize::vecMulAdd_i32_to_i64(reinterpret_cast<const int32_t*>(arr->data), mul, add,
                                            resArr->data, static_cast<size_t>(n));
            return resData;
        }
        for (int64_t i = 0; i < n; ++i) {
            resArr->data[i] = static_cast<int64_t>(jit_array_num_at(arr, i)) * mul + add;
        }
        return resData;
    }
    double mul = jit_numeric_scalar_double(mulBits, mulType);
    double add = jit_numeric_scalar_double(addBits, addType);
    void* resData = jit_alloc_typed_array(n, 1);
    if (!resData) return nullptr;
    JITArray* resArr = jit_simd_array_arg(resData);
    for (int64_t i = 0; i < n; ++i) {
        resArr->data[i] = jit_double_bits(jit_array_num_at(arr, i) * mul + add);
    }
    return resData;
}

extern "C" void* jit_simd_mul_add(void* arrayPtr, int64_t mulValue, int64_t mulType,
                                  int64_t addValue, int64_t addType) {
    return jit_simd_affine(arrayPtr, static_cast<uint64_t>(mulValue), mulType,
                           static_cast<uint64_t>(addValue), addType);
}

extern "C" void* jit_map_reserve(void* entriesPtr, int64_t expected, int64_t expectedType) {
    JITExecutionGuard guard;
    if (!entriesPtr) return nullptr;
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map reserve requires a map receiver");
    int64_t count = (expectedType == 1)
        ? static_cast<int64_t>(std::llround(jit_numeric_scalar_double(static_cast<uint64_t>(expected), expectedType)))
        : jit_numeric_scalar_int(static_cast<uint64_t>(expected), expectedType);
    if (count < 0) jit_raise_runtime_error("Map reserve requires a non-negative count");
    if (map->size > (1ll << 40) - count) jit_raise_runtime_error("Map capacity exceeds addressable memory");
    int64_t needed = map->size + count;
    int64_t cap = 1;
    while (cap * 4 < needed * 5) {
        if (cap > (1ll << 40)) jit_raise_runtime_error("Map capacity exceeds addressable memory");
        cap *= 2;
    }
    if (cap <= map->capacity) return entriesPtr;
    JITMap* orig = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    size_t totalBytes = sizeof(JITMap) + (static_cast<size_t>(cap) - 1) * sizeof(JITMapEntry);
    void* mem = jitGC.allocate(totalBytes); if (!mem) jit_raise_runtime_error("Out of memory while reserving map");
    JITMap* resized = static_cast<JITMap*>(mem);
    resized->magic = JIT_MAP_MAGIC;
    resized->padding = map->padding & JIT_MAP_REF_FLAG;
    resized->capacity = cap;
    resized->size = map->size;
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state != 1) continue;
        int64_t key = map->entries[i].key;
        int64_t keyType = map->entries[i].keyType;
        uint64_t hash = map->entries[i].hash;
        if (hash == 0) {
            if (keyType == 4) {
                const JITString* sk = reinterpret_cast<const JITString*>(
                    static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(key))) - offsetof(JITString, data));
                hash = static_cast<uint64_t>(jitHashBytes32(sk->data, static_cast<size_t>(sk->length)));
            } else {
                hash = jitMapHashNonStringKey(key, keyType);
            }
        }
        int64_t idx = static_cast<int64_t>(hash & static_cast<uint64_t>(cap - 1));
        while (resized->entries[idx].state == 1) idx = (idx + 1) & (cap - 1);
        resized->entries[idx] = map->entries[i];
        resized->entries[idx].hash = static_cast<uint32_t>(hash);
    }
    map->size = -1;
    map->entries[0].state = 0;
    map->entries[0].key = reinterpret_cast<int64_t>(resized->entries);
    map->entries[0].value = 0;
    map->entries[0].keyType = 0;
    map->entries[0].valType = 0;
    if (map->capacity > 1) {
        std::memset(&map->entries[1], 0, static_cast<size_t>(map->capacity - 1) * sizeof(JITMapEntry));
    }
    (void)orig;
    return static_cast<void*>(resized->entries);
}

template <int P>
static inline void bitonicSortPacked(int32_t* a) {
    for (int k = 2; k <= P; k <<= 1) {
        for (int j = k >> 1; j > 0; j >>= 1) {
            for (int i = 0; i < P; ++i) {
                int ixj = i ^ j;
                if (ixj <= i) continue;
                bool asc = (i & k) == 0;
                int32_t lo = a[i] < a[ixj] ? a[i] : a[ixj];
                int32_t hi = a[i] < a[ixj] ? a[ixj] : a[i];
                a[i] = asc ? lo : hi;
                a[ixj] = asc ? hi : lo;
            }
        }
    }
}

#if defined(__x86_64__) || defined(_M_X64)
__attribute__((target("avx2")))
static inline __m256i nva_bitonic_within(__m256i v, __m256i partnerIdx,
                                         __m256i lowerMask, __m256i ascMask) {
    __m256i other = _mm256_permutevar8x32_epi32(v, partnerIdx);
    __m256i mn = _mm256_min_epi32(v, other);
    __m256i mx = _mm256_max_epi32(v, other);
    __m256i ascVal = _mm256_blendv_epi8(mx, mn, lowerMask);
    __m256i descVal = _mm256_blendv_epi8(mn, mx, lowerMask);
    return _mm256_blendv_epi8(descVal, ascVal, ascMask);
}

__attribute__((target("avx2")))
static void nva_sort_i32_le32_avx2(int32_t* dst, int64_t n) {
    alignas(32) int32_t tmp[32];
    int64_t i = 0;
    for (; i < n; ++i) tmp[i] = dst[i];
    for (; i < 32; ++i) tmp[i] = INT_MAX;
    __m256i idx1 = _mm256_setr_epi32(1, 0, 3, 2, 5, 4, 7, 6);
    __m256i idx2 = _mm256_setr_epi32(2, 3, 0, 1, 6, 7, 4, 5);
    __m256i idx4 = _mm256_setr_epi32(4, 5, 6, 7, 0, 1, 2, 3);
    __m256i lower1 = _mm256_setr_epi32(-1, 0, -1, 0, -1, 0, -1, 0);
    __m256i lower2 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
    __m256i lower4 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
    __m256i allAsc = _mm256_set1_epi32(-1);
    __m256i allDesc = _mm256_setzero_si256();
    __m256i byBit1 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
    __m256i byBit2 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
    __m256i v0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp));
    __m256i v1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + 8));
    __m256i v2 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + 16));
    __m256i v3 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + 24));

    v0 = nva_bitonic_within(v0, idx1, lower1, byBit1);
    v1 = nva_bitonic_within(v1, idx1, lower1, byBit1);
    v2 = nva_bitonic_within(v2, idx1, lower1, byBit1);
    v3 = nva_bitonic_within(v3, idx1, lower1, byBit1);

    v0 = nva_bitonic_within(v0, idx2, lower2, byBit2);
    v1 = nva_bitonic_within(v1, idx2, lower2, byBit2);
    v2 = nva_bitonic_within(v2, idx2, lower2, byBit2);
    v3 = nva_bitonic_within(v3, idx2, lower2, byBit2);
    v0 = nva_bitonic_within(v0, idx1, lower1, byBit2);
    v1 = nva_bitonic_within(v1, idx1, lower1, byBit2);
    v2 = nva_bitonic_within(v2, idx1, lower1, byBit2);
    v3 = nva_bitonic_within(v3, idx1, lower1, byBit2);

    v0 = nva_bitonic_within(v0, idx4, lower4, allAsc);
    v1 = nva_bitonic_within(v1, idx4, lower4, allDesc);
    v2 = nva_bitonic_within(v2, idx4, lower4, allAsc);
    v3 = nva_bitonic_within(v3, idx4, lower4, allDesc);
    v0 = nva_bitonic_within(v0, idx2, lower2, allAsc);
    v1 = nva_bitonic_within(v1, idx2, lower2, allDesc);
    v2 = nva_bitonic_within(v2, idx2, lower2, allAsc);
    v3 = nva_bitonic_within(v3, idx2, lower2, allDesc);
    v0 = nva_bitonic_within(v0, idx1, lower1, allAsc);
    v1 = nva_bitonic_within(v1, idx1, lower1, allDesc);
    v2 = nva_bitonic_within(v2, idx1, lower1, allAsc);
    v3 = nva_bitonic_within(v3, idx1, lower1, allDesc);

    {
        __m256i lo = _mm256_min_epi32(v0, v1);
        __m256i hi = _mm256_max_epi32(v0, v1);
        v0 = lo; v1 = hi;
        lo = _mm256_max_epi32(v2, v3);
        hi = _mm256_min_epi32(v2, v3);
        v2 = lo; v3 = hi;
    }
    v0 = nva_bitonic_within(v0, idx4, lower4, allAsc);
    v1 = nva_bitonic_within(v1, idx4, lower4, allAsc);
    v2 = nva_bitonic_within(v2, idx4, lower4, allDesc);
    v3 = nva_bitonic_within(v3, idx4, lower4, allDesc);
    v0 = nva_bitonic_within(v0, idx2, lower2, allAsc);
    v1 = nva_bitonic_within(v1, idx2, lower2, allAsc);
    v2 = nva_bitonic_within(v2, idx2, lower2, allDesc);
    v3 = nva_bitonic_within(v3, idx2, lower2, allDesc);
    v0 = nva_bitonic_within(v0, idx1, lower1, allAsc);
    v1 = nva_bitonic_within(v1, idx1, lower1, allAsc);
    v2 = nva_bitonic_within(v2, idx1, lower1, allDesc);
    v3 = nva_bitonic_within(v3, idx1, lower1, allDesc);

    {
        __m256i lo = _mm256_min_epi32(v0, v2);
        __m256i hi = _mm256_max_epi32(v0, v2);
        v0 = lo; v2 = hi;
        lo = _mm256_min_epi32(v1, v3);
        hi = _mm256_max_epi32(v1, v3);
        v1 = lo; v3 = hi;
    }
    {
        __m256i lo = _mm256_min_epi32(v0, v1);
        __m256i hi = _mm256_max_epi32(v0, v1);
        v0 = lo; v1 = hi;
        lo = _mm256_min_epi32(v2, v3);
        hi = _mm256_max_epi32(v2, v3);
        v2 = lo; v3 = hi;
    }
    v0 = nva_bitonic_within(v0, idx4, lower4, allAsc);
    v1 = nva_bitonic_within(v1, idx4, lower4, allAsc);
    v2 = nva_bitonic_within(v2, idx4, lower4, allAsc);
    v3 = nva_bitonic_within(v3, idx4, lower4, allAsc);
    v0 = nva_bitonic_within(v0, idx2, lower2, allAsc);
    v1 = nva_bitonic_within(v1, idx2, lower2, allAsc);
    v2 = nva_bitonic_within(v2, idx2, lower2, allAsc);
    v3 = nva_bitonic_within(v3, idx2, lower2, allAsc);
    v0 = nva_bitonic_within(v0, idx1, lower1, allAsc);
    v1 = nva_bitonic_within(v1, idx1, lower1, allAsc);
    v2 = nva_bitonic_within(v2, idx1, lower1, allAsc);
    v3 = nva_bitonic_within(v3, idx1, lower1, allAsc);

    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp), v0);
    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + 8), v1);
    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + 16), v2);
    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + 24), v3);
    for (i = 0; i < n; ++i) dst[i] = tmp[i];
    _mm256_zeroupper();
}
#endif

#if defined(__x86_64__) || defined(_M_X64)
template <int K, int J>
__attribute__((target("avx2"), always_inline))
static inline void nva_bitonic_stage64(__m256i (&v)[8]) {
    if constexpr (J >= 8) {
        constexpr int stride = J / 8;
        #pragma clang loop unroll(full)
        for (int g = 0; g < 8; ++g) {
            if ((g & stride) != 0) continue;
            constexpr bool dummy = true;
            (void)dummy;
            int h = g | stride;
            bool asc = ((g * 8) & K) == 0;
            __m256i a = v[g];
            __m256i b = v[h];
            if (asc) {
                v[g] = _mm256_min_epi32(a, b);
                v[h] = _mm256_max_epi32(a, b);
            } else {
                v[g] = _mm256_max_epi32(a, b);
                v[h] = _mm256_min_epi32(a, b);
            }
        }
    } else {
        __m256i idx1 = _mm256_setr_epi32(1, 0, 3, 2, 5, 4, 7, 6);
        __m256i idx2 = _mm256_setr_epi32(2, 3, 0, 1, 6, 7, 4, 5);
        __m256i idx4 = _mm256_setr_epi32(4, 5, 6, 7, 0, 1, 2, 3);
        __m256i lower1 = _mm256_setr_epi32(-1, 0, -1, 0, -1, 0, -1, 0);
        __m256i lower2 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
        __m256i lower4 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
        __m256i allAsc = _mm256_set1_epi32(-1);
        __m256i allDesc = _mm256_setzero_si256();
        __m256i byBit1 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
        __m256i byBit2 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
        #pragma clang loop unroll(full)
        for (int g = 0; g < 8; ++g) {
            __m256i partnerIdx = J == 1 ? idx1 : (J == 2 ? idx2 : idx4);
            __m256i lowerMask = J == 1 ? lower1 : (J == 2 ? lower2 : lower4);
            __m256i ascMask;
            if constexpr (K >= 8) {
                ascMask = (((g * 8) & K) == 0) ? allAsc : allDesc;
            } else if constexpr (K == 4) {
                ascMask = byBit2;
            } else {
                ascMask = byBit1;
            }
            v[g] = nva_bitonic_within(v[g], partnerIdx, lowerMask, ascMask);
        }
    }
}

__attribute__((target("avx2")))
static void nva_sort_i32_le64_avx2(int32_t* dst, int64_t n) {
    alignas(32) int32_t tmp[64];
    int64_t i = 0;
    for (; i < n; ++i) tmp[i] = dst[i];
    for (; i < 64; ++i) tmp[i] = INT_MAX;
    __m256i v[8];
    for (int g = 0; g < 8; ++g) {
        v[g] = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + g * 8));
    }
    nva_bitonic_stage64<2, 1>(v);
    nva_bitonic_stage64<4, 2>(v); nva_bitonic_stage64<4, 1>(v);
    nva_bitonic_stage64<8, 4>(v); nva_bitonic_stage64<8, 2>(v); nva_bitonic_stage64<8, 1>(v);
    nva_bitonic_stage64<16, 8>(v); nva_bitonic_stage64<16, 4>(v);
    nva_bitonic_stage64<16, 2>(v); nva_bitonic_stage64<16, 1>(v);
    nva_bitonic_stage64<32, 16>(v); nva_bitonic_stage64<32, 8>(v);
    nva_bitonic_stage64<32, 4>(v); nva_bitonic_stage64<32, 2>(v);
    nva_bitonic_stage64<32, 1>(v);
    nva_bitonic_stage64<64, 32>(v); nva_bitonic_stage64<64, 16>(v);
    nva_bitonic_stage64<64, 8>(v); nva_bitonic_stage64<64, 4>(v);
    nva_bitonic_stage64<64, 2>(v); nva_bitonic_stage64<64, 1>(v);
    for (int g = 0; g < 8; ++g) {
        _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + g * 8), v[g]);
    }
    for (i = 0; i < n; ++i) dst[i] = tmp[i];
    _mm256_zeroupper();
}
#endif

#if defined(__x86_64__) || defined(_M_X64)
template <int NV, int K, int J>
__attribute__((target("avx2"), always_inline))
static inline void nva_bitonic_stage128(__m256i (&v)[NV]) {
    if constexpr (J >= 8) {
        constexpr int stride = J / 8;
        #pragma clang loop unroll(full)
        for (int g = 0; g < NV; ++g) {
            if ((g & stride) != 0) continue;
            int h = g | stride;
            bool asc = ((g * 8) & K) == 0;
            __m256i a = v[g];
            __m256i b = v[h];
            if (asc) {
                v[g] = _mm256_min_epi32(a, b);
                v[h] = _mm256_max_epi32(a, b);
            } else {
                v[g] = _mm256_max_epi32(a, b);
                v[h] = _mm256_min_epi32(a, b);
            }
        }
    } else {
        __m256i idx = J == 1 ? _mm256_setr_epi32(1, 0, 3, 2, 5, 4, 7, 6)
                    : (J == 2 ? _mm256_setr_epi32(2, 3, 0, 1, 6, 7, 4, 5)
                              : _mm256_setr_epi32(4, 5, 6, 7, 0, 1, 2, 3));
        __m256i lower = J == 1 ? _mm256_setr_epi32(-1, 0, -1, 0, -1, 0, -1, 0)
                      : (J == 2 ? _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0)
                                : _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0));
        __m256i allAsc = _mm256_set1_epi32(-1);
        __m256i allDesc = _mm256_setzero_si256();
        #pragma clang loop unroll(full)
        for (int g = 0; g < NV; ++g) {
            __m256i ascMask;
            if constexpr (K >= 8) {
                ascMask = (((g * 8) & K) == 0) ? allAsc : allDesc;
            } else if constexpr (K == 4) {
                ascMask = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
            } else {
                ascMask = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
            }
            v[g] = nva_bitonic_within(v[g], idx, lower, ascMask);
        }
    }
}

__attribute__((target("avx2")))
static void nva_sort_i32_le128_avx2(int32_t* dst, int64_t n) {
    alignas(32) int32_t tmp[128];
    int64_t i = 0;
    for (; i < n; ++i) tmp[i] = dst[i];
    for (; i < 128; ++i) tmp[i] = INT_MAX;
    __m256i v[16];
    for (int g = 0; g < 16; ++g) {
        v[g] = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + g * 8));
    }
    nva_bitonic_stage128<16, 2, 1>(v);
    nva_bitonic_stage128<16, 4, 2>(v); nva_bitonic_stage128<16, 4, 1>(v);
    nva_bitonic_stage128<16, 8, 4>(v); nva_bitonic_stage128<16, 8, 2>(v);
    nva_bitonic_stage128<16, 8, 1>(v);
    nva_bitonic_stage128<16, 16, 8>(v); nva_bitonic_stage128<16, 16, 4>(v);
    nva_bitonic_stage128<16, 16, 2>(v); nva_bitonic_stage128<16, 16, 1>(v);
    nva_bitonic_stage128<16, 32, 16>(v); nva_bitonic_stage128<16, 32, 8>(v);
    nva_bitonic_stage128<16, 32, 4>(v); nva_bitonic_stage128<16, 32, 2>(v);
    nva_bitonic_stage128<16, 32, 1>(v);
    nva_bitonic_stage128<16, 64, 32>(v); nva_bitonic_stage128<16, 64, 16>(v);
    nva_bitonic_stage128<16, 64, 8>(v); nva_bitonic_stage128<16, 64, 4>(v);
    nva_bitonic_stage128<16, 64, 2>(v); nva_bitonic_stage128<16, 64, 1>(v);
    nva_bitonic_stage128<16, 128, 64>(v); nva_bitonic_stage128<16, 128, 32>(v);
    nva_bitonic_stage128<16, 128, 16>(v); nva_bitonic_stage128<16, 128, 8>(v);
    nva_bitonic_stage128<16, 128, 4>(v); nva_bitonic_stage128<16, 128, 2>(v);
    nva_bitonic_stage128<16, 128, 1>(v);
    for (int g = 0; g < 16; ++g) {
        _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + g * 8), v[g]);
    }
    for (i = 0; i < n; ++i) dst[i] = tmp[i];
    _mm256_zeroupper();
}
#endif

extern "C" void* jit_array_sort(void* arrPtr) {
    JITArray* arr = jit_simd_array_arg(arrPtr);
    if (!arr) jit_raise_runtime_error("sort requires an array receiver");
    int64_t n = arr->size;
    if (n <= 1) return arrPtr;
    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        int32_t* dst = reinterpret_cast<int32_t*>(arr->data);
        if (n <= 64) {
#if defined(__x86_64__) || defined(_M_X64)
            if (nevaarize::hasSIMD(nevaarize::SIMDLevel::AVX2)) {
                if (n <= 32) nva_sort_i32_le32_avx2(dst, n);
                else nva_sort_i32_le64_avx2(dst, n);
                return arrPtr;
            }
#endif
            if (n <= 32) {
                for (int64_t i = 1; i < n; ++i) {
                    int32_t key = dst[i];
                    int32_t* hole = dst + i;
                    const int32_t* begin = dst;
                    while (hole > begin && hole[-1] > key) {
                        *hole = hole[-1];
                        --hole;
                    }
                    *hole = key;
                }
            } else {
                std::sort(dst, dst + n);
            }
        } else if (n <= 128) {
#if defined(__x86_64__) || defined(_M_X64)
            if (nevaarize::hasSIMD(nevaarize::SIMDLevel::AVX2)) {
                nva_sort_i32_le128_avx2(dst, n);
                return arrPtr;
            }
#endif
            std::sort(dst, dst + n);
        } else {
            std::sort(dst, dst + n);
        }
        return arrPtr;
    }
    if (arr->elemType == 0) {
        int64_t* dst = arr->data;
        std::sort(dst, dst + n);
        return arrPtr;
    }
    if (arr->elemType == 1) {
        std::vector<double> vals(static_cast<size_t>(n));
        for (int64_t i = 0; i < n; ++i) {
            double v = 0.0;
            std::memcpy(&v, &arr->data[i], sizeof(double));
            vals[static_cast<size_t>(i)] = v;
        }
        std::sort(vals.begin(), vals.end());
        for (int64_t i = 0; i < n; ++i) {
            std::memcpy(&arr->data[i], &vals[static_cast<size_t>(i)], sizeof(double));
        }
        return arrPtr;
    }
    jit_raise_runtime_error("sort requires a homogeneous numeric array");
    return nullptr;
}

extern "C" void* jit_simd_add_scalar(void* arrayPtr, int64_t value, int64_t type) {
    return jit_simd_affine(arrayPtr, 1, 0, static_cast<uint64_t>(value), type);
}

extern "C" int64_t jit_simd_sum_loop(int64_t n) {
    JITExecutionGuard guard;
    return nevaarize::simdSumLoop(n);
}

/**
 * FFI bridge: Parse a CSV file from JIT-compiled code.
 * Returns a JITArray of JITArrays (rows of string pointers).
 * Each cell is a jit_alloc_string data pointer.
 */
static void* jit_csv_rows_to_array_try(const nevaarize::Value& result, bool& failed) {
    if (!result.isArray() || !result.arrayVal || result.arrayVal->empty()) {
        void* empty = jit_try_alloc_typed_array(0, 0);
        if (!empty) failed = true;
        return empty;
    }
    size_t numRows = result.arrayVal->size();
    void* outerArr = jit_try_alloc_typed_array(static_cast<int64_t>(numRows), 5);
    if (!outerArr) { failed = true; return nullptr; }
    int64_t* outerData = static_cast<int64_t*>(outerArr);
    size_t i = 0;
    for (const auto& row : *result.arrayVal) {
        if (!row.isArray() || !row.arrayVal) {
            void* empty = jit_try_alloc_typed_array(0, 4);
            if (!empty) { failed = true; return nullptr; }
            outerData[i++] = reinterpret_cast<int64_t>(empty);
            continue;
        }
        size_t numCols = row.arrayVal->size();
        void* innerArr = jit_try_alloc_typed_array(static_cast<int64_t>(numCols), 4);
        if (!innerArr) { failed = true; return nullptr; }
        int64_t* innerData = static_cast<int64_t*>(innerArr);
        size_t j = 0;
        for (const auto& cell : *row.arrayVal) {
            const char* data = "";
            size_t length = 0;
            if (cell.isString() && cell.stringVal) {
                data = cell.stringVal->data();
                length = cell.stringVal->size();
            }
            void* strPtr = jit_try_alloc_string_copy(data, length);
            if (!strPtr) { failed = true; return nullptr; }
            innerData[j++] = reinterpret_cast<int64_t>(strPtr);
        }
        outerData[i++] = reinterpret_cast<int64_t>(innerArr);
    }
    return outerArr;
}

extern "C" void* jit_csv_parse_file(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) {
        return jit_alloc_array(0);
    }
    void* output = nullptr;
    bool failed = false;
    {
        std::string pathStr = jitStringArg(path);
        auto result = nevaarize::stdlib::parseCSVFile(pathStr, jit_csv_source_dir);
        output = jit_csv_rows_to_array_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting CSV rows");
    return output;
}

/**
 * FFI bridge: Parse a CSV string from JIT-compiled code.
 */
extern "C" void* jit_csv_parse_string(const char* csvContent) {
    JITExecutionGuard guard;
    if (!csvContent) return jit_alloc_array(0);
    void* output = nullptr;
    bool failed = false;
    {
        std::string content = jitStringArg(csvContent);
        auto result = nevaarize::stdlib::parseCSVString(content);
        output = jit_csv_rows_to_array_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting CSV rows");
    return output;
}

static JITValueResult jit_value_to_result_try(const nevaarize::Value& val, bool& failed) {
    JITValueResult res;
    if (failed) return res;
    if (val.isNil()) {
        res.ptr = nullptr;
        res.type = 3;
    } else if (val.isInt()) {
        res.ptr = reinterpret_cast<void*>(val.intVal);
        res.type = 0;
    } else if (val.isFloat()) {
        union { double d; void* p; } u;
        u.d = val.floatVal;
        res.ptr = u.p;
        res.type = 1;
    } else if (val.isBool()) {
        res.ptr = reinterpret_cast<void*>(val.boolVal ? 1 : 0);
        res.type = 2;
    } else if (val.isString() && val.stringVal) {
        void* str = jit_try_alloc_string_copy(val.stringVal->data(), val.stringVal->size());
        if (!str) { failed = true; return {}; }
        res.ptr = str;
        res.type = 4;
    } else if (val.isArray() && val.arrayVal) {
        void* arr = jit_try_alloc_typed_array(static_cast<int64_t>(val.arrayVal->size()), 255);
        if (!arr) { failed = true; return {}; }
        for (size_t i = 0; i < val.arrayVal->size(); ++i) {
            JITValueResult child = jit_value_to_result_try((*val.arrayVal)[i], failed);
            if (failed) return {};
            arr = jit_array_set_typed(arr, static_cast<int64_t>(i), reinterpret_cast<int64_t>(child.ptr), child.type);
        }
        res.ptr = arr;
        res.type = 5;
    } else if (val.isMap() && val.mapVal) {
        void* mapData = jit_try_alloc_map(static_cast<int64_t>(val.mapVal->entries.size()));
        if (!mapData) { failed = true; return {}; }
        for (const auto& [k, v] : val.mapVal->entries) {
            JITValueResult keyRes = jit_value_to_result_try(k, failed);
            if (failed) return {};
            JITValueResult valRes = jit_value_to_result_try(v, failed);
            if (failed) return {};
            mapData = jit_map_set_typed(mapData, reinterpret_cast<int64_t>(keyRes.ptr),
                                        reinterpret_cast<int64_t>(valRes.ptr), keyRes.type, valRes.type);
        }
        res.ptr = mapData;
        res.type = 6;
    } else {
        res.ptr = nullptr;
        res.type = 3;
    }
    return res;
}

/**
 * FFI bridge: Parse a JSON file from JIT-compiled code.
 */
extern "C" void* jit_json_parse_file(const char* path, int64_t* typePtr) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) {
        if (typePtr) *typePtr = 3;
        return nullptr;
    }
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        std::string pathStr = jitStringArg(path);
        auto result = nevaarize::stdlib::parseJSONFile(pathStr, jit_json_source_dir);
        res = jit_value_to_result_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON result");
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

/**
 * FFI bridge: Parse a JSON string from JIT-compiled code.
 */
extern "C" void* jit_json_parse_string(const char* content, int64_t* typePtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(const_cast<char*>(content), data, length);
    JITValueResult res = jitJsonParseStringDirect(data ? data : "", length);
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

// --- IO Module Bridges ---
static std::string jitResolveIOPath(const char* path) {
    std::string pathStr = jitStringArg(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        pathStr = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
    }
    return pathStr;
}

extern "C" void* jit_io_read_file(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ) || !path) {
        return jit_alloc_string("");
    }
    {
        JITString* ps = jit_string_from_data_checked(const_cast<char*>(path));
        if (ps && ps->length > 0 && ps->data[0] == '/') {
            int fd = ::open(ps->data, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                char smallBuf[4096];
                ssize_t first = -1;
                do {
                    first = ::read(fd, smallBuf, sizeof(smallBuf));
                } while (first < 0 && errno == EINTR);
                if (first >= 0 && first < static_cast<ssize_t>(sizeof(smallBuf))) {
                    int64_t len = static_cast<int64_t>(first);
                    void* data = jitAllocStringUninitLen(len);
                    char* dst = static_cast<char*>(data);
                    if (len > 0) std::memcpy(dst, smallBuf, static_cast<size_t>(len));
                    ::close(fd);
                    JITString* res = reinterpret_cast<JITString*>(dst - offsetof(JITString, data));
                    res->length = len;
                    dst[len] = '\0';
                    return data;
                }
                if (first > 0) {
                    struct stat st;
                    if (::fstat(fd, &st) == 0 && st.st_size >= first && st.st_size < (1ll << 40)) {
                        int64_t len = static_cast<int64_t>(st.st_size);
                        void* data = jitAllocStringUninitLen(len);
                        char* dst = static_cast<char*>(data);
                        std::memcpy(dst, smallBuf, static_cast<size_t>(first));
                        size_t done = static_cast<size_t>(first);
                        while (done < static_cast<size_t>(len)) {
                            ssize_t got = ::read(fd, dst + done, static_cast<size_t>(len) - done);
                            if (got <= 0) break;
                            done += static_cast<size_t>(got);
                        }
                        ::close(fd);
                        JITString* res = reinterpret_cast<JITString*>(dst - offsetof(JITString, data));
                        res->length = static_cast<int64_t>(done);
                        dst[done] = '\0';
                        return data;
                    }
                }
                ::close(fd);
            }
        }
    }
    bool readOk = false;
    void* result = nullptr;
    {
        std::string pathStr = jitResolveIOPath(path);
        std::string content;
        readOk = nevaarize::stdio_io::readFile(pathStr, content);
        if (readOk) result = jit_try_alloc_string_copy(content.data(), content.size());
    }
    if (!result) {
        if (!readOk) {
            result = jit_try_alloc_string_copy("", 0);
            if (result) return result;
        }
        jit_raise_runtime_error("Out of memory while allocating string");
    }
    return result;
}

extern "C" int64_t jit_io_write_file(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE) || !path || !content) return 0;
    {
        JITString* ps = jit_string_from_data_checked(const_cast<char*>(path));
        JITString* cs = jit_string_from_data_checked(const_cast<char*>(content));
        if (ps && cs && ps->length > 0 && ps->data[0] == '/') {
            int fd = ::open(ps->data, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
            if (fd < 0) return 0;
            const size_t size = static_cast<size_t>(cs->length);
            const char* src = cs->data;
            size_t done = 0;
            bool ok = true;
            while (done < size) {
                ssize_t wrote = ::write(fd, src + done, size - done);
                if (wrote < 0) {
                    if (errno == EINTR) continue;
                    ok = false;
                    break;
                }
                if (wrote == 0) { ok = false; break; }
                done += static_cast<size_t>(wrote);
            }
            if (::close(fd) != 0) ok = false;
            return ok ? 1 : 0;
        }
    }
    std::string pathStr = jitResolveIOPath(path);
    std::string contentStr = jitStringArg(content);
    return nevaarize::stdio_io::writeFile(pathStr, contentStr, false) ? 1 : 0;
}

extern "C" int64_t jit_io_append_file(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE) || !path || !content) return 0;
    std::string pathStr = jitResolveIOPath(path);
    std::string contentStr = jitStringArg(content);
    return nevaarize::stdio_io::writeFile(pathStr, contentStr, true) ? 1 : 0;
}

extern "C" int64_t jit_io_write_file_atomic(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE) || !path || !content) return 0;
    std::string pathStr = jitResolveIOPath(path);
    std::string contentStr = jitStringArg(content);
    return nevaarize::stdio_io::writeFileAtomic(pathStr, contentStr, 0600) ? 1 : 0;
}

extern "C" int64_t jit_fs_path_exists(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ) || !path) return 0;
    std::string pathStr = jitResolveIOPath(path);
    return nevaarize::path_util::exists(pathStr) ? 1 : 0;
}

extern "C" void* jit_io_read_line() {
    JITExecutionGuard guard;
    bool readOk = false;
    void* result = nullptr;
    {
        std::string line;
        readOk = nevaarize::console::readLine(line);
        if (readOk) result = jit_try_alloc_string_copy(line.data(), line.size());
    }
    if (!result) {
        if (!readOk) {
            result = jit_try_alloc_string_copy("", 0);
            if (result) return result;
        }
        jit_raise_runtime_error("Out of memory while allocating string");
    }
    return result;
}

extern "C" void* jit_io_input(const char* prompt) {
    JITExecutionGuard guard;
    bool readOk = false;
    void* result = nullptr;
    {
        if (prompt) {
            std::string promptStr = jitStringArg(prompt);
            if (!promptStr.empty()) {
                nevaarize::console::out << promptStr;
                nevaarize::console::out.flush();
            }
        }
        std::string line;
        readOk = nevaarize::console::readLine(line);
        if (readOk) result = jit_try_alloc_string_copy(line.data(), line.size());
    }
    if (!result) {
        if (!readOk) {
            result = jit_try_alloc_string_copy("", 0);
            if (result) return result;
        }
        jit_raise_runtime_error("Out of memory while allocating string");
    }
    return result;
}

// --- JSON & CSV Bridges ---
struct JitAsciiTables {
    constexpr JitAsciiTables() {
        for (int c = 'a'; c <= 'z'; ++c) token[c] = true;
        for (int c = 'A'; c <= 'Z'; ++c) token[c] = true;
        for (int c = '0'; c <= '9'; ++c) token[c] = true;
        const char* extra = "!#$%&'*+-.^_`|~";
        for (const char* p = extra; *p; ++p) token[static_cast<unsigned char>(*p)] = true;
        for (int c = 0x20; c <= 0x7E; ++c) headerValue[c] = true;
        for (int c = 0x80; c <= 0xFF; ++c) headerValue[c] = true;
        headerValue[0x7F] = false;
        headerValue['\t'] = true;
        for (int c = 0; c < 256; ++c) jsonSafe[c] = c >= 0x20;
        jsonSafe['"'] = false;
        jsonSafe['\\'] = false;
    }
    uint8_t token[256] = {};
    uint8_t headerValue[256] = {};
    uint8_t jsonSafe[256] = {};
};

inline constexpr JitAsciiTables kJitAsciiTables{};

struct JitJsonOut {
    char inlineBuffer[1024];
    size_t inlineLength = 0;
    bool heapMode = false;
    std::string heap;

    [[gnu::always_inline]] void clear() {
        if (heapMode) heap.clear();
        else inlineLength = 0;
    }

    [[gnu::always_inline]] void ensureHeap() {
        if (heapMode) return;
        heap.assign(inlineBuffer, inlineLength);
        heapMode = true;
        inlineLength = 0;
    }

    [[gnu::always_inline]] void push_back(char ch) {
        if (!heapMode && inlineLength < sizeof(inlineBuffer)) {
            inlineBuffer[inlineLength++] = ch;
            return;
        }
        ensureHeap();
        heap.push_back(ch);
    }

    [[gnu::always_inline]] void append(const char* data, size_t length) {
        if (!heapMode && inlineLength + length <= sizeof(inlineBuffer)) {
            if (length > 0) nevaarize::httpCopyBytes(inlineBuffer + inlineLength, data, length);
            inlineLength += length;
            return;
        }
        ensureHeap();
        heap.append(data, length);
    }

    template <size_t N>
    [[gnu::always_inline]] JitJsonOut& operator+=(const char (&literal)[N]) {
        append(literal, N - 1);
        return *this;
    }

    [[gnu::always_inline]] JitJsonOut& operator+=(const std::string& value) {
        append(value.data(), value.size());
        return *this;
    }

    [[gnu::always_inline]] size_t size() const {
        return heapMode ? heap.size() : inlineLength;
    }

    [[gnu::always_inline]] const char* data() const {
        return heapMode ? heap.data() : inlineBuffer;
    }

    [[gnu::always_inline]] void appendQuotedRaw(const char* text, size_t length) {
        if (!heapMode && inlineLength + length + 2 <= sizeof(inlineBuffer)) {
            char* destination = inlineBuffer + inlineLength;
            destination[0] = '"';
            if (length > 0) nevaarize::httpCopyBytes(destination + 1, text, length);
            destination[length + 1] = '"';
            inlineLength += length + 2;
            return;
        }
        push_back('"');
        append(text, length);
        push_back('"');
    }
};

struct FastJitJsonOut {
    char* cursor = nullptr;
    size_t remaining = 0;
    bool overflow = false;

    void reset(char* begin, size_t capacity) {
        cursor = begin;
        remaining = capacity;
        overflow = false;
    }

    [[gnu::always_inline]] void push_back(char ch) {
        if (remaining != 0) {
            *cursor++ = ch;
            --remaining;
        } else {
            overflow = true;
        }
    }

    [[gnu::always_inline]] void append(const char* data, size_t length) {
        if (length <= remaining) {
            if (length != 0) nevaarize::httpCopyBytes(cursor, data, length);
            cursor += length;
            remaining -= length;
        } else {
            overflow = true;
            remaining = 0;
        }
    }

    template <size_t N>
    [[gnu::always_inline]] FastJitJsonOut& operator+=(const char (&literal)[N]) {
        append(literal, N - 1);
        return *this;
    }

    [[gnu::always_inline]] FastJitJsonOut& operator+=(const std::string& value) {
        append(value.data(), value.size());
        return *this;
    }
};

static void appendJsonStringViewSlow(JitJsonOut& out, const char* text, size_t length) {
    out.push_back('"');
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(hex[(c >> 4) & 0xF]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

[[gnu::always_inline]] static inline void appendJsonStringView(JitJsonOut& out, const char* text, size_t length) {
    if (!out.heapMode && out.inlineLength + length + 2 <= sizeof(out.inlineBuffer)) {
        char* destination = out.inlineBuffer + out.inlineLength;
        destination[0] = '"';
        for (size_t i = 0; i < length; ++i) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            if (!kJitAsciiTables.jsonSafe[c]) {
                appendJsonStringViewSlow(out, text, length);
                return;
            }
            destination[i + 1] = static_cast<char>(c);
        }
        destination[length + 1] = '"';
        out.inlineLength += length + 2;
        return;
    }
    appendJsonStringViewSlow(out, text, length);
}

template <typename Out>
static void appendJsonStringView(Out& out, const char* text, size_t length) {
    bool needsEscape = false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c < 0x20 || c == '"' || c == '\\') {
            needsEscape = true;
            break;
        }
    }
    if (!needsEscape) {
        out.push_back('"');
        if (length > 0) out.append(text, length);
        out.push_back('"');
        return;
    }
    out.push_back('"');
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(hex[(c >> 4) & 0xF]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

template <typename Out>
[[gnu::always_inline]] static inline void appendJsonInt(Out& out, int64_t value) {
    if (value >= 0 && value < 100) {
        if (value < 10) {
            char digit = static_cast<char>('0' + value);
            out.append(&digit, 1);
        } else {
            char digits[2] = {static_cast<char>('0' + value / 10),
                              static_cast<char>('0' + value % 10)};
            out.append(digits, 2);
        }
        return;
    }
    char buffer[24];
    char* cursor = buffer + sizeof(buffer);
    uint64_t magnitude = value < 0 ? (0ULL - static_cast<uint64_t>(value)) : static_cast<uint64_t>(value);
    do {
        *--cursor = static_cast<char>('0' + (magnitude % 10));
        magnitude /= 10;
    } while (magnitude != 0);
    if (value < 0) *--cursor = '-';
    out.append(cursor, static_cast<size_t>(buffer + sizeof(buffer) - cursor));
}

template <typename Out>
static void appendJsonFloat(Out& out, double value) {
    if (!std::isfinite(value)) {
        out += "null";
        return;
    }
    std::string numberText = nevaarize::formatDoubleGeneralDecimal(value, 17);
    if (numberText.empty()) {
        out += "null";
        return;
    }
    out += numberText;
    const size_t actualLength = numberText.size();
    bool plain = true;
    for (size_t i = 0; i < actualLength; ++i) {
        if (numberText[i] == '.' || numberText[i] == 'e' || numberText[i] == 'E') {
            plain = false;
            break;
        }
    }
    if (plain) out.append(".0", 2);
}

template <typename Out>
[[gnu::always_inline]] static bool appendJitJsonScalar(Out& out, int64_t val, int64_t type) {
    switch (type) {
        case 0:
            appendJsonInt(out, val);
            return true;
        case 2:
            out.append(val != 0 ? "true" : "false", val != 0 ? 4 : 5);
            return true;
        case 3:
            out.append("null", 4);
            return true;
        case 4: {
            const char* data = "";
            size_t length = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(val)), data, length);
            appendJsonStringView(out, data ? data : "", length);
            return true;
        }
        default:
            return false;
    }
}

[[gnu::always_inline]] static inline size_t jitJsonDepthLimit() {
    static const size_t limit = nevaarize::maxJsonDepthLimit();
    return limit;
}

struct JitJsonMapField {
    const JITMapEntry* entry;
    std::string key;
};

struct JitJsonFastField {
    const JITMapEntry* entry;
    const char* keyData;
    size_t keyLength;
};

template <typename Out>
static void appendJitJsonValue(Out& out, int64_t val, int64_t type,
                               int depth, size_t depthLimit) {
    if (depthLimit != 0 && static_cast<size_t>(depth) > depthLimit) {
        out += "null";
        return;
    }
    switch (type) {
        case 0:
            appendJsonInt(out, val);
            return;
        case 1: {
            double number = 0.0;
            std::memcpy(&number, &val, sizeof(number));
            appendJsonFloat(out, number);
            return;
        }
        case 2:
            out.append(val != 0 ? "true" : "false", val != 0 ? 4 : 5);
            return;
        case 3:
            out.append("null", 4);
            return;
        case 4: {
            const char* data = "";
            size_t length = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(val)), data, length);
            appendJsonStringView(out, data ? data : "", length);
            return;
        }
        case 5: {
            JITArray* arr = jit_array_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(val)));
            out.push_back('[');
            if (arr && arr->magic == JIT_ARRAY_MAGIC) {
                for (int64_t i = 0; i < arr->size; ++i) {
                    if (i > 0) out += ", ";
                    appendJitJsonValue(out, jit_array_load_value(arr, i),
                                       static_cast<int64_t>(jit_array_elem_type(arr, i)),
                                       depth + 1, depthLimit);
                }
            }
            out.push_back(']');
            return;
        }
        case 6: {
            JITMap* map = jit_map_from_entries_checked(reinterpret_cast<void*>(static_cast<intptr_t>(val)));
            out.push_back('{');
            if (map && map->magic == JIT_MAP_MAGIC) {
                if (map->padding != 0) {
                    const JitMapJsonInfo* info = jit_lookup_map_json_info(map->padding);
                    if (info && map->size == static_cast<int64_t>(info->count)) {
                        bool templateMatch = true;
                        for (const JitMapJsonField& field : info->fields) {
                            const JITMapEntry& entry = map->entries[field.slot];
                            if (entry.state != 1 || entry.keyType != 4 || entry.key != field.key) {
                                templateMatch = false;
                                break;
                            }
                        }
                        if (templateMatch) {
                            const char* keyData = info->keys.data();
                            const bool childTooDeep = depthLimit != 0 && static_cast<size_t>(depth + 1) > depthLimit;
                            for (uint32_t i = 0; i < info->count; ++i) {
                                const JitMapJsonField& field = info->fields[i];
                                out.append(keyData + field.keyOffset, field.keyLength);
                                if (childTooDeep) {
                                    out += "null";
                                    continue;
                                }
                                const JITMapEntry& entry = map->entries[field.slot];
                                const int64_t value = entry.value;
                                const int64_t valueType = static_cast<int64_t>(entry.valType);
                                if (!appendJitJsonScalar(out, value, valueType)) {
                                    appendJitJsonValue(out, value, valueType, depth + 1, depthLimit);
                                }
                            }
                            out.push_back('}');
                            return;
                        }
                    }
                }
                bool allStringKeys = true;
                if (map->size > 0 && map->size <= 16) {
                    JitJsonFastField fastFields[16];
                    size_t count = 0;
                    for (int64_t i = 0; i < map->capacity && count < 16; ++i) {
                        const JITMapEntry& entry = map->entries[i];
                        if (entry.state != 1) continue;
                        if (entry.keyType != 4) {
                            allStringKeys = false;
                            break;
                        }
                        const char* keyData = "";
                        size_t keyLength = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                                                keyData, keyLength);
                        fastFields[count++] = {&entry, keyData ? keyData : "", keyLength};
                    }
                    if (allStringKeys) {
                        auto lessField = [](const JitJsonFastField& a, const JitJsonFastField& b) {
                            const size_t common = a.keyLength < b.keyLength ? a.keyLength : b.keyLength;
                            for (size_t i = 0; i < common; ++i) {
                                unsigned char ca = static_cast<unsigned char>(a.keyData[i]);
                                unsigned char cb = static_cast<unsigned char>(b.keyData[i]);
                                if (ca != cb) return ca < cb;
                            }
                            return a.keyLength < b.keyLength;
                        };
                        for (size_t k = 1; k < count; ++k) {
                            JitJsonFastField field = fastFields[k];
                            size_t j = k;
                            while (j > 0 && lessField(field, fastFields[j - 1])) {
                                fastFields[j] = fastFields[j - 1];
                                --j;
                            }
                            fastFields[j] = field;
                        }
                        for (size_t i = 0; i < count; ++i) {
                            if (i > 0) out += ", ";
                            appendJsonStringView(out, fastFields[i].keyData, fastFields[i].keyLength);
                            out += ": ";
                            const int64_t value = fastFields[i].entry->value;
                            const int64_t valueType = static_cast<int64_t>(fastFields[i].entry->valType);
                            if (depthLimit != 0 && static_cast<size_t>(depth + 1) > depthLimit) {
                                out += "null";
                            } else if (!appendJitJsonScalar(out, value, valueType)) {
                                appendJitJsonValue(out, value, valueType, depth + 1, depthLimit);
                            }
                        }
                        out.push_back('}');
                        return;
                    }
                }
                auto sortFields = [&](JitJsonMapField* fields, size_t count) {
                    if (count > 1) {
                        std::sort(fields, fields + count,
                                  [](const JitJsonMapField& a, const JitJsonMapField& b) {
                                      return a.key < b.key;
                                  });
                    }
                    for (size_t i = 0; i < count; ++i) {
                        if (i > 0) out += ", ";
                        appendJsonStringView(out, fields[i].key.data(), fields[i].key.size());
                        out += ": ";
                        appendJitJsonValue(out, fields[i].entry->value,
                                           static_cast<int64_t>(fields[i].entry->valType),
                                           depth + 1, depthLimit);
                    }
                };
                auto fillField = [](JitJsonMapField& field, const JITMapEntry& entry) {
                    field.entry = &entry;
                    if (entry.keyType == 4) {
                        const char* keyData = "";
                        size_t keyLength = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                                                keyData, keyLength);
                        field.key.assign(keyData ? keyData : "", keyLength);
                    } else {
                        field.key = jit_to_value_typed(entry.key, entry.keyType).toString();
                    }
                };
                if (map->size > 0 && map->size <= 16) {
                    JitJsonMapField stackFields[16];
                    size_t count = 0;
                    for (int64_t i = 0; i < map->capacity && count < 16; ++i) {
                        const JITMapEntry& entry = map->entries[i];
                        if (entry.state != 1) continue;
                        fillField(stackFields[count++], entry);
                    }
                    sortFields(stackFields, count);
                } else {
                    std::vector<JitJsonMapField> fields;
                    fields.reserve(static_cast<size_t>(map->size > 0 ? map->size : 0));
                    for (int64_t i = 0; i < map->capacity; ++i) {
                        const JITMapEntry& entry = map->entries[i];
                        if (entry.state != 1) continue;
                        JitJsonMapField field{&entry, {}};
                        fillField(field, entry);
                        fields.push_back(std::move(field));
                    }
                    sortFields(fields.data(), fields.size());
                }
            }
            out.push_back('}');
            return;
        }
        default:
            out += "null";
            return;
    }
}

static std::string value_to_json_string(int64_t val, int64_t type) {
    std::string out;
    out.reserve(64);
    appendJitJsonValue(out, val, type, 0, jitJsonDepthLimit());
    return out;
}

extern "C" void* jit_json_stringify_typed(int64_t val, int64_t explicitType) {
    JITExecutionGuard guard;
    int64_t type = (explicitType >= 0) ? explicitType : jit_detect_type(val);
    void* result = nullptr;
    {
        std::string jsonStr = value_to_json_string(val, type);
        result = jit_try_alloc_string_copy(jsonStr.data(), jsonStr.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void* jit_json_stringify(int64_t val) {
    JITExecutionGuard guard;
    int64_t type = jit_detect_type(val);
    void* result = nullptr;
    {
        std::string jsonStr = value_to_json_string(val, type);
        result = jit_try_alloc_string_copy(jsonStr.data(), jsonStr.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_json_is_valid(void* strPtr) {
    JITExecutionGuard guard;
    std::string text = jitExtractStringValue(strPtr);
    nevaarize::stdlib::parseJSONString(text);
    return nevaarize::stdlib::lastJSONError().empty() ? 1 : 0;
}

extern "C" void* jit_json_last_error() {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string error = nevaarize::stdlib::lastJSONError();
        if (error.empty()) {
            static thread_local void* cachedEmpty = nullptr;
            if (!cachedEmpty) cachedEmpty = jit_alloc_immortal_string("");
            return cachedEmpty;
        }
        result = jit_try_alloc_string_copy(error.data(), error.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_json_stream_create() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamCreate();
}

extern "C" int64_t jit_json_stream_free(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamFree(handle);
}

extern "C" int64_t jit_json_stream_reset(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamReset(handle);
}

extern "C" int64_t jit_json_stream_feed(int64_t handle, void* chunkPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(chunkPtr, data, length);
    return nevaarize::stdlib::jsonStreamFeed(handle, std::string(data, length));
}

extern "C" int64_t jit_json_stream_finish(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamFinish(handle);
}

extern "C" int64_t jit_json_stream_status(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamStatus(handle);
}

extern "C" int64_t jit_json_stream_token_count(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamTokenCount(handle);
}

extern "C" void* jit_json_stream_error(int64_t handle) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string error = nevaarize::stdlib::jsonStreamError(handle);
        result = jit_try_alloc_string_copy(error.data(), error.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void* jit_json_stream_value(int64_t handle, int64_t* typePtr) {
    JITExecutionGuard guard;
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        nevaarize::Value value = nevaarize::stdlib::jsonStreamValue(handle);
        res = jit_value_to_result_try(value, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON stream value");
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

extern "C" void* jit_json_scan_token(void* strPtr, int64_t offset) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    JITValueResult res;
    bool failed = false;
    {
        std::string source(data, length);
        size_t start = offset < 0 ? 0 : static_cast<size_t>(offset);
        nevaarize::Value token = nevaarize::stdlib::scanJSONToken(source, start);
        res = jit_value_to_result_try(token, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON token");
    return res.ptr;
}

extern "C" void* jit_json_tokenize(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    JITValueResult res;
    bool failed = false;
    {
        std::string source(data, length);
        nevaarize::Value tokens = nevaarize::stdlib::tokenizeJSON(source);
        res = jit_value_to_result_try(tokens, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON tokens");
    return res.ptr;
}

static void jsonCopyErrorMessage(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) return;
    size_t pos = 0;
    while (source && *source && pos + 1 < capacity) {
        destination[pos++] = *source++;
    }
    destination[pos] = '\0';
}

static nevaarize::Value jsonJitValueToValue(int64_t val, int64_t explicitType,
                                             std::unordered_set<const void*>& active) {
    int64_t type = (explicitType >= 0) ? explicitType : jit_detect_type(val);
    switch (type) {
        case 0:
            return nevaarize::Value::fromInt(val);
        case 1: {
            double number = 0.0;
            std::memcpy(&number, &val, sizeof(number));
            return nevaarize::Value::fromFloat(number);
        }
        case 2:
            return nevaarize::Value::fromBool(val != 0);
        case 3:
            return nevaarize::Value::nil();
        case 4: {
            JITString* str = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(val) - offsetof(JITString, data));
            return nevaarize::Value::fromString(
                std::string(str->data, static_cast<size_t>(str->length)));
        }
        case 5: {
            JITArray* arr = jitRequireArray(reinterpret_cast<void*>(val));
            const void* identity = static_cast<const void*>(arr);
            if (!active.insert(identity).second) {
                throw std::invalid_argument("JSON Merge Patch detected a cyclic container");
            }
            std::vector<nevaarize::Value> items;
            items.reserve(static_cast<size_t>(arr->size));
            for (int64_t i = 0; i < arr->size; ++i) {
                items.push_back(jsonJitValueToValue(
                    jit_array_load_value(arr, i),
                    static_cast<int64_t>(jit_array_elem_type(arr, i)), active));
            }
            active.erase(identity);
            return nevaarize::Value::fromArray(std::move(items));
        }
        case 6: {
            JITMap* map = jitRequireMap(reinterpret_cast<void*>(val));
            const void* identity = static_cast<const void*>(map);
            if (!active.insert(identity).second) {
                throw std::invalid_argument("JSON Merge Patch detected a cyclic container");
            }
            auto mapInst = std::make_shared<nevaarize::MapInstance>();
            for (int64_t i = 0; i < map->capacity; ++i) {
                if (map->entries[i].state != 1) continue;
                nevaarize::Value key = jsonJitValueToValue(
                    map->entries[i].key, static_cast<int64_t>(map->entries[i].keyType), active);
                nevaarize::Value item = jsonJitValueToValue(
                    map->entries[i].value, static_cast<int64_t>(map->entries[i].valType), active);
                mapInst->entries[key] = item;
            }
            active.erase(identity);
            return nevaarize::Value::fromMap(std::move(mapInst));
        }
        default:
            return nevaarize::Value::nil();
    }
}

template <typename Fn>
static JITValueResult jsonBridgeValueInvoke(Fn&& fn) {
    JITValueResult result{nullptr, 3};
    bool outOfMemory = false;
    char error[160];
    error[0] = '\0';
    try {
        nevaarize::Value value = fn();
        result = jit_value_to_result_try(value, outOfMemory);
    } catch (const std::exception& e) {
        jsonCopyErrorMessage(error, sizeof(error), e.what());
    } catch (...) {
        jsonCopyErrorMessage(error, sizeof(error), "JSON runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    if (outOfMemory) jit_raise_runtime_error("Out of memory converting JSON value");
    return result;
}

extern "C" JITValueResult jit_json_pointer_get(int64_t val, int64_t explicitType,
                                                int64_t pointerVal, int64_t pointerType) {
    JITExecutionGuard guard;
    return jsonBridgeValueInvoke([&]() -> nevaarize::Value {
        std::unordered_set<const void*> active;
        nevaarize::Value document = jsonJitValueToValue(val, explicitType, active);
        active.clear();
        nevaarize::Value pointer = jsonJitValueToValue(pointerVal, pointerType, active);
        if (!pointer.isString() || !pointer.stringVal) {
            nevaarize::stdlib::clearJSONError();
            nevaarize::stdlib::setJSONError(0, "JSON pointer must be a string");
            return nevaarize::Value::nil();
        }
        return nevaarize::stdlib::jsonPointerGet(document, *pointer.stringVal);
    });
}

extern "C" JITValueResult jit_json_merge_patch(int64_t targetVal, int64_t targetType,
                                               int64_t patchVal, int64_t patchType) {
    JITExecutionGuard guard;
    return jsonBridgeValueInvoke([&]() -> nevaarize::Value {
        std::unordered_set<const void*> active;
        nevaarize::Value target = jsonJitValueToValue(targetVal, targetType, active);
        active.clear();
        nevaarize::Value patch = jsonJitValueToValue(patchVal, patchType, active);
        return nevaarize::stdlib::jsonMergePatch(target, patch);
    });
}

static inline bool sByteSearch(const char* data, size_t length, char needle) {
    for (size_t i = 0; i < length; ++i) {
        if (data[i] == needle) return true;
    }
    return false;
}

extern "C" int64_t jit_csv_write_file(const char* path, void* arrayPtr) {
    JITExecutionGuard guard;
    if (!path || !arrayPtr) return 0;
    JITArray* rows = jitRequireArray(arrayPtr);
    std::string pathStr(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        pathStr = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
    }
    std::string output;
    for (int64_t r = 0; r < rows->size; ++r) {
        void* rowPtr = reinterpret_cast<void*>(jit_array_load_value(rows, r));
        if (rowPtr) {
            JITArray* row = jit_array_from_data_checked(rowPtr);
            if (!row) continue;
            for (int64_t c = 0; c < row->size; ++c) {
                if (c > 0) output.push_back(',');
                int64_t cellVal = jit_array_load_value(row, c);
                JITString* cellStr = jit_array_elem_type(row, c) == 4
                    ? jit_string_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(cellVal)))
                    : nullptr;
                if (cellStr) {
                    bool needQuote = sByteSearch(cellStr->data, static_cast<size_t>(cellStr->length), ',') ||
                                     sByteSearch(cellStr->data, static_cast<size_t>(cellStr->length), '"') ||
                                     sByteSearch(cellStr->data, static_cast<size_t>(cellStr->length), '\n');
                    if (needQuote) output.push_back('"');
                    for (int64_t ci = 0; ci < cellStr->length; ++ci) {
                        char ch = cellStr->data[ci];
                        if (ch == '"') output += "\"\"";
                        else output.push_back(ch);
                    }
                    if (needQuote) output.push_back('"');
                }
            }
        }
        output.push_back('\n');
    }
    return nevaarize::stdio_io::writeFile(pathStr, output, false) ? 1 : 0;
}

// --- AI Module Bridges ---
static std::unordered_map<int64_t, std::shared_ptr<nevaarize::Model>> jit_ai_models;
static int64_t jit_ai_next_model_id = 1;

static double jit_get_array_num(JITArray* arr, size_t i) {
    return jit_array_num_at(arr, static_cast<int64_t>(i));
}

static void jit_set_array_float(JITArray* arr, size_t i, double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, sizeof(double));
    arr->data[i] = static_cast<int64_t>(bits);
}

static int64_t jit_ai_tensor_total(int64_t r, int64_t c) {
    if (r < 0 || c < 0) jit_raise_runtime_error("Tensor dimensions cannot be negative");
    if (r == 0) return 0;
    if (c == 0) return r;
    if (r > (1ll << 40) / c) jit_raise_runtime_error("Tensor shape overflows addressable memory");
    return r * c;
}

extern "C" void* jit_ai_zeros(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, 0.0);
    return ptr;
}

extern "C" void* jit_ai_ones(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, 1.0);
    return ptr;
}

extern "C" void* jit_ai_full(int64_t r, int64_t c, uint64_t valBits) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    double val;
    std::memcpy(&val, &valBits, sizeof(double));
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, val);
    return ptr;
}

extern "C" void* jit_ai_randn(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    static std::mt19937 gen(1337);
    std::normal_distribution<double> dist(0.0, 1.0);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, dist(gen));
    return ptr;
}

extern "C" void* jit_ai_randu(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    static std::mt19937 gen(1337);
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, dist(gen));
    return ptr;
}

struct JITAIBinaryView {
    JITArray* a = nullptr;
    JITArray* b = nullptr;
    int64_t size = 0;
};

[[noreturn]] static void jit_ai_raise_shape_mismatch(const char* opName) {
    char message[96];
    size_t pos = 0;
    auto append = [&](const char* text) {
        while (text && *text && pos + 1 < sizeof(message)) {
            message[pos++] = *text++;
        }
    };
    append("Tensor shape mismatch in ");
    append(opName ? opName : "tensor operation");
    message[pos] = '\0';
    jit_raise_runtime_error(message);
}

static JITAIBinaryView jit_ai_binary_view(void* aPtr, void* bPtr, const char* opName) {
    if (!aPtr || !bPtr) jit_raise_runtime_error("Tensor operation requires two arrays");
    JITArray* a = jitRequireArray(aPtr);
    JITArray* b = jitRequireArray(bPtr);
    if (a->size == 0 || b->size == 0) {
        if (a->size == b->size) return {a, b, 0};
        jit_ai_raise_shape_mismatch(opName);
    }
    if (a->size == b->size) return {a, b, a->size};
    if (a->size > b->size && a->size % b->size == 0) return {a, b, a->size};
    if (b->size > a->size && b->size % a->size == 0) return {a, b, b->size};
    jit_ai_raise_shape_mismatch(opName);
}

static inline double jit_ai_binary_element(JITArray* arr, int64_t index, int64_t total) {
    if (arr->size == total) return jit_get_array_num(arr, index);
    return jit_get_array_num(arr, index % arr->size);
}

extern "C" void* jit_ai_add(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Add");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_ai_binary_element(view.a, i, sz) + jit_ai_binary_element(view.b, i, sz));
    }
    return resPtr;
}

extern "C" void* jit_ai_sub(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Sub");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_ai_binary_element(view.a, i, sz) - jit_ai_binary_element(view.b, i, sz));
    }
    return resPtr;
}

extern "C" void* jit_ai_mul(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Mul");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_ai_binary_element(view.a, i, sz) * jit_ai_binary_element(view.b, i, sz));
    }
    return resPtr;
}

extern "C" void* jit_ai_div(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Div");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        double d = jit_ai_binary_element(view.b, i, sz);
        double n = jit_ai_binary_element(view.a, i, sz);
        jit_set_array_float(res, i, d != 0.0 ? (n / d) : 0.0);
    }
    return resPtr;
}

extern "C" void* jit_ai_scale(void* aPtr, uint64_t scalarBits) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    double scalar;
    std::memcpy(&scalar, &scalarBits, sizeof(double));
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(a, i) * scalar);
    }
    return resPtr;
}

extern "C" uint64_t jit_ai_sum(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = jitRequireArray(aPtr);
    double sum = 0.0;
    for (int64_t i = 0; i < a->size; ++i) sum += jit_get_array_num(a, i);
    uint64_t bits;
    std::memcpy(&bits, &sum, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_mean(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = jitRequireArray(aPtr);
    if (a->size == 0) return 0;
    double sum = 0.0;
    for (int64_t i = 0; i < a->size; ++i) sum += jit_get_array_num(a, i);
    double mean = sum / a->size;
    uint64_t bits;
    std::memcpy(&bits, &mean, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_max(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = jitRequireArray(aPtr);
    if (a->size == 0) return 0;
    double m = jit_get_array_num(a, 0);
    for (int64_t i = 1; i < a->size; ++i) m = std::max(m, jit_get_array_num(a, i));
    uint64_t bits;
    std::memcpy(&bits, &m, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_min(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = jitRequireArray(aPtr);
    if (a->size == 0) return 0;
    double m = jit_get_array_num(a, 0);
    for (int64_t i = 1; i < a->size; ++i) m = std::min(m, jit_get_array_num(a, i));
    uint64_t bits;
    std::memcpy(&bits, &m, sizeof(double));
    return bits;
}

extern "C" int64_t jit_ai_argmax(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return -1;
    JITArray* a = jitRequireArray(aPtr);
    if (a->size == 0) return -1;
    int64_t bestIdx = 0;
    double bestVal = jit_get_array_num(a, 0);
    for (int64_t i = 1; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        if (v > bestVal) {
            bestVal = v;
            bestIdx = i;
        }
    }
    return bestIdx;
}

extern "C" int64_t jit_ai_argmin(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return -1;
    JITArray* a = jitRequireArray(aPtr);
    if (a->size == 0) return -1;
    int64_t bestIdx = 0;
    double bestVal = jit_get_array_num(a, 0);
    for (int64_t i = 1; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        if (v < bestVal) {
            bestVal = v;
            bestIdx = i;
        }
    }
    return bestIdx;
}

extern "C" uint64_t jit_ai_dot(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return 0;
    JITArray* a = jitRequireArray(aPtr);
    JITArray* b = jitRequireArray(bPtr);
    int64_t sz = std::min(a->size, b->size);
    double dot = 0.0;
    for (int64_t i = 0; i < sz; ++i) {
        dot += jit_get_array_num(a, i) * jit_get_array_num(b, i);
    }
    uint64_t bits;
    std::memcpy(&bits, &dot, sizeof(double));
    return bits;
}

extern "C" void* jit_ai_matmul(void* aPtr, void* bPtr, int64_t m, int64_t k, int64_t n) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    JITArray* b = jitRequireArray(bPtr);
    if (m <= 0 || k <= 0 || n <= 0) {
        int64_t sz = std::min(a->size, b->size);
        int64_t dim = static_cast<int64_t>(std::sqrt(sz));
        if (dim * dim == sz && dim > 0) {
            m = dim; k = dim; n = dim;
        } else {
            m = 1; k = sz; n = 1;
        }
    }
    if (m <= 0 || k <= 0 || n <= 0) jit_raise_runtime_error("Tensor matmul requires positive dimensions");
    if (m > (1ll << 30) / k || k > (1ll << 30) / n || m > (1ll << 30) / n) {
        jit_raise_runtime_error("Tensor matmul dimensions exceed addressable memory");
    }
    if (a->size < m * k || b->size < k * n) {
        jit_raise_runtime_error("Tensor matmul input shape mismatch");
    }
    void* resPtr = jit_alloc_typed_array_uninit(m * n, 1);
    JITArray* res = reinterpret_cast<JITArray*>(
        static_cast<char*>(resPtr) - offsetof(JITArray, data));
    bool aPacked = a->elemType == JIT_ARRAY_PACKED_INT;
    bool bPacked = b->elemType == JIT_ARRAY_PACKED_INT;
    bool aInt = aPacked || a->elemType == 0;
    bool bInt = bPacked || b->elemType == 0;
    if (aInt && bInt) {
        constexpr int64_t kStackAcc = 128;
        int64_t stackAcc[kStackAcc];
        std::vector<int64_t> heapAcc;
        int64_t* acc = stackAcc;
        if (n > kStackAcc) {
            heapAcc.resize(static_cast<size_t>(n));
            acc = heapAcc.data();
        }
        const int32_t* a32 = reinterpret_cast<const int32_t*>(a->data);
        const int32_t* b32 = reinterpret_cast<const int32_t*>(b->data);
        if (aPacked && bPacked) {
            for (int64_t r = 0; r < m; ++r) {
                std::fill(acc, acc + n, 0);
                const int32_t* arow = a32 + r * k;
                for (int64_t p = 0; p < k; ++p) {
                    int64_t av = static_cast<int64_t>(arow[p]);
                    const int32_t* brow = b32 + p * n;
                    int64_t c = 0;
                    for (; c + 7 < n; c += 8) {
                        acc[c] += av * static_cast<int64_t>(brow[c]);
                        acc[c + 1] += av * static_cast<int64_t>(brow[c + 1]);
                        acc[c + 2] += av * static_cast<int64_t>(brow[c + 2]);
                        acc[c + 3] += av * static_cast<int64_t>(brow[c + 3]);
                        acc[c + 4] += av * static_cast<int64_t>(brow[c + 4]);
                        acc[c + 5] += av * static_cast<int64_t>(brow[c + 5]);
                        acc[c + 6] += av * static_cast<int64_t>(brow[c + 6]);
                        acc[c + 7] += av * static_cast<int64_t>(brow[c + 7]);
                    }
                    for (; c < n; ++c) acc[c] += av * static_cast<int64_t>(brow[c]);
                }
                for (int64_t c = 0; c < n; ++c) {
                    double value = static_cast<double>(acc[c]);
                    uint64_t bits = 0;
                    std::memcpy(&bits, &value, sizeof(bits));
                    res->data[r * n + c] = static_cast<int64_t>(bits);
                }
            }
            return resPtr;
        }
        for (int64_t r = 0; r < m; ++r) {
            std::fill(acc, acc + n, 0);
            for (int64_t p = 0; p < k; ++p) {
                int64_t av = aPacked ? static_cast<int64_t>(a32[r * k + p]) : a->data[r * k + p];
                if (bPacked) {
                    const int32_t* brow = b32 + p * n;
                    for (int64_t c = 0; c < n; ++c) acc[c] += av * brow[c];
                } else {
                    const int64_t* brow = b->data + p * n;
                    for (int64_t c = 0; c < n; ++c) acc[c] += av * brow[c];
                }
            }
            for (int64_t c = 0; c < n; ++c) {
                double value = static_cast<double>(acc[c]);
                uint64_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                res->data[r * n + c] = static_cast<int64_t>(bits);
            }
        }
        return resPtr;
    }
    for (int64_t r = 0; r < m; ++r) {
        for (int64_t c = 0; c < n; ++c) {
            double sum = 0.0;
            for (int64_t p = 0; p < k; ++p) {
                sum += jit_get_array_num(a, r * k + p) * jit_get_array_num(b, p * n + c);
            }
            jit_set_array_float(res, r * n + c, sum);
        }
    }
    return resPtr;
}

extern "C" void* jit_ai_transpose(void* aPtr, int64_t rows, int64_t cols) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    if (rows <= 0 || cols <= 0) {
        int64_t dim = static_cast<int64_t>(std::sqrt(a->size));
        if (dim * dim == a->size && dim > 0) {
            rows = dim; cols = dim;
        } else {
            rows = 1; cols = a->size;
        }
    }
    if (rows <= 0 || cols <= 0) jit_raise_runtime_error("Tensor transpose requires positive dimensions");
    if (rows > (1ll << 40) / cols || a->size < rows * cols) {
        jit_raise_runtime_error("Tensor transpose shape mismatch");
    }
    void* resPtr = jit_alloc_typed_array(rows * cols, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t r = 0; r < rows; ++r) {
        for (int64_t c = 0; c < cols; ++c) {
            jit_set_array_float(res, c * rows + r, jit_get_array_num(a, r * cols + c));
        }
    }
    return resPtr;
}

extern "C" void* jit_ai_relu(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, v > 0.0 ? v : 0.0);
    }
    return resPtr;
}

extern "C" void* jit_ai_sigmoid(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, 1.0 / (1.0 + std::exp(-v)));
    }
    return resPtr;
}

extern "C" void* jit_ai_tanh(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        jit_set_array_float(res, i, std::tanh(jit_get_array_num(a, i)));
    }
    return resPtr;
}

extern "C" void* jit_ai_softmax(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    if (a->size == 0) return jit_alloc_typed_array(0, 1);
    double maxVal = jit_get_array_num(a, 0);
    for (int64_t i = 1; i < a->size; ++i) maxVal = std::max(maxVal, jit_get_array_num(a, i));
    double sum = 0.0;
    void* resPtr = nullptr;
    {
        std::vector<double> exps(a->size);
        for (int64_t i = 0; i < a->size; ++i) {
            exps[i] = std::exp(jit_get_array_num(a, i) - maxVal);
            sum += exps[i];
        }
        resPtr = jit_try_alloc_typed_array(a->size, 1);
        if (resPtr) {
            JITArray* res = jit_array_from_data_checked(resPtr);
            for (int64_t i = 0; i < a->size; ++i) {
                jit_set_array_float(res, i, sum > 0.0 ? (exps[i] / sum) : 0.0);
            }
        }
    }
    if (!resPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return resPtr;
}

extern "C" int64_t jit_ai_load_model(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) return -1;
    if (!path) return -1;
    std::string pathStr = jitStringArg(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        std::string full = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
        if (nevaarize::path_util::exists(full)) {
            pathStr = full;
        }
    }
    auto model = nevaarize::Model::load(pathStr);
    if (!model) return -1;
    int64_t id = jit_ai_next_model_id++;
    jit_ai_models[id] = model;
    return id;
}

extern "C" int64_t jit_ai_save_model(int64_t modelId, const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE)) return 0;
    if (!path) return 0;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return 0;
    std::string pathStr = jitStringArg(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        pathStr = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
    }
    std::string parent = nevaarize::path_util::parentPath(pathStr);
    if (!parent.empty()) {
        nevaarize::path_util::createDirectories(parent);
    }
    return it->second->save(pathStr) ? 1 : 0;
}

extern "C" void* jit_ai_get_model_info(int64_t modelId) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(5);
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return arrPtr;
    auto& m = it->second;
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = static_cast<int64_t>(m->getInputSize());
    arr->data[1] = static_cast<int64_t>(m->getOutputSize());
    arr->data[2] = static_cast<int64_t>(m->getEpoch());
    double loss = m->getFinalLoss();
    uint64_t lossBits;
    std::memcpy(&lossBits, &loss, sizeof(double));
    arr->data[3] = static_cast<int64_t>(lossBits);
    arr->data[4] = m->isTrained() ? 1 : 0;
    return arrPtr;
}

extern "C" int64_t jit_ai_model_num_layers(int64_t modelId) {
    JITExecutionGuard guard;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return 0;
    return static_cast<int64_t>(it->second->numLayers());
}

extern "C" void* jit_ai_predict(int64_t modelId, void* inputPtr) {
    JITExecutionGuard guard;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end() || !inputPtr) return jit_alloc_typed_array(0, 1);
    JITArray* inArr = jitRequireArray(inputPtr);
    if (inArr->size == 0) return jit_alloc_typed_array(0, 1);

    if (inArr->elemType == 5 || (inArr->size > 0 && inArr->elemType == 0 && inArr->data[0] != 0)) {
        void* firstElem = reinterpret_cast<void*>(inArr->data[0]);
        JITArray* checkSub = jitRequireArray(firstElem);
        if (checkSub->magic == JIT_ARRAY_MAGIC) {
            void* batchOutPtr = nullptr;
            bool oom = false;
            {
                batchOutPtr = jit_try_alloc_typed_array(inArr->size, 5);
                if (!batchOutPtr) {
                    oom = true;
                } else {
                    JITArray* batchOut = jit_array_from_data_checked(batchOutPtr);
                    for (int64_t b = 0; b < inArr->size; ++b) {
                        void* subPtr = reinterpret_cast<void*>(jit_array_load_value(inArr, b));
                        if (!subPtr) continue;
                        JITArray* subArr = jitRequireArray(subPtr);
                        std::vector<float> sample(subArr->size);
                        for (int64_t i = 0; i < subArr->size; ++i) {
                            sample[i] = static_cast<float>(jit_get_array_num(subArr, i));
                        }
                        auto out = it->second->predict(sample);
                        void* rowOutPtr = jit_try_alloc_typed_array(out.size(), 1);
                        if (!rowOutPtr) {
                            oom = true;
                            break;
                        }
                        JITArray* rowOut = jit_array_from_data_checked(rowOutPtr);
                        for (size_t i = 0; i < out.size(); ++i) {
                            jit_set_array_float(rowOut, i, static_cast<double>(out[i]));
                        }
                        batchOut->data[b] = reinterpret_cast<int64_t>(rowOutPtr);
                    }
                }
            }
            if (oom) jit_raise_runtime_error("Out of memory while allocating array");
            return batchOutPtr;
        }
    }

    void* outArrPtr = nullptr;
    {
        std::vector<float> input(inArr->size);
        for (int64_t i = 0; i < inArr->size; ++i) {
            input[i] = static_cast<float>(jit_get_array_num(inArr, i));
        }
        auto output = it->second->predict(input);
        outArrPtr = jit_try_alloc_typed_array(output.size(), 1);
        if (outArrPtr) {
            JITArray* outArr = jit_array_from_data_checked(outArrPtr);
            for (size_t i = 0; i < output.size(); ++i) {
                jit_set_array_float(outArr, i, static_cast<double>(output[i]));
            }
        }
    }
    if (!outArrPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return outArrPtr;
}

extern "C" int64_t jit_ai_sequential(void* layersArrPtr) {
    JITExecutionGuard guard;
    if (!layersArrPtr) return -1;
    auto model = std::make_shared<nevaarize::Model>();
    JITArray* outer = jitRequireArray(layersArrPtr);
    for (int64_t i = 0; i < outer->size; ++i) {
        void* layerPtr = reinterpret_cast<void*>(jit_array_load_value(outer, i));
        if (!layerPtr) continue;
        JITArray* layerArr = jitRequireArray(layerPtr);
        if (layerArr->size == 0) continue;
        const char* typeStr = reinterpret_cast<const char*>(jit_array_load_value(layerArr, 0));
        if (!typeStr) continue;
        std::string layerType(typeStr);
        nevaarize::Layer layer;
        layer.type = nevaarize::stringToLayerType(layerType);
        if (layerType == "linear" && layerArr->size >= 3) {
            layer.inputSize = static_cast<size_t>(jit_get_array_num(layerArr, 1));
            layer.outputSize = static_cast<size_t>(jit_get_array_num(layerArr, 2));
        } else if (layerType == "leakyrelu" && layerArr->size >= 2) {
            layer.param = static_cast<float>(jit_get_array_num(layerArr, 1));
        } else if (layerType == "dropout" && layerArr->size >= 2) {
            layer.param = static_cast<float>(jit_get_array_num(layerArr, 1));
        } else if (layerType == "layernorm" && layerArr->size >= 2) {
            layer.inputSize = static_cast<size_t>(jit_get_array_num(layerArr, 1));
            layer.outputSize = layer.inputSize;
        }
        model->addLayer(layer);
    }
    model->initializeWeights();
    int64_t id = jit_ai_next_model_id++;
    jit_ai_models[id] = model;
    return id;
}

extern "C" uint64_t jit_ai_train(int64_t modelId, void* xDataPtr, void* yDataPtr, void* configPtr) {
    JITExecutionGuard guard;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end() || !xDataPtr || !yDataPtr) return 0;
    auto& model = it->second;
    JITArray* xArr = jitRequireArray(xDataPtr);
    JITArray* yArr = jitRequireArray(yDataPtr);
    JITArray* cArr = configPtr ? jitRequireArray(configPtr) : nullptr;
    std::vector<std::vector<float>> xData;
    for (int64_t i = 0; i < xArr->size; ++i) {
        void* samplePtr = reinterpret_cast<void*>(jit_array_load_value(xArr, i));
        if (samplePtr) {
            JITArray* sampleArr = jit_array_from_data_checked(samplePtr);
            if (!sampleArr) continue;
            std::vector<float> sample(sampleArr->size);
            for (int64_t j = 0; j < sampleArr->size; ++j) {
                sample[j] = static_cast<float>(jit_get_array_num(sampleArr, j));
            }
            xData.push_back(sample);
        }
    }
    std::vector<int> yData;
    for (int64_t i = 0; i < yArr->size; ++i) {
        yData.push_back(static_cast<int>(jit_get_array_num(yArr, i)));
    }
    int epochs = 100;
    float lr = 0.001f;
    std::string optimizer = "adam";
    std::string loss = "crossentropy";
    if (cArr) {
        {
            if (cArr->size >= 1) epochs = static_cast<int>(jit_get_array_num(cArr, 0));
            if (cArr->size >= 2) lr = static_cast<float>(jit_get_array_num(cArr, 1));
            if (cArr->size >= 3) {
                const char* opt = reinterpret_cast<const char*>(jit_array_load_value(cArr, 2));
                if (opt) optimizer = opt;
            }
            if (cArr->size >= 4) {
                const char* l = reinterpret_cast<const char*>(jit_array_load_value(cArr, 3));
                if (l) loss = l;
            }
        }
    }
    model->train(xData, yData, epochs, lr, optimizer, loss, true);
    double finalLoss = model->getFinalLoss();
    uint64_t lossBits;
    std::memcpy(&lossBits, &finalLoss, sizeof(double));
    return lossBits;
}

extern "C" void* jit_ai_leaky_relu(void* aPtr, uint64_t alphaBits) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    double alpha = 0.01;
    if (alphaBits != 0) std::memcpy(&alpha, &alphaBits, sizeof(double));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, v > 0.0 ? v : alpha * v);
    }
    return resPtr;
}

extern "C" void* jit_ai_gelu(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    constexpr double sqrt2pi = 0.7978845608;
    constexpr double coef = 0.044715;
    for (int64_t i = 0; i < a->size; ++i) {
        double x = jit_get_array_num(a, i);
        double x3 = x * x * x;
        double val = 0.5 * x * (1.0 + std::tanh(sqrt2pi * (x + coef * x3)));
        jit_set_array_float(res, i, val);
    }
    return resPtr;
}

extern "C" void* jit_ai_silu(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double x = jit_get_array_num(a, i);
        jit_set_array_float(res, i, x / (1.0 + std::exp(-x)));
    }
    return resPtr;
}

extern "C" uint64_t jit_ai_mse_loss(void* predPtr, void* targetPtr) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        double d = jit_get_array_num(pred, i) - jit_get_array_num(tgt, i);
        sum += d * d;
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_l1_loss(void* predPtr, void* targetPtr) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        sum += std::abs(jit_get_array_num(pred, i) - jit_get_array_num(tgt, i));
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_bce_loss(void* predPtr, void* targetPtr) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    constexpr double eps = 1e-7;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        double p = std::clamp(jit_get_array_num(pred, i), eps, 1.0 - eps);
        double t = jit_get_array_num(tgt, i);
        sum -= t * std::log(p) + (1.0 - t) * std::log(1.0 - p);
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_cross_entropy_loss(void* predPtr, void* targetPtrOrIdx) {
    JITExecutionGuard guard;
    if (!predPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    if (pred->size == 0) return 0;
    double maxVal = jit_get_array_num(pred, 0);
    for (int64_t i = 1; i < pred->size; ++i) {
        maxVal = std::max(maxVal, jit_get_array_num(pred, i));
    }
    double sum = 0.0;
    std::vector<double> softmaxed(pred->size);
    for (int64_t i = 0; i < pred->size; ++i) {
        softmaxed[i] = std::exp(jit_get_array_num(pred, i) - maxVal);
        sum += softmaxed[i];
    }
    for (int64_t i = 0; i < pred->size; ++i) {
        softmaxed[i] = (sum > 0.0) ? (softmaxed[i] / sum) : 0.0;
    }
    constexpr double eps = 1e-7;
    double loss = 0.0;
    if (targetPtrOrIdx) {
        JITArray* tgt = jit_array_from_data_checked(targetPtrOrIdx);
        if (tgt) {
            int64_t n = std::min(pred->size, tgt->size);
            for (int64_t i = 0; i < n; ++i) {
                double t = jit_get_array_num(tgt, i);
                loss -= t * std::log(std::max(softmaxed[i], eps));
            }
            uint64_t bits;
            std::memcpy(&bits, &loss, sizeof(double));
            return bits;
        }
    }
    int64_t targetIdx = reinterpret_cast<int64_t>(targetPtrOrIdx);
    if (targetIdx >= 0 && targetIdx < pred->size) {
        loss = -std::log(std::max(softmaxed[targetIdx], eps));
    }
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_huber_loss(void* predPtr, void* targetPtr, uint64_t deltaBits) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    double delta = 1.0;
    if (deltaBits != 0) std::memcpy(&delta, &deltaBits, sizeof(double));
    if (delta <= 0.0) delta = 1.0;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        double diff = std::abs(jit_get_array_num(pred, i) - jit_get_array_num(tgt, i));
        if (diff <= delta) {
            sum += 0.5 * diff * diff;
        } else {
            sum += delta * (diff - 0.5 * delta);
        }
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" void* jit_ai_layer(const char* typeStr, int64_t inSize, int64_t outSize, uint64_t paramBits) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(4);
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = reinterpret_cast<int64_t>(typeStr ? jit_alloc_string(typeStr) : jit_alloc_string("relu"));
    arr->data[1] = inSize;
    arr->data[2] = outSize;
    arr->data[3] = static_cast<int64_t>(paramBits);
    return arrPtr;
}

extern "C" void* jit_ai_linear(int64_t inSize, int64_t outSize) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(3);
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = reinterpret_cast<int64_t>(jit_alloc_string("linear"));
    arr->data[1] = inSize;
    arr->data[2] = outSize;
    return arrPtr;
}

extern "C" void* jit_ai_dropout(uint64_t paramBits) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(2);
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = reinterpret_cast<int64_t>(jit_alloc_string("dropout"));
    arr->data[1] = static_cast<int64_t>(paramBits);
    return arrPtr;
}

extern "C" void* jit_ai_layer_norm(void* xPtr, void* gammaPtr, void* betaPtr, uint64_t epsBits) {
    JITExecutionGuard guard;
    if (!xPtr) return jit_alloc_typed_array(0, 1);
    JITArray* x = jitRequireArray(xPtr);
    if (x->size == 0) return jit_alloc_typed_array(0, 1);
    JITArray* gamma = gammaPtr ? jitRequireArray(gammaPtr) : nullptr;
    JITArray* beta = betaPtr ? jitRequireArray(betaPtr) : nullptr;
    double eps = 1e-5;
    if (epsBits != 0) std::memcpy(&eps, &epsBits, sizeof(double));
    double sum = 0.0;
    for (int64_t i = 0; i < x->size; ++i) sum += jit_get_array_num(x, i);
    double mean = sum / static_cast<double>(x->size);
    double varSum = 0.0;
    for (int64_t i = 0; i < x->size; ++i) {
        double d = jit_get_array_num(x, i) - mean;
        varSum += d * d;
    }
    double var = varSum / static_cast<double>(x->size);
    double invStd = 1.0 / std::sqrt(var + eps);
    void* resPtr = jit_alloc_typed_array(x->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < x->size; ++i) {
        double g = (gamma && i < gamma->size) ? jit_get_array_num(gamma, i) : 1.0;
        double b = (beta && i < beta->size) ? jit_get_array_num(beta, i) : 0.0;
        double val = g * (jit_get_array_num(x, i) - mean) * invStd + b;
        jit_set_array_float(res, i, val);
    }
    return resPtr;
}

extern "C" void* jit_ai_one_hot(int64_t idx, int64_t numClasses) {
    JITExecutionGuard guard;
    if (numClasses <= 0) return jit_alloc_typed_array(0, 1);
    void* resPtr = jit_alloc_typed_array(numClasses, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < numClasses; ++i) {
        jit_set_array_float(res, i, (i == idx) ? 1.0 : 0.0);
    }
    return resPtr;
}

extern "C" int64_t jit_ai_shape(void* arrPtr) {
    JITExecutionGuard guard;
    if (!arrPtr) return 0;
    JITArray* arr = jitRequireArray(arrPtr);
    if (arr->magic != JIT_ARRAY_MAGIC) return 0;
    return arr->size;
}

extern "C" void* jit_ai_flatten(void* arrPtr) {
    JITExecutionGuard guard;
    if (!arrPtr) return jit_alloc_typed_array(0, 1);
    JITArray* rootArr = jitRequireArray(arrPtr);
    void* resPtr = nullptr;
    {
        std::vector<double> flattened;
        std::function<void(void*)> recurse = [&](void* ptr) {
            if (!ptr) return;
            JITArray* arr = (ptr == arrPtr) ? rootArr : jit_array_from_data_checked(ptr);
            if (!arr) return;
            if (arr->elemType == 5) {
                for (int64_t i = 0; i < arr->size; ++i) {
                    recurse(reinterpret_cast<void*>(jit_array_load_value(arr, i)));
                }
            } else {
                for (int64_t i = 0; i < arr->size; ++i) {
                    flattened.push_back(jit_get_array_num(arr, i));
                }
            }
        };
        recurse(arrPtr);
        resPtr = jit_try_alloc_typed_array(flattened.size(), 1);
        if (resPtr) {
            JITArray* res = jit_array_from_data_checked(resPtr);
            for (size_t i = 0; i < flattened.size(); ++i) {
                jit_set_array_float(res, i, flattened[i]);
            }
        }
    }
    if (!resPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return resPtr;
}

extern "C" int64_t jit_ai_sample_token(void* logitsPtr, uint64_t tempBits) {
    JITExecutionGuard guard;
    if (!logitsPtr) return 0;
    JITArray* arr = jitRequireArray(logitsPtr);
    if (arr->size == 0) return 0;
    double temp = 1.0;
    if (tempBits != 0) std::memcpy(&temp, &tempBits, sizeof(double));
    if (temp < 1e-6) temp = 1e-6;
    double maxVal = jit_get_array_num(arr, 0) / temp;
    for (int64_t i = 1; i < arr->size; ++i) {
        maxVal = std::max(maxVal, jit_get_array_num(arr, i) / temp);
    }
    std::vector<double> probs(arr->size);
    double sum = 0.0;
    for (int64_t i = 0; i < arr->size; ++i) {
        probs[i] = std::exp((jit_get_array_num(arr, i) / temp) - maxVal);
        sum += probs[i];
    }
    for (int64_t i = 0; i < arr->size; ++i) {
        probs[i] = sum > 0.0 ? (probs[i] / sum) : 0.0;
    }
    static std::mt19937 gen(nevaarize::randomSeed());
    std::uniform_real_distribution<double> dis(0.0, 1.0);
    double r = dis(gen);
    double cum = 0.0;
    for (int64_t i = 0; i < arr->size; ++i) {
        cum += probs[i];
        if (r <= cum) return i;
    }
    return arr->size - 1;
}

extern "C" void* jit_ai_embedding(void* tablePtr, int64_t tokenIdx, int64_t embedDim) {
    JITExecutionGuard guard;
    if (!tablePtr || embedDim <= 0) return jit_alloc_typed_array(0, 1);
    JITArray* table = jitRequireArray(tablePtr);
    if (tokenIdx < 0 || embedDim > table->size ||
        tokenIdx > (table->size - embedDim) / embedDim) {
        return jit_alloc_typed_array(0, 1);
    }
    int64_t offset = tokenIdx * embedDim;
    void* resPtr = jit_alloc_typed_array(embedDim, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < embedDim; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(table, offset + i));
    }
    return resPtr;
}

extern "C" void* jit_ai_top_k(void* logitsPtr, int64_t k) {
    JITExecutionGuard guard;
    if (!logitsPtr || k <= 0) return jit_alloc_typed_array(0, 0);
    JITArray* arr = jitRequireArray(logitsPtr);
    if (k > arr->size) k = arr->size;
    void* resPtr = nullptr;
    {
        std::vector<int64_t> indices(arr->size);
        std::iota(indices.begin(), indices.end(), 0);
        std::partial_sort(indices.begin(), indices.begin() + k, indices.end(),
            [&arr](int64_t a, int64_t b) {
                return jit_get_array_num(arr, a) > jit_get_array_num(arr, b);
            });
        resPtr = jit_try_alloc_typed_array(k, 0);
        if (resPtr) {
            JITArray* res = jit_array_from_data_checked(resPtr);
            for (int64_t i = 0; i < k; ++i) {
                res->data[i] = indices[i];
            }
        }
    }
    if (!resPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return resPtr;
}

extern "C" void* jit_ai_xavier_init(int64_t fanIn, int64_t fanOut) {
    JITExecutionGuard guard;
    if (fanIn <= 0 || fanOut <= 0) return jit_alloc_typed_array(0, 1);
    if (fanIn > (1ll << 40) / fanOut) jit_raise_runtime_error("Tensor shape overflows addressable memory");
    int64_t sz = fanIn * fanOut;
    double stddev = std::sqrt(2.0 / static_cast<double>(fanIn + fanOut));
    static std::mt19937 gen(nevaarize::randomSeed());
    std::normal_distribution<double> dis(0.0, stddev);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, dis(gen));
    }
    return resPtr;
}

extern "C" void* jit_ai_he_init(int64_t fanIn, int64_t fanOut) {
    JITExecutionGuard guard;
    if (fanIn <= 0 || fanOut <= 0) return jit_alloc_typed_array(0, 1);
    if (fanIn > (1ll << 40) / fanOut) jit_raise_runtime_error("Tensor shape overflows addressable memory");
    int64_t sz = fanIn * fanOut;
    double stddev = std::sqrt(2.0 / static_cast<double>(fanIn));
    static std::mt19937 gen(nevaarize::randomSeed());
    std::normal_distribution<double> dis(0.0, stddev);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, dis(gen));
    }
    return resPtr;
}

extern "C" void* jit_ai_sgd_update(void* wPtr, void* gPtr, uint64_t lrBits) {
    JITExecutionGuard guard;
    if (!wPtr || !gPtr) return jit_alloc_typed_array(0, 1);
    JITArray* w = jitRequireArray(wPtr);
    JITArray* g = jitRequireArray(gPtr);
    int64_t n = std::min(w->size, g->size);
    double lr = 0.001;
    if (lrBits != 0) std::memcpy(&lr, &lrBits, sizeof(double));
    void* resPtr = jit_alloc_typed_array(n, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < n; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(w, i) - lr * jit_get_array_num(g, i));
    }
    return resPtr;
}

extern "C" void* jit_ai_adam_update(void* wPtr, void* gPtr, void* mPtr, void* vPtr,
                                    uint64_t lrBits, uint64_t b1Bits, uint64_t b2Bits,
                                    int64_t t, uint64_t epsBits) {
    JITExecutionGuard guard;
    if (!wPtr || !gPtr || !mPtr || !vPtr) return jit_alloc_typed_array(0, 5);
    JITArray* w = jitRequireArray(wPtr);
    JITArray* g = jitRequireArray(gPtr);
    JITArray* m = jitRequireArray(mPtr);
    JITArray* v = jitRequireArray(vPtr);
    int64_t n = std::min({w->size, g->size, m->size, v->size});
    double lr = 0.001, beta1 = 0.9, beta2 = 0.999, eps = 1e-8;
    if (lrBits != 0) std::memcpy(&lr, &lrBits, sizeof(double));
    if (b1Bits != 0) std::memcpy(&beta1, &b1Bits, sizeof(double));
    if (b2Bits != 0) std::memcpy(&beta2, &b2Bits, sizeof(double));
    if (epsBits != 0) std::memcpy(&eps, &epsBits, sizeof(double));
    if (t < 1) t = 1;
    double beta1_t = std::pow(beta1, static_cast<double>(t));
    double beta2_t = std::pow(beta2, static_cast<double>(t));

    void* newWPtr = jit_alloc_typed_array(n, 1);
    void* newMPtr = jit_alloc_typed_array(n, 1);
    void* newVPtr = jit_alloc_typed_array(n, 1);
    JITArray* newW = jit_array_from_data_checked(newWPtr);
    JITArray* newM = jit_array_from_data_checked(newMPtr);
    JITArray* newV = jit_array_from_data_checked(newVPtr);

    for (int64_t i = 0; i < n; ++i) {
        double grad = jit_get_array_num(g, i);
        double mVal = beta1 * jit_get_array_num(m, i) + (1.0 - beta1) * grad;
        double vVal = beta2 * jit_get_array_num(v, i) + (1.0 - beta2) * grad * grad;
        double mHat = mVal / (1.0 - beta1_t);
        double vHat = vVal / (1.0 - beta2_t);
        double wVal = jit_get_array_num(w, i) - lr * mHat / (std::sqrt(vHat) + eps);
        jit_set_array_float(newM, i, mVal);
        jit_set_array_float(newV, i, vVal);
        jit_set_array_float(newW, i, wVal);
    }
    void* resPtr = jit_alloc_typed_array(3, 5);
    JITArray* res = jit_array_from_data_checked(resPtr);
    res->data[0] = reinterpret_cast<int64_t>(newWPtr);
    res->data[1] = reinterpret_cast<int64_t>(newMPtr);
    res->data[2] = reinterpret_cast<int64_t>(newVPtr);
    return resPtr;
}

extern "C" void* jit_ai_clip_grad_norm(void* gPtr, uint64_t maxNormBits) {
    JITExecutionGuard guard;
    if (!gPtr) return jit_alloc_typed_array(0, 1);
    JITArray* g = jitRequireArray(gPtr);
    double maxNorm = 1.0;
    if (maxNormBits != 0) std::memcpy(&maxNorm, &maxNormBits, sizeof(double));
    double sum = 0.0;
    for (int64_t i = 0; i < g->size; ++i) {
        double v = jit_get_array_num(g, i);
        sum += v * v;
    }
    double norm = std::sqrt(sum);
    double scale = (norm > maxNorm && norm > 0.0) ? (maxNorm / norm) : 1.0;
    void* resPtr = jit_alloc_typed_array(g->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < g->size; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(g, i) * scale);
    }
    return resPtr;
}

// --- HTTP Module Bridges ---
static std::mutex g_httpRegistryMutex;
static int64_t g_nextHttpServerId = 1;
static int64_t g_defaultHttpServerId = 0;
static std::unordered_map<int64_t, std::shared_ptr<nevaarize::HTTPServer>> g_httpServers;
std::atomic<bool> g_httpRegistryUsed{false};

static std::mutex g_jitFunctionMaskMutex;
static std::unordered_map<uint64_t, uint8_t> g_jitFunctionRequestMasks;

void jit_register_function_request_mask(uint64_t address, uint8_t mask) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    g_jitFunctionRequestMasks[address] = mask;
}

bool jit_lookup_function_request_mask(uint64_t address, uint8_t& mask) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    auto it = g_jitFunctionRequestMasks.find(address);
    if (it == g_jitFunctionRequestMasks.end()) return false;
    mask = it->second;
    return true;
}

static std::unordered_map<uint64_t, std::string> g_jitFunctionConstantReturns;

void jit_register_function_constant_return(uint64_t address, const std::string& value) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    g_jitFunctionConstantReturns[address] = value;
}

bool jit_lookup_function_constant_return(uint64_t address, std::string& value) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    auto it = g_jitFunctionConstantReturns.find(address);
    if (it == g_jitFunctionConstantReturns.end()) return false;
    value = it->second;
    return true;
}

NEVAARIZE_HOT_CODE void jit_shutdown_http_servers() {
    if (!g_httpRegistryUsed.load(std::memory_order_acquire)) return;
    std::vector<std::shared_ptr<nevaarize::HTTPServer>> toStop;
    {
        std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
        for (auto& [id, srv] : g_httpServers) {
            toStop.push_back(srv);
        }
        g_httpServers.clear();
        g_defaultHttpServerId = 0;
        g_httpRegistryUsed.store(false, std::memory_order_release);
    }
    for (auto& srv : toStop) {
        if (srv) srv->stop();
    }
}

static std::shared_ptr<nevaarize::HTTPServer> getOrCreateDefaultHTTPServer(int portIfCreate = 8080) {
    g_httpRegistryUsed.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
    if (g_defaultHttpServerId != 0) {
        auto it = g_httpServers.find(g_defaultHttpServerId);
        if (it != g_httpServers.end()) return it->second;
    }
    auto srv = std::make_shared<nevaarize::HTTPServer>(portIfCreate);
    int64_t id = g_nextHttpServerId++;
    g_httpServers.emplace(id, srv);
    g_defaultHttpServerId = id;
    return srv;
}

static std::shared_ptr<nevaarize::HTTPServer> lookupHTTPServer(int64_t serverId) {
    std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
    auto it = g_httpServers.find(serverId);
    return it != g_httpServers.end() ? it->second : nullptr;
}

static void jit_fail_runtime(const char* message) {
    jit_raise_runtime_error(message ? message : "Runtime error");
}

constexpr char jitAsciiLowerChar(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}



[[gnu::always_inline]] static inline uint8_t jitHttpTokenChar(unsigned char ch) {
    return kJitAsciiTables.token[ch];
}

[[gnu::always_inline]] static inline bool jitHttpHeaderNameValid(std::string_view name) {
    const size_t length = name.size();
    if (length == 0) return false;
    const unsigned char* data = reinterpret_cast<const unsigned char*>(name.data());
    size_t i = 0;
    for (; i + 4 <= length; i += 4) {
        if (!(jitHttpTokenChar(data[i]) & jitHttpTokenChar(data[i + 1]) &
              jitHttpTokenChar(data[i + 2]) & jitHttpTokenChar(data[i + 3]))) return false;
    }
    for (; i < length; ++i) {
        if (!jitHttpTokenChar(data[i])) return false;
    }
    return true;
}

[[gnu::always_inline]] static inline bool jitHttpHeaderValueValid(std::string_view value) {
    const unsigned char* data = reinterpret_cast<const unsigned char*>(value.data());
    const size_t length = value.size();
    size_t i = 0;
    for (; i + 4 <= length; i += 4) {
        if (!(kJitAsciiTables.headerValue[data[i]] &
              kJitAsciiTables.headerValue[data[i + 1]] &
              kJitAsciiTables.headerValue[data[i + 2]] &
              kJitAsciiTables.headerValue[data[i + 3]])) return false;
    }
    for (; i < length; ++i) {
        if (!kJitAsciiTables.headerValue[data[i]]) return false;
    }
    return true;
}

static std::string jitHttpJsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    const char* hex = "0123456789abcdef";
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[(ch >> 4) & 0xF]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

static uint32_t jitHttpHashBytes(const char* data, size_t length) {
    return jitHashBytes32(data, length);
}

static uint32_t jitHttpStringHash(const JITString* s) {
    uint32_t cached = __atomic_load_n(const_cast<uint32_t*>(&s->padding), __ATOMIC_RELAXED);
    if (cached == 0) {
        cached = jitHttpHashBytes(s->data, static_cast<size_t>(s->length));
        __atomic_store_n(const_cast<uint32_t*>(&s->padding), cached, __ATOMIC_RELAXED);
    }
    return cached;
}

struct JitHttpKeyCache {
    struct CachedHeaderName {
        void* key;
        uint32_t hash;
        const char* name;
        size_t length;
    };

    static constexpr size_t RESPONSE_MAP_CAPACITY = 4;
    static constexpr size_t RESPONSE_MAP_BYTES =
        sizeof(JITMap) + (RESPONSE_MAP_CAPACITY - 1) * sizeof(JITMapEntry);
    alignas(8) unsigned char responseTemplate[RESPONSE_MAP_BYTES];

    void* method;
    void* path;
    void* body;
    void* headers;
    void* query;
    void* params;
    void* responseMarker;
    void* status;
    void* contentTypeKey;
    void* emptyString;
    void* methodGet;
    void* methodPost;
    void* methodPut;
    void* methodDelete;
    void* methodPatch;
    void* methodHead;
    uint32_t methodKeyHash;
    uint32_t pathKeyHash;
    uint32_t bodyKeyHash;
    uint32_t headersKeyHash;
    uint32_t queryKeyHash;
    uint32_t paramsKeyHash;
    uint32_t responseMarkerKeyHash;
    uint32_t statusKeyHash;
    uint32_t contentTypeKeyHash;
    uint32_t responseMarkerSlot;
    uint32_t statusSlot;
    uint32_t headersSlot;
    uint32_t bodySlot;
    CachedHeaderName commonHeaders[12];
    size_t commonHeaderCount;

    void initKey(void*& slot, uint32_t& hashSlot, const char* text) {
        slot = jit_alloc_immortal_string(text);
        const JITString* s = reinterpret_cast<const JITString*>(
            static_cast<const char*>(slot) - offsetof(JITString, data));
        hashSlot = jitHttpStringHash(s);
    }

    void addHeader(const char* text, size_t length) {
        commonHeaders[commonHeaderCount].name = text;
        commonHeaders[commonHeaderCount].length = length;
        initKey(commonHeaders[commonHeaderCount].key,
                commonHeaders[commonHeaderCount].hash, text);
        commonHeaderCount++;
    }

    JitHttpKeyCache() {
        initKey(method, methodKeyHash, "method");
        initKey(path, pathKeyHash, "path");
        initKey(body, bodyKeyHash, "body");
        initKey(headers, headersKeyHash, "headers");
        initKey(query, queryKeyHash, "query");
        initKey(params, paramsKeyHash, "params");
        initKey(responseMarker, responseMarkerKeyHash, "__nva_http_response");
        initKey(status, statusKeyHash, "status");
        initKey(contentTypeKey, contentTypeKeyHash, "Content-Type");
        uint8_t occupied[4] = {};
        auto reserveSlot = [&](uint32_t hash) {
            uint32_t slot = hash & 3u;
            while (occupied[slot]) slot = (slot + 1u) & 3u;
            occupied[slot] = 1;
            return slot;
        };
        responseMarkerSlot = reserveSlot(responseMarkerKeyHash);
        statusSlot = reserveSlot(statusKeyHash);
        headersSlot = reserveSlot(headersKeyHash);
        bodySlot = reserveSlot(bodyKeyHash);
        emptyString = jit_alloc_immortal_string("");
        methodGet = jit_alloc_immortal_string("GET");
        methodPost = jit_alloc_immortal_string("POST");
        methodPut = jit_alloc_immortal_string("PUT");
        methodDelete = jit_alloc_immortal_string("DELETE");
        methodPatch = jit_alloc_immortal_string("PATCH");
        methodHead = jit_alloc_immortal_string("HEAD");
        commonHeaderCount = 0;
        addHeader("host", 4);
        addHeader("content-type", 12);
        addHeader("content-length", 14);
        addHeader("connection", 10);
        addHeader("accept", 6);
        addHeader("user-agent", 10);
        addHeader("accept-encoding", 15);
        addHeader("content-encoding", 16);
        addHeader("authorization", 13);
        addHeader("cookie", 6);
        addHeader("origin", 6);
        addHeader("referer", 7);
        std::memset(responseTemplate, 0, sizeof(responseTemplate));
        JITMap* templ = reinterpret_cast<JITMap*>(responseTemplate);
        templ->magic = JIT_MAP_MAGIC;
        templ->padding = JIT_MAP_IMMUTABLE_FLAG | JIT_MAP_REF_FLAG;
        templ->capacity = static_cast<int64_t>(RESPONSE_MAP_CAPACITY);
        templ->size = 4;
        JITMapEntry* entries = reinterpret_cast<JITMapEntry*>(
            responseTemplate + offsetof(JITMap, entries));
        auto setEntry = [&](uint32_t slot, void* key, int64_t value, int8_t valueType) {
            JITMapEntry& entry = entries[slot];
            entry.key = reinterpret_cast<int64_t>(key);
            entry.value = value;
            entry.state = 1;
            entry.keyType = 4;
            entry.valType = valueType;
        };
        setEntry(responseMarkerSlot, responseMarker, 1, 0);
        setEntry(statusSlot, status, 200, 0);
        setEntry(headersSlot, headers, 0, 6);
        setEntry(bodySlot, body, 0, 3);
    }
};

static thread_local JitHttpKeyCache g_jitHttpKeys;

[[gnu::always_inline]] static inline void* jitHttpAllocStringRaw(const char* data, size_t length, uint32_t* hashOut = nullptr) {
    size_t totalBytes = offsetof(JITString, data) + length + 1;
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_fail_runtime("Out of memory while allocating HTTP request string");
    JITString* str = reinterpret_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->capacity = static_cast<int64_t>(length);
    str->length = static_cast<int64_t>(length);
    if (length > 0) nevaarize::httpCopyBytes(str->data, data, length);
    str->data[length] = '\0';
    if (hashOut) {
        *hashOut = jitHttpHashBytes(str->data, length);
        str->padding = *hashOut;
    } else {
        str->padding = 0;
    }
    return static_cast<void*>(str->data);
}

[[gnu::always_inline]] static inline void* jitHttpAllocMapRaw(int64_t expectedEntries, bool zeroPayload = true) {
    uint64_t desired = static_cast<uint64_t>(expectedEntries <= 1 ? 1 : expectedEntries);
    int64_t cap = desired <= 1 ? 1 : static_cast<int64_t>(1ULL << (64 - __builtin_clzll(desired - 1)));
    size_t totalBytes = sizeof(JITMap) + static_cast<size_t>(cap - 1) * sizeof(JITMapEntry);
    void* mem = zeroPayload ? jitGC.allocateDeferred(totalBytes)
                            : jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_fail_runtime("Out of memory while allocating HTTP request map");
    JITMap* map = reinterpret_cast<JITMap*>(mem);
    map->magic = JIT_MAP_MAGIC;
    map->padding = 0;
    map->capacity = cap;
    map->size = 0;
    return static_cast<void*>(map->entries);
}

static inline bool jitHttpKeyEquals(int64_t a, int64_t b) {
    if (a == b) return true;
    const JITString* sa = reinterpret_cast<const JITString*>(
        static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(a))) - offsetof(JITString, data));
    const JITString* sb = reinterpret_cast<const JITString*>(
        static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(b))) - offsetof(JITString, data));
    if (sa->length != sb->length) return false;
    return std::memcmp(sa->data, sb->data, static_cast<size_t>(sa->length)) == 0;
}

static void* jitHttpMapInsertStringKeyRaw(void* entriesPtr, int64_t key, uint32_t keyHash,
                                          int64_t value, int64_t valueType) {
    JITMap* map = reinterpret_cast<JITMap*>(
        static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    if (map->size >= map->capacity) {
        return jit_map_set_typed(entriesPtr, key, value, 4, valueType);
    }
    const int64_t capacity = map->capacity;
    const int64_t start = static_cast<int64_t>(keyHash) & (capacity - 1);
    int64_t index = start;
    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 && map->entries[index].keyType == 4 &&
            jitHttpKeyEquals(map->entries[index].key, key)) {
            map->entries[index].value = value;
            map->entries[index].valType = static_cast<int8_t>(valueType);
            return entriesPtr;
        }
        index = (index + 1) & (capacity - 1);
        if (index == start) {
            return jit_map_set_typed(entriesPtr, key, value, 4, valueType);
        }
    }
    map->entries[index].key = key;
    map->entries[index].value = value;
    map->entries[index].state = 1;
    map->entries[index].keyType = 4;
    map->entries[index].valType = static_cast<int8_t>(valueType);
    map->size++;
    return entriesPtr;
}

static void* jitHttpMapSetStringKey(void* map, const char* key, int64_t value, int64_t valueType) {
    return jit_map_set_typed(map, reinterpret_cast<int64_t>(jit_alloc_string(key)),
                             value, 4, valueType);
}

static bool jitHttpLookupMapString(JITMap* map, const char* wanted,
                                   int64_t& value, int64_t& type) {
    if (!map || map->magic != JIT_MAP_MAGIC || !wanted) return false;
    const size_t wantedLen = std::strlen(wanted);
    for (int64_t i = 0; i < map->capacity; ++i) {
        const JITMapEntry& entry = map->entries[i];
        if (entry.state != 1 || entry.keyType != 4) continue;
        const char* keyData = nullptr;
        size_t keyLen = 0;
        jitExtractString(reinterpret_cast<void*>(entry.key), keyData, keyLen);
        if (keyLen == wantedLen && keyData && std::memcmp(keyData, wanted, keyLen) == 0) {
            value = entry.value;
            type = entry.valType;
            return true;
        }
    }
    return false;
}

static std::string jitHttpExtractString(int64_t value) {
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(reinterpret_cast<void*>(static_cast<intptr_t>(value)), data, length);
    return std::string(data ? data : "", length);
}

static void* jitHttpBuildRequestMap(const nevaarize::HTTPRequest& req, uint8_t fieldMask) {
    JITExecutionGuard guard;
    const JitHttpKeyCache& keys = g_jitHttpKeys;
    if (fieldMask == 4) {
        void* entries = jitHttpAllocMapRaw(1, false);
        JITMap* map = reinterpret_cast<JITMap*>(
            static_cast<char*>(entries) - offsetof(JITMap, entries));
        void* bodyValue = req.body.empty()
            ? keys.emptyString
            : jitHttpAllocStringRaw(req.body.data(), req.body.size());
        JITMapEntry& entry = map->entries[0];
        entry.key = reinterpret_cast<int64_t>(keys.body);
        entry.value = reinterpret_cast<int64_t>(bodyValue);
        entry.state = 1;
        entry.keyType = 4;
        entry.valType = 4;
        map->size = 1;
        return entries;
    }
    int64_t entryCount = 0;
    for (uint8_t bits = fieldMask; bits != 0; bits &= static_cast<uint8_t>(bits - 1)) ++entryCount;
    void* reqMap = jitHttpAllocMapRaw(entryCount);
    if (fieldMask & 1) {
        void* methodValue = keys.emptyString;
        if (req.method == "GET") methodValue = keys.methodGet;
        else if (req.method == "POST") methodValue = keys.methodPost;
        else if (req.method == "PUT") methodValue = keys.methodPut;
        else if (req.method == "DELETE") methodValue = keys.methodDelete;
        else if (req.method == "PATCH") methodValue = keys.methodPatch;
        else if (req.method == "HEAD") methodValue = keys.methodHead;
        if (methodValue == keys.emptyString && !req.method.empty()) {
            methodValue = jitHttpAllocStringRaw(req.method.data(), req.method.size());
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.method),
                                              keys.methodKeyHash,
                                              reinterpret_cast<int64_t>(methodValue), 4);
    }
    if (fieldMask & 2) {
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.path),
                                              keys.pathKeyHash,
                                              reinterpret_cast<int64_t>(jitHttpAllocStringRaw(req.path.data(), req.path.size())), 4);
    }
    if (fieldMask & 4) {
        void* bodyValue = req.body.empty()
            ? keys.emptyString
            : jitHttpAllocStringRaw(req.body.data(), req.body.size());
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.body),
                                              keys.bodyKeyHash,
                                              reinterpret_cast<int64_t>(bodyValue), 4);
    }
    if (fieldMask & 8) {
        void* headersMap = jitHttpAllocMapRaw(static_cast<int64_t>(req.headers.size()));
        for (const auto& [name, value] : req.headers) {
            void* keyPtr = nullptr;
            uint32_t keyHash = 0;
            for (size_t i = 0; i < keys.commonHeaderCount; ++i) {
                const auto& cached = keys.commonHeaders[i];
                if (cached.length == name.size() &&
                    std::memcmp(cached.name, name.data(), cached.length) == 0) {
                    keyPtr = cached.key;
                    keyHash = cached.hash;
                    break;
                }
            }
            if (!keyPtr) {
                keyPtr = jitHttpAllocStringRaw(name.data(), name.size(), &keyHash);
            }
            void* valuePtr = value.empty()
                ? keys.emptyString
                : jitHttpAllocStringRaw(value.data(), value.size());
            headersMap = jitHttpMapInsertStringKeyRaw(headersMap, reinterpret_cast<int64_t>(keyPtr),
                                                      keyHash,
                                                      reinterpret_cast<int64_t>(valuePtr), 4);
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.headers),
                                              keys.headersKeyHash,
                                              reinterpret_cast<int64_t>(headersMap), 6);
    }
    if (fieldMask & 16) {
        void* queryMap = jitHttpAllocMapRaw(static_cast<int64_t>(req.query.size()));
        for (const auto& [name, value] : req.query) {
            uint32_t keyHash = 0;
            void* keyPtr = jitHttpAllocStringRaw(name.data(), name.size(), &keyHash);
            void* valuePtr = value.empty()
                ? keys.emptyString
                : jitHttpAllocStringRaw(value.data(), value.size());
            queryMap = jitHttpMapInsertStringKeyRaw(queryMap, reinterpret_cast<int64_t>(keyPtr),
                                                    keyHash,
                                                    reinterpret_cast<int64_t>(valuePtr), 4);
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.query),
                                              keys.queryKeyHash,
                                              reinterpret_cast<int64_t>(queryMap), 6);
    }
    if (fieldMask & 32) {
        void* paramsMap = jitHttpAllocMapRaw(static_cast<int64_t>(req.params.size()));
        for (const auto& [name, value] : req.params) {
            uint32_t keyHash = 0;
            void* keyPtr = jitHttpAllocStringRaw(name.data(), name.size(), &keyHash);
            void* valuePtr = value.empty()
                ? keys.emptyString
                : jitHttpAllocStringRaw(value.data(), value.size());
            paramsMap = jitHttpMapInsertStringKeyRaw(paramsMap, reinterpret_cast<int64_t>(keyPtr),
                                                     keyHash,
                                                     reinterpret_cast<int64_t>(valuePtr), 4);
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.params),
                                              keys.paramsKeyHash,
                                              reinterpret_cast<int64_t>(paramsMap), 6);
    }
    return reqMap;
}

template <typename Out>
[[gnu::always_inline]] static inline bool trySerializeTemplateScalarMap(
    Out& out, int64_t value, size_t depthLimit) {
    if (value == 0) return false;
    JITMap* map = reinterpret_cast<JITMap*>(
        static_cast<char*>(reinterpret_cast<void*>(static_cast<intptr_t>(value))) -
        offsetof(JITMap, entries));
    if (map->magic != JIT_MAP_MAGIC || map->padding == 0) return false;
    const JitMapJsonInfo* info = jit_lookup_map_json_info(map->padding);
    if (!info || map->size != static_cast<int64_t>(info->count)) return false;
    const char* keyData = info->keys.data();
    const bool childTooDeep = depthLimit != 0 && depthLimit < 2;
    out.push_back('{');
    for (uint32_t i = 0; i < info->count; ++i) {
        const JitMapJsonField& field = info->fields[i];
        const JITMapEntry& entry = map->entries[field.slot];
        if (entry.state != 1 || entry.keyType != 4 || entry.key != field.key) return false;
        out.append(keyData + field.keyOffset, field.keyLength);
        if (childTooDeep) {
            out.append("null", 4);
            continue;
        }
        const int64_t entryValue = entry.value;
        switch (entry.valType) {
            case 0:
                appendJsonInt(out, entryValue);
                break;
            case 1: {
                double number = 0.0;
                std::memcpy(&number, &entryValue, sizeof(number));
                appendJsonFloat(out, number);
                break;
            }
            case 2:
                out.append(entryValue != 0 ? "true" : "false", entryValue != 0 ? 4 : 5);
                break;
            case 3:
                out.append("null", 4);
                break;
            case 4: {
                const char* data = "";
                size_t length = 0;
                jit_extract_string_view(
                    reinterpret_cast<void*>(static_cast<intptr_t>(entryValue)), data, length);
                appendJsonStringView(out, data ? data : "", length);
                break;
            }
            default:
                return false;
        }
    }
    out.push_back('}');
    return true;
}

static bool jitHttpApplyResponseEnvelope(const JITExceptionValue& ret,
                                         nevaarize::HTTPResponse& res) {
    if (ret.type != 6 || ret.val == 0) return false;
    JITMap* map = jit_map_from_entries_checked(reinterpret_cast<void*>(ret.val));
    if (!map || map->magic != JIT_MAP_MAGIC) return false;
    const JitHttpKeyCache& keys = g_jitHttpKeys;

    int64_t marker = 0;
    int64_t markerType = 0;
    int64_t status = 200;
    int64_t statusType = 0;
    int64_t headersVal = 0;
    int64_t headersType = 0;
    int64_t bodyVal = 0;
    int64_t bodyType = 3;
    bool haveMarker = false;
    bool haveStatus = false;
    bool haveHeaders = false;
    bool haveBody = false;
    const int64_t markerKey = reinterpret_cast<int64_t>(keys.responseMarker);
    const int64_t statusKey = reinterpret_cast<int64_t>(keys.status);
    const int64_t headersKey = reinterpret_cast<int64_t>(keys.headers);
    const int64_t bodyKey = reinterpret_cast<int64_t>(keys.body);
    if ((map->padding & JIT_MAP_IMMUTABLE_FLAG) != 0) {
        marker = 1;
        markerType = 0;
        status = map->entries[keys.statusSlot].value;
        statusType = 0;
        headersVal = map->entries[keys.headersSlot].value;
        headersType = 6;
        bodyVal = map->entries[keys.bodySlot].value;
        bodyType = map->entries[keys.bodySlot].valType;
        haveMarker = haveStatus = haveHeaders = haveBody = true;
        if (status < 100 || status > 599) {
            throw std::runtime_error("http.Response status must be an integer in 100..599");
        }
    } else {
        if (map->capacity == 4) {
            const JITMapEntry& markerEntry = map->entries[keys.responseMarkerSlot];
            const JITMapEntry& statusEntry = map->entries[keys.statusSlot];
            const JITMapEntry& headersEntry = map->entries[keys.headersSlot];
            const JITMapEntry& bodyEntry = map->entries[keys.bodySlot];
            if (markerEntry.state == 1 && markerEntry.key == markerKey &&
                statusEntry.state == 1 && statusEntry.key == statusKey &&
                headersEntry.state == 1 && headersEntry.key == headersKey &&
                bodyEntry.state == 1 && bodyEntry.key == bodyKey) {
                marker = markerEntry.value;
                markerType = markerEntry.valType;
                status = statusEntry.value;
                statusType = statusEntry.valType;
                headersVal = headersEntry.value;
                headersType = headersEntry.valType;
                bodyVal = bodyEntry.value;
                bodyType = bodyEntry.valType;
                haveMarker = haveStatus = haveHeaders = haveBody = true;
            }
        }
        if (!haveMarker) for (int64_t i = 0; i < map->capacity; ++i) {
            const JITMapEntry& entry = map->entries[i];
            if (entry.state != 1) continue;
            if (entry.key == markerKey) {
                marker = entry.value;
                markerType = entry.valType;
                haveMarker = true;
            } else if (entry.key == statusKey) {
                status = entry.value;
                statusType = entry.valType;
                haveStatus = true;
            } else if (entry.key == headersKey) {
                headersVal = entry.value;
                headersType = entry.valType;
                haveHeaders = true;
            } else if (entry.key == bodyKey) {
                bodyVal = entry.value;
                bodyType = entry.valType;
                haveBody = true;
            }
        }
        if (!haveMarker) {
            if (!jitHttpLookupMapString(map, "__nva_http_response", marker, markerType)) return false;
        }
        if (markerType != 0 || marker != 1) return false;
        if (!haveStatus) {
            if (!jitHttpLookupMapString(map, "status", status, statusType)) {
                throw std::runtime_error("http.Response status must be an integer in 100..599");
            }
        }
        if (statusType != 0 || status < 100 || status > 599) {
            throw std::runtime_error("http.Response status must be an integer in 100..599");
        }
        if (!haveHeaders) {
            haveHeaders = jitHttpLookupMapString(map, "headers", headersVal, headersType);
        }
        if (!haveBody) {
            haveBody = jitHttpLookupMapString(map, "body", bodyVal, bodyType);
        }
    }

    bool contentTypeSet = false;
    if (haveHeaders && headersType != 3 && headersVal != 0) {
        if (headersType != 6) {
            throw std::runtime_error("http.Response headers must be a map of strings");
        }
        JITMap* headersMap = jit_map_from_entries_checked(reinterpret_cast<void*>(headersVal));
        if (!headersMap || headersMap->magic != JIT_MAP_MAGIC) {
            throw std::runtime_error("http.Response headers map is invalid");
        }
        bool trustedHeaders = false;
        const JitMapJsonInfo* headerInfo = nullptr;
        if (headersMap->padding != 0) {
            headerInfo = jit_lookup_map_json_info(headersMap->padding);
            if (headerInfo && headerInfo->allConstantStringHeaders &&
                headersMap->size == static_cast<int64_t>(headerInfo->count)) {
                bool matches = true;
                for (const JitMapJsonField& field : headerInfo->fields) {
                    const JITMapEntry& entry = headersMap->entries[field.slot];
                    if (entry.state != 1 || entry.keyType != 4 || entry.key != field.key ||
                        entry.valType != 4 || entry.value != field.constantValue) {
                        matches = false;
                        break;
                    }
                }
                trustedHeaders = matches;
            }
        }
        if (trustedHeaders) {
            if (headerInfo->count == 1) {
                const JitMapJsonField& matched = headerInfo->fields[0];
                const JITString* nameStr = reinterpret_cast<const JITString*>(
                    static_cast<const char*>(reinterpret_cast<const void*>(
                        static_cast<intptr_t>(matched.key))) - offsetof(JITString, data));
                const JITString* valueStr = reinterpret_cast<const JITString*>(
                    static_cast<const char*>(reinterpret_cast<const void*>(
                        static_cast<intptr_t>(matched.constantValue))) - offsetof(JITString, data));
                std::string_view name(nameStr->data, static_cast<size_t>(nameStr->length));
                std::string_view value(valueStr->data, static_cast<size_t>(valueStr->length));
                bool isContentType = matched.key == reinterpret_cast<int64_t>(keys.contentTypeKey);
                if (!isContentType && name.size() == 12) {
                    static constexpr char kContentType[] = "content-type";
                    isContentType = true;
                    for (size_t j = 0; j < 12; ++j) {
                        if (jitAsciiLowerChar(name[j]) != kContentType[j]) {
                            isContentType = false;
                            break;
                        }
                    }
                }
                res.headers.setSingleUnchecked(name, value);
                if (isContentType) contentTypeSet = true;
            } else {
                for (int64_t i = 0; i < headersMap->capacity; ++i) {
                    const JITMapEntry& entry = headersMap->entries[i];
                    if (entry.state != 1) continue;
                    const JitMapJsonField* matched = nullptr;
                    for (const JitMapJsonField& field : headerInfo->fields) {
                        if (field.slot == static_cast<uint32_t>(i)) {
                            matched = &field;
                            break;
                        }
                    }
                    if (!matched) continue;
                    const JITString* nameStr = reinterpret_cast<const JITString*>(
                        static_cast<const char*>(reinterpret_cast<const void*>(
                            static_cast<intptr_t>(matched->key))) - offsetof(JITString, data));
                    const JITString* valueStr = reinterpret_cast<const JITString*>(
                        static_cast<const char*>(reinterpret_cast<const void*>(
                            static_cast<intptr_t>(matched->constantValue))) - offsetof(JITString, data));
                    std::string_view name(nameStr->data, static_cast<size_t>(nameStr->length));
                    std::string_view value(valueStr->data, static_cast<size_t>(valueStr->length));
                    bool isContentType = entry.key == reinterpret_cast<int64_t>(keys.contentTypeKey);
                    if (!isContentType && name.size() == 12) {
                        static constexpr char kContentType[] = "content-type";
                        isContentType = true;
                        for (size_t j = 0; j < 12; ++j) {
                            if (jitAsciiLowerChar(name[j]) != kContentType[j]) {
                                isContentType = false;
                                break;
                            }
                        }
                    }
                    res.headers.setUnchecked(name, value);
                    if (isContentType) contentTypeSet = true;
                }
            }
        } else {
            for (int64_t i = 0; i < headersMap->capacity; ++i) {
                const JITMapEntry& entry = headersMap->entries[i];
                if (entry.state != 1) continue;
                if (entry.keyType != 4 || entry.valType != 4) {
                    throw std::runtime_error("http.Response header names and values must be strings");
                }
                const char* nameData = "";
                size_t nameLength = 0;
                jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                                        nameData, nameLength);
                const char* valueData = "";
                size_t valueLength = 0;
                jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.value)),
                                        valueData, valueLength);
                std::string_view name(nameData ? nameData : "", nameLength);
                std::string_view value(valueData ? valueData : "", valueLength);
                if (!jitHttpHeaderNameValid(name) || !jitHttpHeaderValueValid(value)) {
                    throw std::runtime_error("http.Response contains an invalid header");
                }
                bool isContentType = entry.key == reinterpret_cast<int64_t>(keys.contentTypeKey);
                if (!isContentType && name.size() == 12) {
                    static constexpr char kContentType[] = "content-type";
                    isContentType = true;
                    for (size_t j = 0; j < 12; ++j) {
                        if (jitAsciiLowerChar(name[j]) != kContentType[j]) {
                            isContentType = false;
                            break;
                        }
                    }
                }
                res.headers.setUnchecked(name, value);
                if (isContentType) contentTypeSet = true;
            }
        }
    }

    if (haveBody && bodyType == 4) {
        const char* data = "";
        size_t length = 0;
        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(bodyVal)), data, length);
        res.body.assign(data ? data : "", length);
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "text/plain");
    } else if (haveBody && bodyType == 3) {
        res.body = "null";
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "application/json");
    } else if (haveBody) {
        thread_local char fastJsonBuffer[512];
        FastJitJsonOut fastOut;
        fastOut.reset(fastJsonBuffer, sizeof(fastJsonBuffer));
        const size_t depthLimit = jitJsonDepthLimit();
        if (bodyType != 6 || !trySerializeTemplateScalarMap(fastOut, bodyVal, depthLimit)) {
            fastOut.reset(fastJsonBuffer, sizeof(fastJsonBuffer));
            appendJitJsonValue(fastOut, bodyVal, bodyType, 0, depthLimit);
        }
        if (!fastOut.overflow) {
            res.body.assign(fastJsonBuffer, static_cast<size_t>(fastOut.cursor - fastJsonBuffer));
        } else {
            thread_local JitJsonOut jsonOut;
            jsonOut.clear();
            appendJitJsonValue(jsonOut, bodyVal, bodyType, 0, depthLimit);
            res.body.assign(jsonOut.data(), jsonOut.size());
        }
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "application/json");
    } else {
        res.body.clear();
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "text/plain");
    }
    if (status != 200) res.setStatus(static_cast<int>(status));
    return true;
}

static nevaarize::HTTPHandler makeNevaarizeHTTPHandler(int64_t handlerVal, int64_t handlerType) {
    auto makeStaticHandler = [](std::string staticBody) -> nevaarize::HTTPHandler {
        return [staticBody = std::move(staticBody)](const nevaarize::HTTPRequest&) -> nevaarize::HTTPResponse {
            nevaarize::HTTPResponse res;
            if (!staticBody.empty() && (staticBody[0] == '{' || staticBody[0] == '[')) {
                res.setJSON(staticBody);
            } else {
                res.setText(staticBody);
            }
            return res;
        };
    };
    if (handlerType == 4 && handlerVal != 0) {
        JITString* s = jit_string_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(handlerVal)));
        std::string staticBody = s ? std::string(s->data, static_cast<size_t>(s->length)) : std::string();
        return makeStaticHandler(std::move(staticBody));
    }

    if (handlerType == 8 && handlerVal != 0) {
        std::string constantBody;
        if (jit_lookup_function_constant_return(static_cast<uint64_t>(handlerVal), constantBody)) {
            return makeStaticHandler(std::move(constantBody));
        }
        auto fn = reinterpret_cast<JITCompiledFunc>(handlerVal);
        uint8_t requestFieldMask = 0x3F;
        jit_lookup_function_request_mask(static_cast<uint64_t>(handlerVal), requestFieldMask);
        return [fn, requestFieldMask](const nevaarize::HTTPRequest& req) -> nevaarize::HTTPResponse {
            AsyncWorkerGCScope workerGc;
            int64_t prevCallDepth = jit_call_depth;
            jit_call_depth = 0;
            void* prevExFrame = current_exception_frame;
            current_exception_frame = nullptr;

            nevaarize::HTTPResponse res;
            jmp_buf env;
            current_async_task_env = &env;
            if (setjmp(env) == 0) {
                try {
                    void* reqMap = nullptr;
                    int64_t requestArgType = 3;
                    if (requestFieldMask != 0) {
                        reqMap = jitHttpBuildRequestMap(req, requestFieldMask);
                        requestArgType = 6;
                    }
                    int64_t argsBuf[2] = {reinterpret_cast<int64_t>(reqMap), requestArgType};
                    JITExceptionValue ret = fn(argsBuf, 1);
                    bool envelopeHandled = false;
                    if (ret.type == 6 && ret.val != 0) {
                        envelopeHandled = jitHttpApplyResponseEnvelope(ret, res);
                    }
                    if (envelopeHandled) {
                        // Response envelope already populated status, headers, and body.
                    } else if (ret.type == 6 && ret.val != 0) {
                        thread_local JitJsonOut mapJsonOut;
                        mapJsonOut.clear();
                        appendJitJsonValue(mapJsonOut, ret.val, 6, 0, jitJsonDepthLimit());
                        res.body.assign(mapJsonOut.data(), mapJsonOut.size());
                        res.headers.setUnchecked("Content-Type", "application/json");
                    } else if (ret.type == 4 && ret.val != 0) {
                        const char* bodyData = "";
                        size_t bodyLength = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(ret.val)),
                                                bodyData, bodyLength);
                        bool jsonBody = bodyLength > 0 && (bodyData[0] == '{' || bodyData[0] == '[');
                        res.body.assign(bodyData ? bodyData : "", bodyLength);
                        res.headers.setUnchecked("Content-Type", jsonBody ? "application/json" : "text/plain");
                    } else if (ret.type == 0) {
                        if (ret.val == -2026) {
                            res.statusCode = -1;
                            return res;
                        }
                        res.setText(nevaarize::formatDecimal(ret.val));
                    } else if (ret.type == 1) {
                        double d = 0.0;
                        std::memcpy(&d, &ret.val, sizeof(double));
                        res.setText(nevaarize::stdio_io::formatDoubleDefault(d));
                    } else if (ret.type == 2) {
                        res.setText(ret.val ? "true" : "false");
                    }
                } catch (const std::exception& e) {
                    res = nevaarize::HTTPResponse{};
                    res.setStatus(500);
                    res.setJSON("{\"error\":\"" + jitHttpJsonEscape(e.what() ? e.what() : "Internal Server Error") + "\"}");
                } catch (...) {
                    res = nevaarize::HTTPResponse{};
                    res.setStatus(500);
                    res.setJSON("{\"error\":\"Internal Server Error\"}");
                }
            } else {
                res = nevaarize::HTTPResponse{};
                res.setStatus(500);
                std::string message = "Handler threw runtime exception";
                if (current_exception_type == 4 && current_exception_val != 0) {
                    message = jitHttpExtractString(current_exception_val);
                }
                res.setJSON("{\"error\":\"" + jitHttpJsonEscape(message) + "\"}");
            }

            current_async_task_env = nullptr;
            current_exception_frame = prevExFrame;
            jit_call_depth = prevCallDepth;
            return res;
        };
    }

    jit_fail_runtime("HTTP route handler must be a compiled function or response string");
    return nullptr;
}

static void jitHttpCopyError(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) return;
    size_t pos = 0;
    while (source && *source && pos + 1 < capacity) destination[pos++] = *source++;
    destination[pos] = '\0';
}

extern "C" int64_t jit_http_server_create(int64_t port) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    if (port < 0 || port > 65535) {
        jit_fail_runtime("HTTP server port out of valid range (0..65535)");
    }
    auto srv = std::make_shared<nevaarize::HTTPServer>(static_cast<int>(port));
    std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
    int64_t id = g_nextHttpServerId++;
    g_httpRegistryUsed.store(true, std::memory_order_release);
    g_httpServers.emplace(id, std::move(srv));
    return id;
}

extern "C" int64_t jit_http_unix_server(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    std::string unixPath = jitStringArg(path);
    if (unixPath.empty() || unixPath.size() >= 107 || unixPath.find('\0') != std::string::npos) {
        jit_fail_runtime("Invalid HTTP Unix socket path");
    }
    try {
        auto srv = std::make_shared<nevaarize::HTTPServer>(unixPath);
        std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
        int64_t id = g_nextHttpServerId++;
        g_httpRegistryUsed.store(true, std::memory_order_release);
        g_httpServers.emplace(id, std::move(srv));
        return id;
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    }
}

extern "C" int64_t jit_http_use(int64_t serverId, int64_t handlerVal, int64_t handlerType) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) jit_fail_runtime("Invalid HTTP server handle passed to http.Use");
    auto handler = makeNevaarizeHTTPHandler(handlerVal, handlerType);
    srv->use(std::move(handler));
    return 1;
}

static bool tryExtractStaticBody(int64_t handlerVal, int64_t handlerType, std::string& body) {
    if (handlerType == 4 && handlerVal != 0) {
        JITString* s = jit_string_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(handlerVal)));
        if (!s) return false;
        body = std::string(s->data, static_cast<size_t>(s->length));
        return true;
    }
    if (handlerType == 8 && handlerVal != 0) {
        return jit_lookup_function_constant_return(static_cast<uint64_t>(handlerVal), body);
    }
    return false;
}

extern "C" int64_t jit_http_server_route(int64_t serverId, const char* method, const char* path,
                                         int64_t handlerVal, int64_t handlerType) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Route");
    }
    if (!method || !path) {
        jit_fail_runtime("http.Route requires non-null method and path strings");
    }
    std::string staticBody;
    if (tryExtractStaticBody(handlerVal, handlerType, staticBody)) {
        srv->registerStaticRoute(jitStringArg(method), jitStringArg(path), staticBody);
        return 1;
    }
    uint8_t requestFieldMask = 0x3F;
    if (handlerType == 8 && handlerVal != 0) {
        jit_lookup_function_request_mask(static_cast<uint64_t>(handlerVal), requestFieldMask);
    } else if (handlerType == 4) {
        requestFieldMask = 0;
    }
    auto handler = makeNevaarizeHTTPHandler(handlerVal, handlerType);
    srv->registerRoute(jitStringArg(method), jitStringArg(path), std::move(handler), requestFieldMask);
    return 1;
}

extern "C" int64_t jit_http_server_listen(int64_t serverId) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Listen");
    }
    char error[160];
    error[0] = '\0';
    try {
        srv->run();
    } catch (const std::exception& e) {
        jitHttpCopyError(error, sizeof(error), e.what());
    } catch (...) {
        jitHttpCopyError(error, sizeof(error), "HTTP server listen failed");
    }
    if (error[0]) {
        srv.reset();
        jit_fail_runtime(error);
    }
    return 1;
}

extern "C" int64_t jit_http_server_listen_async(int64_t serverId) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.ListenAsync");
    }
    char error[160];
    error[0] = '\0';
    int64_t resultPort = 0;
    try {
        srv->startAsync();
        resultPort = static_cast<int64_t>(srv->port());
    } catch (const std::exception& e) {
        jitHttpCopyError(error, sizeof(error), e.what());
    } catch (...) {
        jitHttpCopyError(error, sizeof(error), "HTTP server listen failed");
    }
    if (error[0]) {
        srv.reset();
        jit_fail_runtime(error);
    }
    return resultPort;
}

extern "C" int64_t jit_http_server_port(int64_t serverId) {
    JITExecutionGuard guard;
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Port");
    }
    return static_cast<int64_t>(srv->port());
}

extern "C" int64_t jit_http_server_stop(int64_t serverId) {
    JITExecutionGuard guard;
    std::shared_ptr<nevaarize::HTTPServer> srv;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
        auto it = g_httpServers.find(serverId);
        if (it != g_httpServers.end()) {
            srv = it->second;
            g_httpServers.erase(it);
            if (g_defaultHttpServerId == serverId) {
                g_defaultHttpServerId = 0;
            }
            found = true;
        }
    }
    if (!found) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Stop");
    }
    if (srv) srv->stop();
    return 1;
}

extern "C" void* jit_http_server_stats(int64_t serverId) {
    JITExecutionGuard guard;
    nevaarize::HTTPStats snapshot;
    {
        auto srv = lookupHTTPServer(serverId);
        if (!srv) {
            jit_fail_runtime("Invalid HTTP server handle passed to http.Stats");
        }
        snapshot = srv->stats();
    }
    void* map = jit_alloc_map(25);
    map = jitHttpMapSetStringKey(map, "accepted", snapshot.accepted, 0);
    map = jitHttpMapSetStringKey(map, "active", snapshot.active, 0);
    map = jitHttpMapSetStringKey(map, "completed", snapshot.completed, 0);
    map = jitHttpMapSetStringKey(map, "rejected", snapshot.rejected, 0);
    map = jitHttpMapSetStringKey(map, "parseErrors", snapshot.parseErrors, 0);
    map = jitHttpMapSetStringKey(map, "handlerErrors", snapshot.handlerErrors, 0);
    map = jitHttpMapSetStringKey(map, "bytesIn", snapshot.bytesIn, 0);
    map = jitHttpMapSetStringKey(map, "bytesOut", snapshot.bytesOut, 0);
    map = jitHttpMapSetStringKey(map, "maxConnections", snapshot.maxConnections, 0);
    map = jitHttpMapSetStringKey(map, "maxHeaderBytes", snapshot.maxHeaderBytes, 0);
    map = jitHttpMapSetStringKey(map, "maxBodyBytes", snapshot.maxBodyBytes, 0);
    map = jitHttpMapSetStringKey(map, "maxResponseBytes", snapshot.maxResponseBytes, 0);
    map = jitHttpMapSetStringKey(map, "activeBodyBytes", snapshot.activeBodyBytes, 0);
    map = jitHttpMapSetStringKey(map, "activeBodyBudget", snapshot.activeBodyBudget, 0);
    map = jitHttpMapSetStringKey(map, "workers", snapshot.workers, 0);
    map = jitHttpMapSetStringKey(map, "readTimeoutMs", snapshot.readTimeoutMs, 0);
    map = jitHttpMapSetStringKey(map, "writeTimeoutMs", snapshot.writeTimeoutMs, 0);
    map = jitHttpMapSetStringKey(map, "memoryBudgetBytes", snapshot.memoryBudgetBytes, 0);
    map = jitHttpMapSetStringKey(map, "bufferMaxBytes", snapshot.bufferMaxBytes, 0);
    map = jitHttpMapSetStringKey(map, "bufferMaxTotalBytes", snapshot.bufferMaxTotalBytes, 0);
    map = jitHttpMapSetStringKey(map, "asyncQueueLimit", snapshot.asyncQueueLimit, 0);
    map = jitHttpMapSetStringKey(map, "maxHandles", snapshot.maxHandles, 0);
    map = jitHttpMapSetStringKey(map, "smartLimits", snapshot.smartLimits, 0);
    map = jitHttpMapSetStringKey(map, "budgetSource", snapshot.budgetSource, 0);
    map = jitHttpMapSetStringKey(map, "staleBudget", snapshot.staleBudget, 0);
    return map;
}

extern "C" void* jit_http_response(int64_t status, void* headersPtr,
                                   int64_t bodyVal, int64_t bodyType) {
    JITExecutionGuard guard;
    void* headersMap = headersPtr;
    if (headersMap) {
        JITMap* map = jit_map_from_entries_checked(headersMap);
        if (!map || map->magic != JIT_MAP_MAGIC) {
            jit_fail_runtime("http.Response headers must be a map");
        }
    } else {
        headersMap = jitHttpAllocMapRaw(0);
    }
    const JitHttpKeyCache& cache = g_jitHttpKeys;
    void* entries = jitHttpAllocMapRaw(4, false);
    JITMap* map = reinterpret_cast<JITMap*>(
        static_cast<char*>(entries) - offsetof(JITMap, entries));
    std::memcpy(map, cache.responseTemplate, JitHttpKeyCache::RESPONSE_MAP_BYTES);
    map->entries[cache.statusSlot].value = status;
    map->entries[cache.headersSlot].value = reinterpret_cast<int64_t>(headersMap);
    JITMapEntry& bodyEntry = map->entries[cache.bodySlot];
    bodyEntry.value = bodyVal;
    bodyEntry.valType = static_cast<int8_t>(bodyType);
    return entries;
}

extern "C" int64_t jit_http_route(const char* method, const char* path,
                                  int64_t handlerVal, int64_t handlerType) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    if (!method || !path) {
        jit_fail_runtime("http.route requires non-null method and path strings");
    }
    auto srv = getOrCreateDefaultHTTPServer(8080);
    std::string staticBody;
    if (tryExtractStaticBody(handlerVal, handlerType, staticBody)) {
        srv->registerStaticRoute(jitStringArg(method), jitStringArg(path), staticBody);
        return 1;
    }
    uint8_t requestFieldMask = 0x3F;
    if (handlerType == 8 && handlerVal != 0) {
        jit_lookup_function_request_mask(static_cast<uint64_t>(handlerVal), requestFieldMask);
    } else if (handlerType == 4) {
        requestFieldMask = 0;
    }
    auto handler = makeNevaarizeHTTPHandler(handlerVal, handlerType);
    srv->registerRoute(jitStringArg(method), jitStringArg(path), std::move(handler), requestFieldMask);
    return 1;
}

extern "C" int64_t jit_http_serve(int64_t port) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    if (port < 0 || port > 65535) {
        jit_fail_runtime("HTTP server port out of valid range (0..65535)");
    }
    auto srv = getOrCreateDefaultHTTPServer(static_cast<int>(port));
    srv->setPort(static_cast<int>(port));
    char error[160];
    error[0] = '\0';
    try {
        srv->run();
    } catch (const std::exception& e) {
        jitHttpCopyError(error, sizeof(error), e.what());
    } catch (...) {
        jitHttpCopyError(error, sizeof(error), "HTTP server listen failed");
    }
    if (error[0]) {
        srv.reset();
        jit_fail_runtime(error);
    }
    return 1;
}

extern "C" void* jit_http_parse(const char* jsonStr) {
    JITExecutionGuard guard;
    if (!jsonStr) return jit_alloc_map(0);
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        std::string text = jitStringArg(jsonStr);
        auto result = nevaarize::stdlib::parseJSONString(text);
        res = jit_value_to_result_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting HTTP request");
    return res.ptr;
}

extern "C" void* jit_http_stringify(void* mapPtr) {
    JITExecutionGuard guard;
    return jit_json_stringify(reinterpret_cast<int64_t>(mapPtr));
}

static void* jitHttpMapSetKeyTry(void* map, const char* key, int64_t value,
                                   int64_t valueType, bool& failed) {
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!keyPtr) {
        failed = true;
        return map;
    }
    return jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr), value, 4, valueType);
}

static void* jitHttpMapSetStringTry(void* map, const char* key, const std::string& value,
                                    bool& failed) {
    void* valuePtr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!valuePtr) {
        failed = true;
        return map;
    }
    return jitHttpMapSetKeyTry(map, key, reinterpret_cast<int64_t>(valuePtr), 4, failed);
}

static void* jitHttpClientResponseMapTry(const nevaarize::stdlib::HTTPClientResponse& response,
                                         bool& failed) {
    void* map = jit_try_alloc_map(5);
    if (!map) {
        failed = true;
        return nullptr;
    }
    map = jitHttpMapSetKeyTry(map, "status", response.statusCode, 0, failed);
    if (failed) return map;
    std::string statusText = response.statusText.empty()
        ? std::string(response.statusCode > 0 ? "" : "Error")
        : response.statusText;
    map = jitHttpMapSetStringTry(map, "statusText", statusText, failed);
    if (failed) return map;
    map = jitHttpMapSetStringTry(map, "body", response.body, failed);
    if (failed) return map;
    map = jitHttpMapSetStringTry(map, "error", response.error, failed);
    if (failed) return map;
    void* headersMap = jit_try_alloc_map(static_cast<int64_t>(response.headers.size()));
    if (!headersMap) {
        failed = true;
        return map;
    }
    for (const auto& [name, value] : response.headers) {
        headersMap = jitHttpMapSetStringTry(headersMap, name.c_str(), value, failed);
        if (failed) return map;
    }
    map = jitHttpMapSetKeyTry(map, "headers", reinterpret_cast<int64_t>(headersMap), 6, failed);
    return map;
}

extern "C" void* jit_http_request(void* methodPtr, void* urlPtr, void* headersPtr,
                                  void* bodyPtr, int64_t timeoutMs) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        void* result = nullptr;
        bool failed = false;
        {
            nevaarize::stdlib::HTTPClientResponse denied;
            denied.error = "Network capability denied";
            result = jitHttpClientResponseMapTry(denied, failed);
        }
        if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
        return result;
    }
    JITMap* headersMap = nullptr;
    if (headersPtr) {
        headersMap = jit_map_from_entries_checked(headersPtr);
        if (!headersMap || headersMap->magic != JIT_MAP_MAGIC) {
            jit_fail_runtime("http.Request headers must be a map of strings");
        }
        for (int64_t i = 0; i < headersMap->capacity; ++i) {
            const JITMapEntry& entry = headersMap->entries[i];
            if (entry.state != 1) continue;
            if (entry.keyType != 4 || entry.valType != 4) {
                jit_fail_runtime("http.Request header names and values must be strings");
            }
        }
    }
    void* result = nullptr;
    bool failed = false;
    {
        std::string method = methodPtr ? jitStringArg(static_cast<const char*>(methodPtr)) : "GET";
        std::string url = urlPtr ? jitStringArg(static_cast<const char*>(urlPtr)) : "";
        std::string body = bodyPtr ? jitStringArg(static_cast<const char*>(bodyPtr)) : "";
        std::unordered_map<std::string, std::string> headers;
        if (headersMap) {
            for (int64_t i = 0; i < headersMap->capacity; ++i) {
                const JITMapEntry& entry = headersMap->entries[i];
                if (entry.state != 1) continue;
                headers[jitHttpExtractString(entry.key)] = jitHttpExtractString(entry.value);
            }
        }
        auto response = nevaarize::stdlib::httpClientRequest(method, url, headers, body, timeoutMs);
        result = jitHttpClientResponseMapTry(response, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
    return result;
}

extern "C" void* jit_http_get(void* urlPtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::string url = urlPtr ? jitStringArg(static_cast<const char*>(urlPtr)) : "";
        std::unordered_map<std::string, std::string> headers;
        auto response = nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)
            ? nevaarize::stdlib::httpClientRequest("GET", url, headers, "", 0)
            : nevaarize::stdlib::HTTPClientResponse{};
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
            response.error = "Network capability denied";
        }
        result = jitHttpClientResponseMapTry(response, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
    return result;
}

extern "C" void* jit_http_post(void* urlPtr, void* bodyPtr, void* contentTypePtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::string url = urlPtr ? jitStringArg(static_cast<const char*>(urlPtr)) : "";
        std::string body = bodyPtr ? jitStringArg(static_cast<const char*>(bodyPtr)) : "";
        std::string contentType = contentTypePtr ? jitStringArg(static_cast<const char*>(contentTypePtr)) : "application/json";
        std::unordered_map<std::string, std::string> headers;
        if (!contentType.empty()) headers["Content-Type"] = contentType;
        auto response = nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)
            ? nevaarize::stdlib::httpClientRequest("POST", url, headers, body, 0)
            : nevaarize::stdlib::HTTPClientResponse{};
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
            response.error = "Network capability denied";
        }
        result = jitHttpClientResponseMapTry(response, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
    return result;
}
