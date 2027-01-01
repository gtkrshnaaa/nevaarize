#include "jit_internal.hpp"
#include "string.hpp"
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

extern "C" JITArrayGetResult jit_string_index_get(void* strPtr, int64_t index) {
    if (strPtr && index < 0) {
        JITString* str = jitRequireString(strPtr, "string index requires string receiver");
        if (str) index += str->length;
    }
    return {reinterpret_cast<int64_t>(jit_string_char_at(strPtr, index)), static_cast<int64_t>(nevaarize::ValueType::STRING)};
}

extern "C" JITArrayGetResult jit_slice_value(void* container, int64_t containerType,
                                             int64_t start, int64_t hasStart,
                                             int64_t end, int64_t hasEnd) {
    JITExecutionGuard guard;
    if (!container) return {0, containerType};
    if (containerType == static_cast<int64_t>(nevaarize::ValueType::STRING)) {
        JITString* str = jitRequireString(container, "Slice requires string or array");
        if (!str) return {reinterpret_cast<int64_t>(jit_alloc_string_n("", 0)), 4};
        int64_t len = str->length;
        int64_t st = hasStart ? start : 0;
        int64_t en = hasEnd ? end : len;
        if (st < 0) st += len;
        if (en < 0) en += len;
        if (st < 0) st = 0;
        if (en > len) en = len;
        if (en <= st) return {reinterpret_cast<int64_t>(jit_alloc_string_n("", 0)), 4};
        return {reinterpret_cast<int64_t>(jit_alloc_string_n(str->data + st, static_cast<int64_t>(en - st))), 4};
    }
    if (containerType == 5) {
        JITArray* arr = jit_array_from_data(container);
        if (!arr) return {reinterpret_cast<int64_t>(jit_alloc_empty_array()), 5};
        int64_t len = arr->size;
        int64_t st = hasStart ? start : 0;
        int64_t en = hasEnd ? end : len;
        if (st < 0) st += len;
        if (en < 0) en += len;
        if (st < 0) st = 0;
        if (en > len) en = len;
        void* out = jit_alloc_empty_array();
        if (en > st) {
            nevaarize::RootHandle arrRoot(jitGC, arr);
            nevaarize::RootHandle outRoot(jitGC, out);
            for (int64_t i = st; i < en; ++i) {
                arr = static_cast<JITArray*>(arrRoot.get());
                out = jit_array_push_typed(outRoot.get(), jit_array_load_value(arr, i), static_cast<int64_t>(jit_array_elem_type(arr, i)));
                outRoot.set(out);
            }
            out = outRoot.get();
        }
        return {reinterpret_cast<int64_t>(out), 5};
    }
    jit_raise_runtime_error("Slice access requires string or array");
    return {0, 0};
}

extern "C" void* jit_stdin_lines() {
    JITExecutionGuard guard;
    std::string all;
    char buf[4096];
    for (;;) {
        ssize_t n = ::read(0, buf, sizeof(buf));
        if (n <= 0) break;
        all.append(buf, static_cast<size_t>(n));
    }
    void* out = jit_alloc_empty_array();
    nevaarize::RootHandle outRoot(jitGC, out);
    size_t pos = 0;
    while (pos < all.size()) {
        size_t nl = all.find('\n', pos);
        size_t len = (nl == std::string::npos) ? (all.size() - pos) : (nl - pos);
        if (len > 0 && all[pos + len - 1] == '\r') --len;
        void* s = jit_alloc_string_n(all.data() + pos, static_cast<int64_t>(len));
        out = jit_array_push_typed(outRoot.get(), reinterpret_cast<int64_t>(s), 4);
        outRoot.set(out);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return outRoot.get();
}

extern "C" void* jit_array_spread_into(void* dstArr, void* srcArr) {
    JITExecutionGuard guard;
    if (!srcArr) return dstArr;
    JITArray* src = jit_array_from_data(srcArr);
    if (!src) jit_raise_runtime_error("Array spread requires array operand");
    nevaarize::RootHandle dstRoot(jitGC, dstArr);
    nevaarize::RootHandle srcRoot(jitGC, src);
    for (int64_t i = 0; i < src->size; ++i) {
        src = static_cast<JITArray*>(srcRoot.get());
        void* pushed = jit_array_push_typed(dstRoot.get(), jit_array_load_value(src, i), static_cast<int64_t>(jit_array_elem_type(src, i)));
        dstRoot.set(pushed);
    }
    return dstRoot.get();
}

extern "C" void* jit_array_map_fn(void* srcArrPtr, void* fnPtr) {
    JITExecutionGuard guard;
    if (!srcArrPtr || !fnPtr) return jit_alloc_empty_array();
    JITArray* src = jit_array_from_data(srcArrPtr);
    if (!src) jit_raise_runtime_error("array.map requires an array receiver");
    using UserFn = JITArrayGetResult(*)(int64_t*, int64_t);
    auto fn = reinterpret_cast<UserFn>(fnPtr);
    void* out = jit_alloc_empty_array();
    nevaarize::RootHandle srcRoot(jitGC, src);
    nevaarize::RootHandle outRoot(jitGC, out);
    for (int64_t i = 0; i < src->size; ++i) {
        src = static_cast<JITArray*>(srcRoot.get());
        int64_t argBuf[2] = {jit_array_load_value(src, i), static_cast<int64_t>(jit_array_elem_type(src, i))};
        JITArrayGetResult res = fn(argBuf, 1);
        out = jit_array_push_typed(outRoot.get(), res.value, res.type);
        outRoot.set(out);
    }
    return outRoot.get();
}

extern "C" void* jit_array_filter_fn(void* srcArrPtr, void* fnPtr) {
    JITExecutionGuard guard;
    if (!srcArrPtr || !fnPtr) return jit_alloc_empty_array();
    JITArray* src = jit_array_from_data(srcArrPtr);
    if (!src) jit_raise_runtime_error("array.filter requires an array receiver");
    using UserFn = JITArrayGetResult(*)(int64_t*, int64_t);
    auto fn = reinterpret_cast<UserFn>(fnPtr);
    void* out = jit_alloc_empty_array();
    nevaarize::RootHandle srcRoot(jitGC, src);
    nevaarize::RootHandle outRoot(jitGC, out);
    for (int64_t i = 0; i < src->size; ++i) {
        src = static_cast<JITArray*>(srcRoot.get());
        int64_t val = jit_array_load_value(src, i);
        int64_t typ = static_cast<int64_t>(jit_array_elem_type(src, i));
        int64_t argBuf[2] = {val, typ};
        JITArrayGetResult res = fn(argBuf, 1);
        if (res.value != 0) {
            out = jit_array_push_typed(outRoot.get(), val, typ);
            outRoot.set(out);
        }
    }
    return outRoot.get();
}

extern "C" void* jit_map_spread_into(void* dstEntries, void* srcEntries) {
    JITExecutionGuard guard;
    if (!srcEntries) return dstEntries;
    JITMap* src = jit_map_from_entries_checked(srcEntries);
    if (!src) jit_raise_runtime_error("Map spread requires map operand");
    nevaarize::RootHandle srcRoot(jitGC, src);
    void* cur = dstEntries;
    for (int64_t i = 0; i < src->capacity; ++i) {
        src = static_cast<JITMap*>(srcRoot.get());
        if (src->entries[i].state == 1) {
            cur = jit_map_set_typed(cur, src->entries[i].key, src->entries[i].value,
                                    src->entries[i].keyType, src->entries[i].valType);
        }
    }
    return cur;
}

namespace {
constexpr size_t kPtrSizeClasses = 9; // 16, 32, 64, 128, 256, 512, 1024, 2048, 4096
thread_local std::vector<void*> jitPtrFreeLists[kPtrSizeClasses];

size_t ptrSizeClassIndex(size_t bytes) {
    if (bytes <= 16) return 0;
    size_t sz = 16;
    for (size_t i = 0; i < kPtrSizeClasses; ++i, sz <<= 1) {
        if (bytes <= sz) return i;
    }
    return kPtrSizeClasses;
}

size_t ptrClassSize(size_t idx) {
    return static_cast<size_t>(16) << idx;
}
}

extern "C" void* jit_ptr_alloc_sized(size_t bytes) {
    size_t cls = ptrSizeClassIndex(bytes);
    if (cls < kPtrSizeClasses) {
        auto& list = jitPtrFreeLists[cls];
        size_t allocBytes = ptrClassSize(cls);
        if (!list.empty()) {
            void* cell = list.back();
            list.pop_back();
            std::memset(cell, 0, allocBytes);
            return cell;
        }
        void* cell = std::calloc(1, allocBytes);
        if (!cell) jit_raise_runtime_error("Out of memory allocating smart pointer cell");
        return cell;
    }
    void* cell = std::calloc(1, bytes);
    if (!cell) jit_raise_runtime_error("Out of memory allocating smart pointer block");
    return cell;
}

extern "C" void jit_ptr_free_sized(void* cell, size_t bytes) {
    if (!cell) return;
    size_t cls = ptrSizeClassIndex(bytes);
    if (cls < kPtrSizeClasses) {
        auto& list = jitPtrFreeLists[cls];
        if (list.size() < 4096) {
            list.push_back(cell);
            return;
        }
    }
    std::free(cell);
}

// GC-bypassing 16-byte cell allocator: [0]=value qword, [8]=type tag qword
extern "C" void* jit_ptr_alloc() {
    return jit_ptr_alloc_sized(16);
}

extern "C" void jit_ptr_free(void* cell) {
    jit_ptr_free_sized(cell, 16);
}

extern "C" JITArrayGetResult jit_index_get_typed(void* container, int64_t containerType, int64_t key, int64_t keyType) {
    if (containerType == static_cast<int64_t>(nevaarize::ValueType::STRING)) {
        if (keyType != 0) jit_raise_index_access_error();
        return jit_string_index_get(container, key);
    }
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

extern "C" NEVAARIZE_HOT_CODE int64_t jit_string_cmp(void* strPtr1, void* strPtr2) {
    JITExecutionGuard guard;
    if (strPtr1 == strPtr2) return 0;
    if (!strPtr1) return -1;
    if (!strPtr2) return 1;
    JITString* s1 = jitRequireString(strPtr1, "String comparison requires string operands");
    JITString* s2 = jitRequireString(strPtr2, "String comparison requires string operands");
    int64_t minLen = (s1->length < s2->length) ? s1->length : s2->length;
    if (minLen > 0) {
        int c = std::memcmp(s1->data, s2->data, static_cast<size_t>(minLen));
        if (c != 0) return (c < 0) ? -1 : 1;
    }
    if (s1->length < s2->length) return -1;
    if (s1->length > s2->length) return 1;
    return 0;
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

extern "C" int64_t jit_contains_any(int64_t container, int64_t containerType,
                                    int64_t item, int64_t itemType) {
    JITExecutionGuard guard;
    if (containerType == 4) {
        if (itemType != 4) return 0;
        return jit_string_contains(reinterpret_cast<void*>(container), reinterpret_cast<void*>(item));
    }
    if (containerType == 6) {
        return jit_map_has_key_typed(reinterpret_cast<void*>(container), item, itemType);
    }
    if (containerType == 5) {
        JITArray* arr = jit_array_from_data(reinterpret_cast<void*>(container));
        if (!arr) return 0;
        for (int64_t i = 0; i < arr->size; ++i) {
            int64_t et = static_cast<int64_t>(jit_array_elem_type(arr, i));
            int64_t ev = jit_array_load_value(arr, i);
            if (et == itemType) {
                if (et == 4) {
                    if (jit_string_eq(reinterpret_cast<void*>(ev), reinterpret_cast<void*>(item))) return 1;
                } else if (ev == item) {
                    return 1;
                }
            }
        }
        return 0;
    }
    return 0;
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

extern "C" int64_t jit_string_last_index_of(void* strPtr, void* subPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !subPtr) return -1;
    JITString* str = jitRequireString(strPtr, "lastIndexOf requires string operands");
    JITString* sub = jitRequireString(subPtr, "lastIndexOf requires string operands");
    size_t sLen = static_cast<size_t>(str->length);
    size_t subLen = static_cast<size_t>(sub->length);
    if (subLen == 0) return static_cast<int64_t>(sLen);
    if (subLen > sLen) return -1;
    for (size_t i = sLen - subLen + 1; i > 0; --i) {
        size_t pos = i - 1;
        if (memcmp(str->data + pos, sub->data, subLen) == 0) {
            return static_cast<int64_t>(pos);
        }
    }
    return -1;
}

extern "C" int64_t jit_string_count(void* strPtr, void* subPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !subPtr) return 0;
    JITString* str = jitRequireString(strPtr, "count requires string operands");
    JITString* sub = jitRequireString(subPtr, "count requires string operands");
    size_t sLen = static_cast<size_t>(str->length);
    size_t subLen = static_cast<size_t>(sub->length);
    if (subLen == 0) return static_cast<int64_t>(sLen + 1);
    if (subLen > sLen) return 0;
    int64_t total = 0;
    size_t cursor = 0;
    while (cursor + subLen <= sLen) {
        size_t rel = findBytes(str->data + cursor, sLen - cursor, sub->data, subLen);
        if (rel == SIZE_MAX) break;
        ++total;
        cursor += rel + subLen;
    }
    return total;
}

extern "C" void* jit_string_replace_first(void* strPtr, void* oldPtr, void* newPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !oldPtr || !newPtr) return nullptr;
    JITString* str = jitRequireString(strPtr, "replaceFirst requires string operands");
    JITString* oldStr = jitRequireString(oldPtr, "replaceFirst requires string operands");
    JITString* newStr = jitRequireString(newPtr, "replaceFirst requires string operands");
    size_t sLen = static_cast<size_t>(str->length);
    size_t oldLen = static_cast<size_t>(oldStr->length);
    size_t newLen = static_cast<size_t>(newStr->length);
    if (oldLen == 0 || oldLen > sLen) {
        return jit_try_alloc_string_copy(str->data, sLen);
    }
    size_t pos = findBytes(str->data, sLen, oldStr->data, oldLen);
    if (pos == SIZE_MAX) {
        return jit_try_alloc_string_copy(str->data, sLen);
    }
    std::string out;
    out.reserve(sLen - oldLen + newLen);
    out.append(str->data, pos);
    out.append(newStr->data, newLen);
    out.append(str->data + pos + oldLen, sLen - pos - oldLen);
    void* res = jit_try_alloc_string_copy(out.data(), out.size());
    if (!res) jit_raise_runtime_error("Out of memory while allocating string");
    return res;
}

extern "C" void* jit_string_replace_last(void* strPtr, void* oldPtr, void* newPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !oldPtr || !newPtr) return nullptr;
    JITString* str = jitRequireString(strPtr, "replaceLast requires string operands");
    JITString* oldStr = jitRequireString(oldPtr, "replaceLast requires string operands");
    JITString* newStr = jitRequireString(newPtr, "replaceLast requires string operands");
    size_t sLen = static_cast<size_t>(str->length);
    size_t oldLen = static_cast<size_t>(oldStr->length);
    size_t newLen = static_cast<size_t>(newStr->length);
    if (oldLen == 0 || oldLen > sLen) {
        return jit_try_alloc_string_copy(str->data, sLen);
    }
    size_t pos = SIZE_MAX;
    for (size_t i = sLen - oldLen + 1; i > 0; --i) {
        size_t candidate = i - 1;
        if (memcmp(str->data + candidate, oldStr->data, oldLen) == 0) {
            pos = candidate;
            break;
        }
    }
    if (pos == SIZE_MAX) {
        return jit_try_alloc_string_copy(str->data, sLen);
    }
    std::string out;
    out.reserve(sLen - oldLen + newLen);
    out.append(str->data, pos);
    out.append(newStr->data, newLen);
    out.append(str->data + pos + oldLen, sLen - pos - oldLen);
    void* res = jit_try_alloc_string_copy(out.data(), out.size());
    if (!res) jit_raise_runtime_error("Out of memory while allocating string");
    return res;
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

extern "C" void* jit_string_format(void* patternPtr, void* argsArrayPtr) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        const char* pData = nullptr;
        size_t pLen = 0;
        jit_extract_string_view(patternPtr, pData, pLen);
        std::string pattern(pData ? pData : "", pLen);
        std::vector<std::string> items;
        if (argsArrayPtr) {
            JITArray* arr = jit_array_from_data(argsArrayPtr);
            if (arr && arr->magic == JIT_ARRAY_MAGIC) {
                items.reserve(static_cast<size_t>(arr->size > 0 ? arr->size : 0));
                for (int64_t i = 0; i < arr->size; ++i) {
                    int64_t t = jit_array_elem_type(arr, i);
                    int64_t v = jit_array_load_value(arr, i);
                    if (t == 4) {
                        const char* d = nullptr; size_t l = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(v)), d, l);
                        items.emplace_back(d ? d : "", l);
                    } else if (t == 0) {
                        items.push_back(std::to_string(v));
                    } else if (t == 1) {
                        double dv = 0.0;
                        std::memcpy(&dv, &v, sizeof(dv));
                        items.push_back(std::to_string(dv));
                    } else if (t == 2) {
                        items.push_back(v ? "true" : "false");
                    } else if (t == 3) {
                        items.push_back("nil");
                    } else {
                        items.push_back("");
                    }
                }
            }
        }
        std::string out = nevaarize::stdlib::formatString(pattern, items);
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

extern "C" void* jit_string_template(void* textPtr, void* valuesMapPtr) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        const char* tData = nullptr;
        size_t tLen = 0;
        jit_extract_string_view(textPtr, tData, tLen);
        std::string text(tData ? tData : "", tLen);
        std::unordered_map<std::string, std::string> values;
        if (valuesMapPtr) {
            JITMap* map = jit_map_from_entries_checked(valuesMapPtr);
            if (map && map->magic == JIT_MAP_MAGIC) {
                for (int64_t i = 0; i < map->capacity; ++i) {
                    if (map->entries[i].state != 1) continue;
                    if (map->entries[i].keyType != 4) continue;
                    const char* kd = nullptr; size_t kl = 0;
                    jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(map->entries[i].key)), kd, kl);
                    std::string k(kd ? kd : "", kl);
                    int64_t vt = map->entries[i].valType;
                    int64_t vv = map->entries[i].value;
                    if (vt == 4) {
                        const char* vd = nullptr; size_t vl = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(vv)), vd, vl);
                        values[k] = std::string(vd ? vd : "", vl);
                    } else if (vt == 0) {
                        values[k] = std::to_string(vv);
                    } else if (vt == 1) {
                        double dv = 0.0;
                        std::memcpy(&dv, &vv, sizeof(dv));
                        values[k] = std::to_string(dv);
                    } else if (vt == 2) {
                        values[k] = vv ? "true" : "false";
                    } else if (vt == 3) {
                        values[k] = "nil";
                    }
                }
            }
        }
        std::string out = nevaarize::stdlib::renderTemplateString(text, values);
        packed = jit_try_alloc_string_copy(out.data(), out.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

