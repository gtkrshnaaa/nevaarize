    // JITExecutionGuard defers collection for the whole call, so intermediate
    // map pointers cannot be reclaimed by a nested allocation.
    // Resize before crossing the 75% load factor threshold.
    if (map->size * 5 >= map->capacity * 4) {
        JITMap* resized = (JITMap*)jit_map_resize(map);
        if (orig != map && orig->magic == JIT_MAP_MAGIC && orig->size < 0) {
            orig->entries[0].key = reinterpret_cast<int64_t>(resized->entries);
        }
        map = resized;
    }

    uint64_t hash = jit_hash_key_typed(key, keyType);
    const int64_t capacity = map->capacity;
    int64_t start = static_cast<int64_t>(hash & (capacity - 1));
    int64_t index = start;
    int64_t firstTombstone = -1;

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 &&
            jit_keys_equal_typed(map->entries[index].key, map->entries[index].keyType, key, keyType)) {
            map->entries[index].value = value;
            map->entries[index].valType = static_cast<int8_t>(valType);
            map->entries[index].hash = static_cast<uint32_t>(hash);
            return static_cast<void*>(map->entries);
        }
        if (map->entries[index].state == -1 && firstTombstone == -1) {
            firstTombstone = index;
        }
        index = (index + 1) & (capacity - 1);
        if (index == start) {
            JITMap* resized = (JITMap*)jit_map_resize(map);
            if (orig != map && orig->magic == JIT_MAP_MAGIC && orig->size < 0) {
                orig->entries[0].key = reinterpret_cast<int64_t>(resized->entries);
            }
            map = resized;
            return jit_map_set_typed(static_cast<void*>(map->entries), key, value, keyType, valType);
        }
    }

    int64_t insertIdx = (firstTombstone != -1) ? firstTombstone : index;
    map->entries[insertIdx].key = key;
    map->entries[insertIdx].value = value;
    map->entries[insertIdx].state = 1;
    map->entries[insertIdx].keyType = static_cast<int8_t>(keyType);
    map->entries[insertIdx].valType = static_cast<int8_t>(valType);
    map->entries[insertIdx].hash = static_cast<uint32_t>(hash);
    map->entries[insertIdx].reserved = 0;
    map->size++;
    return static_cast<void*>(map->entries);
}

extern "C" void* jit_map_set(void* entriesPtr, int64_t key, int64_t value) {
    JITExecutionGuard guard;
    return jit_map_set_typed(entriesPtr, key, value, jit_detect_type(key), jit_detect_type(value));
}

extern "C" JITArrayGetResult jit_map_get_key_typed(void* entriesPtr, int64_t key, int64_t keyType) {
    JITExecutionGuard guard;
    if (!entriesPtr) return {0, 0};
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map access requires a map receiver");

    uint64_t hash = jit_hash_key_typed(key, keyType);
    const int64_t capacity = map->capacity;
    const int64_t start = static_cast<int64_t>(hash & (capacity - 1));
    int64_t index = start;

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 &&
            jit_keys_equal_typed(map->entries[index].key, map->entries[index].keyType, key, keyType)) {
            return {map->entries[index].value, static_cast<int64_t>(map->entries[index].valType)};
        }
        index = (index + 1) & (capacity - 1);
        if (index == start) break;
    }
    return {0, 0};
}

extern "C" JITArrayGetResult jit_map_get_typed(void* entriesPtr, int64_t key) {
    return jit_map_get_key_typed(entriesPtr, key, jit_key_type_hint(key));
}

/**
 * Retrieve value for a key. Returns 0 if not found.
 */
extern "C" int64_t jit_map_get(void* entriesPtr, int64_t key) {
    return jit_map_get_typed(entriesPtr, key).value;
}

extern "C" int64_t jit_map_remove_key_typed(void* entriesPtr, int64_t key, int64_t keyType) {
    JITExecutionGuard guard;
    if (!entriesPtr) return 0;
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map remove requires a map receiver");

    uint64_t hash = jit_hash_key_typed(key, keyType);
    const int64_t capacity = map->capacity;
    const int64_t start = static_cast<int64_t>(hash & (capacity - 1));
    int64_t index = start;

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 &&
            jit_keys_equal_typed(map->entries[index].key, map->entries[index].keyType, key, keyType)) {
            map->entries[index].state = -1;
            map->size--;
            map->padding &= JIT_MAP_REF_FLAG;
            return 1;
        }
        index = (index + 1) & (capacity - 1);
        if (index == start) break;
    }
    return 0;
}

extern "C" int64_t jit_map_remove(void* entriesPtr, int64_t key) {
    return jit_map_remove_key_typed(entriesPtr, key, jit_key_type_hint(key));
}

extern "C" int64_t jit_map_has_key_typed(void* entriesPtr, int64_t key, int64_t keyType) {
    JITExecutionGuard guard;
    if (!entriesPtr) return 0;
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map method requires a map receiver");

    uint64_t hash = jit_hash_key_typed(key, keyType);
    const int64_t capacity = map->capacity;
    const int64_t start = static_cast<int64_t>(hash & (capacity - 1));
    int64_t index = start;

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 &&
            jit_keys_equal_typed(map->entries[index].key, map->entries[index].keyType, key, keyType)) {
            return 1;
        }
        index = (index + 1) & (capacity - 1);
        if (index == start) break;
    }
    return 0;
}

extern "C" int64_t jit_map_has(void* entriesPtr, int64_t key) {
    return jit_map_has_key_typed(entriesPtr, key, jit_key_type_hint(key));
}

extern "C" JITArrayGetResult jit_map_get_default(void* entriesPtr, int64_t key, int64_t keyType,
                                                 int64_t defVal, int64_t defType) {
    JITExecutionGuard guard;
    if (!entriesPtr) return {defVal, defType};
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map get requires a map receiver");
    uint64_t hash = jit_hash_key_typed(key, keyType);
    const int64_t capacity = map->capacity;
    const int64_t start = static_cast<int64_t>(hash & (capacity - 1));
    int64_t index = start;
    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 &&
            jit_keys_equal_typed(map->entries[index].key, map->entries[index].keyType, key, keyType)) {
            return {map->entries[index].value, static_cast<int64_t>(map->entries[index].valType)};
        }
        index = (index + 1) & (capacity - 1);
        if (index == start) break;
    }
    return {defVal, defType};
}

/**
 * Return the number of entries in the map.
 */
extern "C" int64_t jit_map_size(void* entriesPtr) {
    JITExecutionGuard guard;
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) return 0;
    return map->size;
}

/**
 * Return a JITArray containing all occupied keys.
 */
extern "C" void* jit_map_keys(void* entriesPtr) {
    JITExecutionGuard guard;
    if (!entriesPtr) return jit_alloc_array(0);
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map keys require a map receiver");
    nevaarize::RootHandle mapRoot(jitGC, map);
    nevaarize::RootHandle arrRoot(jitGC, nullptr);

    void* arr = jit_alloc_array(0);
    arrRoot.set(arr);
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state == 1) {
            arr = jit_array_push_typed(arr, map->entries[i].key, static_cast<int64_t>(map->entries[i].keyType));
            arrRoot.set(arr);
        }
    }
    return arr;
}

/**
 * Return a JITArray containing all occupied values.
 */
extern "C" void* jit_map_values(void* entriesPtr) {
    JITExecutionGuard guard;
    if (!entriesPtr) return jit_alloc_array(0);
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map values require a map receiver");
    nevaarize::RootHandle mapRoot(jitGC, map);
    nevaarize::RootHandle arrRoot(jitGC, nullptr);

    void* arr = jit_alloc_array(0);
    arrRoot.set(arr);
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state == 1) {
            arr = jit_array_push_typed(arr, map->entries[i].value, static_cast<int64_t>(map->entries[i].valType));
            arrRoot.set(arr);
        }
    }
    return arr;
}

extern "C" NEVAARIZE_HOT_CODE void* jit_alloc_string_len(int64_t len) {
    JITExecutionGuard guard;
    if (len < 0) jit_raise_runtime_error("Negative string length");
    if (len >= (1ll << 62)) jit_raise_runtime_error("String length exceeds addressable memory");
    int64_t capacity = len;
    size_t totalBytes = jit_string_alloc_bytes(len);
    
    void* mem = jit_gc_alloc(totalBytes, "string");
    
    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = capacity;
    str->length = len;
    str->data[len] = '\0';
    return static_cast<void*>(str->data);
}

extern "C" NEVAARIZE_HOT_CODE void* jit_alloc_string_n(const char* data, int64_t len) {
    JITExecutionGuard guard;
    if (len < 0) jit_raise_runtime_error("Negative string length");
    if (len > 0 && !data) jit_raise_runtime_error("Invalid null string data");
    if (len >= (1ll << 62)) jit_raise_runtime_error("String length exceeds addressable memory");
    void* result = jit_alloc_string_len(len);
    if (len > 0) std::memcpy(result, data, static_cast<size_t>(len));
    static_cast<char*>(result)[len] = '\0';
    return result;
}

extern "C" NEVAARIZE_HOT_CODE void* jit_alloc_string(const char* s) {
    if (!s) return nullptr;
    size_t len = strlen(s);
    if (len >= (1ull << 62)) jit_raise_runtime_error("String length exceeds addressable memory");
    return jit_alloc_string_n(s, static_cast<int64_t>(len));
}

NEVAARIZE_HOT_CODE void* jit_try_alloc_string_copy(const char* data, size_t length) {
    if (length >= (1ull << 62) || (length > 0 && !data)) return nullptr;
    size_t totalBytes = offsetof(JITString, data) + length + 1;
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) return nullptr;
    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = static_cast<int64_t>(length);
    str->length = static_cast<int64_t>(length);
    if (length > 0) std::memcpy(str->data, data, length);
    str->data[length] = '\0';
    return static_cast<void*>(str->data);
}

namespace nevaarize {
void jit_gc_prefault_working_pages() {
    jitGC.prefaultNextPages();
}

void jit_gc_request_reclaim_if_needed() {
    if (jitGC.shouldRequestLineReclaim()) {
        jitGC.requestFullReclaim();
    }
}
}

extern "C" void jit_gc_collect() {
    bool prevInJit = in_jit_execution;
    in_jit_execution = false;
    try {
        jitGC.collectYoung();
    } catch (...) {
        in_jit_execution = prevInJit;
        throw;
    }
    in_jit_execution = prevInJit;
}

extern "C" void jit_gc_inhibit() {
    JITExecutionGuard guard;
    jitGC.inhibitGC();
}

extern "C" void jit_gc_resume() {
    JITExecutionGuard guard;
    jitGC.resumeGC();
}

extern "C" char* jit_string_reserve_append(char* dataPtr, int64_t additional) {
    JITExecutionGuard guard;
    if (additional <= 0) return dataPtr;
    int64_t oldLen = 0;
    JITString* oldStr = nullptr;
    if (dataPtr) {
        oldStr = reinterpret_cast<JITString*>(dataPtr - offsetof(JITString, data));
        if (oldStr->magic != JIT_STRING_MAGIC || oldStr->length < 0) {
            jit_raise_runtime_error("Invalid string reserve input");
        }
        oldLen = oldStr->length;
    }
    if (additional > (1ll << 61) || oldLen > (1ll << 61) - additional) {
        jit_raise_runtime_error("String length exceeds addressable memory");
    }
    nevaarize::RootHandle inputRoot(jitGC, dataPtr);
    int64_t newLen = oldLen + additional;
    size_t totalBytes = jit_string_alloc_bytes(newLen);
    void* mem = jit_gc_alloc(totalBytes, "string reserve");
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = newLen;
    res->length = oldLen;
    if (oldLen > 0) {
        std::memcpy(res->data, oldStr->data, static_cast<size_t>(oldLen));
    }
    res->data[oldLen] = '\0';
    return res->data;
}

extern "C" char* jit_string_add_char_block(char* dataPtr, int64_t count, int64_t ch) {
    JITExecutionGuard guard;
    if (count < 0) jit_raise_runtime_error("Negative string append count");
    int64_t oldLen = 0;
    int64_t oldCap = 0;
    JITString* oldStr = nullptr;
    if (dataPtr) {
        oldStr = reinterpret_cast<JITString*>(dataPtr - offsetof(JITString, data));
        if (oldStr->magic != JIT_STRING_MAGIC || oldStr->length < 0) {
            jit_raise_runtime_error("Invalid string append input");
        }
        oldLen = oldStr->length;
        oldCap = oldStr->capacity;
    }
    if (count > (1ll << 62) - oldLen) {
        jit_raise_runtime_error("String concatenation length overflow");
    }
    int64_t newLen = oldLen + count;
    int64_t newCap = oldCap > 0 ? oldCap : 0;
    if (newCap < newLen) {
        newCap = oldCap > 0 ? oldCap : 64;
        if (newCap < 64) newCap = 64;
        while (newCap < newLen) {
            if (newCap > (1ll << 61)) {
                jit_raise_runtime_error("String capacity exceeds addressable memory");
            }
            newCap *= 2;
        }
    }
    if (newLen > (1ll << 61)) jit_raise_runtime_error("String length exceeds addressable memory");
    nevaarize::RootHandle inputRoot(jitGC, dataPtr);
    size_t totalBytes = jit_string_alloc_bytes(newCap);
    void* mem = jit_gc_alloc(totalBytes, "string append");
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = newCap;
    res->length = newLen;
    if (oldLen > 0) {
        std::memcpy(res->data, oldStr->data, static_cast<size_t>(oldLen));
    }
    if (count > 0) {
        std::memset(res->data + oldLen, static_cast<int>(ch & 0xFF), static_cast<size_t>(count));
    }
    res->data[newLen] = '\0';
    return res->data;
}

extern "C" NEVAARIZE_HOT_CODE char* jit_string_concat(char* s1, char* s2) {
    JITExecutionGuard guard;
    if (!s1 || !s2) return nullptr;
    
    JITString* str1 = reinterpret_cast<JITString*>(s1 - offsetof(JITString, data));
    JITString* str2 = reinterpret_cast<JITString*>(s2 - offsetof(JITString, data));
    if (str1->magic != JIT_STRING_MAGIC || str2->magic != JIT_STRING_MAGIC ||
        str1->length < 0 || str2->length < 0) {
        jit_raise_runtime_error("Invalid string concatenation input");
    }

    size_t l1 = static_cast<size_t>(str1->length);
    size_t l2 = static_cast<size_t>(str2->length);
    if (l1 > (1ull << 62) || l2 > (1ull << 62) - l1) {
        jit_raise_runtime_error("String concatenation length overflow");
    }
    size_t newLength = l1 + l2;
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(newLength));
    nevaarize::RootHandle s1Root(jitGC, s1);
    nevaarize::RootHandle s2Root(jitGC, s2);

    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_gc_alloc_failed(totalBytes, "string concatenation");
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = static_cast<int64_t>(newLength);
    res->length = static_cast<int64_t>(newLength);
    
    memcpy(res->data, str1->data, l1);
    memcpy(res->data + l1, str2->data, l2);
    res->data[newLength] = '\0';
    return res->data;
}

struct JitTextPart {
    const char* data = "";
    size_t length = 0;
    char local[64] = {};
};

static void jitBuildTextPart(int64_t val, int64_t type, JitTextPart& part) {
    if (type == 4) {
        if (val == 0) {
            part.data = "";
            part.length = 0;
            return;
        }
        uint64_t u = static_cast<uint64_t>(val);
        if ((u & 0x7) == 0 && u >= 0x400000 && u <= 0x7fffffffffff) {
            volatile JITString* js = reinterpret_cast<volatile JITString*>(u - offsetof(JITString, data));
            if (js->magic == JIT_STRING_MAGIC && js->length >= 0) {
                part.data = reinterpret_cast<const char*>(val);
                part.length = static_cast<size_t>(js->length);
                return;
            }
        }
        const char* p = reinterpret_cast<const char*>(val);
        part.data = p ? p : "";
        part.length = std::strlen(part.data);
        return;
    }
    int written = 0;
    if (type == 0) {
        char* out = part.local;
        uint64_t magnitude = 0;
        if (val < 0) {
            *out++ = '-';
            magnitude = static_cast<uint64_t>(-(val + 1)) + 1u;
        } else {
            magnitude = static_cast<uint64_t>(val);
        }
        char digits[24];
        int count = 0;
        if (magnitude == 0) {
            digits[count++] = '0';
        } else {
            while (magnitude > 0) {
                digits[count++] = static_cast<char>('0' + (magnitude % 10));
                magnitude /= 10;
            }
        }
        while (count > 0) *out++ = digits[--count];
        *out = '\0';
        written = static_cast<int>(out - part.local);
    } else if (type == 1) {
        double d;
        std::memcpy(&d, &val, sizeof(double));
        std::string formatted = nevaarize::formatDoubleGeneralDecimal(d, 6);
        written = static_cast<int>(formatted.copy(part.local, sizeof(part.local) - 1));
    } else if (type == 5) {
        std::string formatted = "[Array at " + nevaarize::formatInt64Decimal(val) + "]";
        written = static_cast<int>(formatted.copy(part.local, sizeof(part.local) - 1));
    } else if (type == 6) {
        std::string formatted = "[Map at " + nevaarize::formatInt64Decimal(val) + "]";
        written = static_cast<int>(formatted.copy(part.local, sizeof(part.local) - 1));
    } else {
        std::string formatted = nevaarize::formatInt64Decimal(val);
        written = static_cast<int>(formatted.copy(part.local, sizeof(part.local) - 1));
    }
    if (written < 0) written = 0;
    if (written >= static_cast<int>(sizeof(part.local))) written = static_cast<int>(sizeof(part.local)) - 1;
    part.local[written] = '\0';
    part.data = part.local;
    part.length = static_cast<size_t>(written);
}

extern "C" NEVAARIZE_HOT_CODE char* jit_string_add_any(char* dataPtr, int64_t val, int64_t type) {
    JITExecutionGuard guard;
    JitTextPart part;
    jitBuildTextPart(val, type, part);
    int64_t oldLen = 0;
    int64_t oldCap = 0;
    JITString* oldStr = nullptr;
    if (dataPtr) {
        oldStr = reinterpret_cast<JITString*>(dataPtr - offsetof(JITString, data));
        if (oldStr->magic != JIT_STRING_MAGIC || oldStr->length < 0 || oldStr->capacity < oldStr->length) {
            jit_raise_runtime_error("Invalid string append input");
        }
        oldLen = oldStr->length;
        oldCap = oldStr->capacity;
    }
    if (part.length > (1ull << 62) - static_cast<size_t>(oldLen)) {
        jit_raise_runtime_error("String concatenation length overflow");
    }
    int64_t newLen = oldLen + static_cast<int64_t>(part.length);
    if (newLen > (1ll << 61)) jit_raise_runtime_error("String length exceeds addressable memory");
    if (oldStr && oldCap >= newLen && oldCap > 0) {
        if (part.length > 0) std::memcpy(oldStr->data + oldLen, part.data, part.length);
        oldStr->data[newLen] = '\0';
        oldStr->length = newLen;
        return oldStr->data;
    }
    int64_t newCap = oldCap > 0 ? oldCap : 64;
    if (newCap < 64) newCap = 64;
    while (newCap < newLen) {
        if (newCap > (1ll << 61)) jit_raise_runtime_error("String capacity exceeds addressable memory");
        newCap *= 2;
    }
    size_t totalBytes = jit_string_alloc_bytes(newCap);
    void* mem = jit_gc_alloc(totalBytes, "string append");
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = newCap;
    res->length = newLen;
    if (oldLen > 0 && oldStr) std::memcpy(res->data, oldStr->data, static_cast<size_t>(oldLen));
    if (part.length > 0) std::memcpy(res->data + oldLen, part.data, part.length);
    res->data[newLen] = '\0';
    return res->data;
}

static inline int jitFormatSignedInt(int64_t value, char* out) {
    uint64_t magnitude = 0;
    char* p = out;
    if (value < 0) {
        *p++ = '-';
        magnitude = static_cast<uint64_t>(-(value + 1)) + 1u;
    } else {
        magnitude = static_cast<uint64_t>(value);
    }
    char digits[24];
    int count = 0;
    if (magnitude == 0) {
        digits[count++] = '0';
    } else {
        while (magnitude > 0) {
            digits[count++] = static_cast<char>('0' + (magnitude % 10));
            magnitude /= 10;
        }
    }
    while (count > 0) *p++ = digits[--count];
    return static_cast<int>(p - out);
}

extern "C" NEVAARIZE_HOT_CODE void* jit_string_concat_str_int(void* strPtr, int64_t value) {
    JITExecutionGuard guard;
    if (!strPtr) jit_raise_runtime_error("Invalid string concatenation input");
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    if (str->magic != JIT_STRING_MAGIC || str->length < 0) {
        jit_raise_runtime_error("Invalid string concatenation input");
    }
    char digits[24];
    int digitLen = jitFormatSignedInt(value, digits);
    size_t leftLen = static_cast<size_t>(str->length);
    size_t totalLen = leftLen + static_cast<size_t>(digitLen);
    if (totalLen >= (1ull << 61)) jit_raise_runtime_error("String concatenation length overflow");
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(totalLen));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_gc_alloc_failed(totalBytes, "string concatenation");
    JITString* result = static_cast<JITString*>(mem);
    result->magic = JIT_STRING_MAGIC;
    result->padding = 0;
    result->capacity = static_cast<int64_t>(totalLen);
    result->length = static_cast<int64_t>(totalLen);
    if (leftLen > 0) std::memcpy(result->data, str->data, leftLen);
    std::memcpy(result->data + leftLen, digits, static_cast<size_t>(digitLen));
    result->data[totalLen] = '\0';
    return result->data;
}

extern "C" NEVAARIZE_HOT_CODE void* jit_string_concat_int_str(int64_t value, void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) jit_raise_runtime_error("Invalid string concatenation input");
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    if (str->magic != JIT_STRING_MAGIC || str->length < 0) {
        jit_raise_runtime_error("Invalid string concatenation input");
    }
    char digits[24];
    int digitLen = jitFormatSignedInt(value, digits);
    size_t rightLen = static_cast<size_t>(str->length);
    size_t totalLen = static_cast<size_t>(digitLen) + rightLen;
    if (totalLen >= (1ull << 61)) jit_raise_runtime_error("String concatenation length overflow");
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(totalLen));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_gc_alloc_failed(totalBytes, "string concatenation");
    JITString* result = static_cast<JITString*>(mem);
    result->magic = JIT_STRING_MAGIC;
    result->padding = 0;
    result->capacity = static_cast<int64_t>(totalLen);
    result->length = static_cast<int64_t>(totalLen);
    std::memcpy(result->data, digits, static_cast<size_t>(digitLen));
    if (rightLen > 0) std::memcpy(result->data + digitLen, str->data, rightLen);
    result->data[totalLen] = '\0';
    return result->data;
}

extern "C" NEVAARIZE_HOT_CODE void* jit_string_concat_dynamic(int64_t val1, int64_t type1, int64_t val2, int64_t type2) {
    JITExecutionGuard guard;
    JitTextPart p1;
    JitTextPart p2;
    jitBuildTextPart(val1, type1, p1);
    jitBuildTextPart(val2, type2, p2);
    if (p1.length > (1ull << 62) || p2.length > (1ull << 62) - p1.length) {
        jit_raise_runtime_error("String concatenation length overflow");
    }
    size_t totalLength = p1.length + p2.length;
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(totalLength));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_gc_alloc_failed(totalBytes, "string concatenation");
    JITString* result = static_cast<JITString*>(mem);
    result->magic = JIT_STRING_MAGIC;
    result->padding = 0;
    result->capacity = static_cast<int64_t>(totalLength);
    result->length = static_cast<int64_t>(totalLength);
    if (p1.length > 0) std::memcpy(result->data, p1.data, p1.length);
    if (p2.length > 0) std::memcpy(result->data + p1.length, p2.data, p2.length);
    result->data[totalLength] = '\0';
    return result->data;
}

/**
 * Async/Await Runtime Support
 *
 * Thread pool backed concurrency model with cross-thread memory safety
 * and structured error propagation.
 */
struct JITTaskResult {
    int64_t val{0};
    int64_t type{0};
    bool hasError{false};
    int64_t errorVal{0};
    int64_t errorType{0};
    std::string errorMsg;
    std::string errorTrace;
};

struct JITTask {
    uint32_t magic{JIT_TASK_MAGIC};
    std::atomic<bool> done{false};
    std::mutex stateMutex;
    std::condition_variable stateCv;
    bool hasWaiter = false;
    JITTaskResult result;
    JITCompiledFunc runFn = nullptr;
    int64_t argCount = 0;
    int64_t inlineArgs[4] = {};
    std::vector<int64_t> overflowArgs;
    std::mutex arenaMutex;
    std::vector<void*> sharedBlocks;

    const int64_t* taskArgs() const {
        if (argCount <= 0) return nullptr;
        if (!overflowArgs.empty()) return overflowArgs.data();
        return inlineArgs;
    }

    int64_t* prepareArgs(int64_t count) {
        argCount = count;
        if (count <= 2) return inlineArgs;
        overflowArgs.resize(static_cast<size_t>(count) * 2);
        return overflowArgs.data();
    }

    void complete(JITTaskResult&& completed) {
        bool wake = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            result = std::move(completed);
            done.store(true, std::memory_order_release);
            wake = hasWaiter;
        }
        if (wake) stateCv.notify_all();
    }

    ~JITTask() {
        if (!sharedBlocks.empty()) {
            std::lock_guard<std::mutex> lock(arenaMutex);
            nevaarize::SharedMemoryRegion::instance().freeTrackedBatch(sharedBlocks);
        }
    }
};

class TaskRegistry {
public:
    static TaskRegistry& instance() {
        static TaskRegistry registry;
        return registry;
    }

    void insert(JITTask* task, const std::shared_ptr<JITTask>& holder) {
        Shard& shard = shardFor(task);
        std::lock_guard<std::mutex> lock(shard.mutex);
        shard.tasks.emplace(task, holder);
    }

    void erase(JITTask* task) {
        Shard& shard = shardFor(task);
        std::lock_guard<std::mutex> lock(shard.mutex);
        shard.tasks.erase(task);
    }

    std::shared_ptr<JITTask> lookup(void* ptr) {
        if (!ptr) return nullptr;
        uintptr_t uaddr = reinterpret_cast<uintptr_t>(ptr);
        if (uaddr < 0x1000 || (uaddr & 0x7) != 0) return nullptr;
        Shard& shard = shardFor(static_cast<JITTask*>(ptr));
        std::lock_guard<std::mutex> lock(shard.mutex);
        auto it = shard.tasks.find(static_cast<JITTask*>(ptr));
        if (it == shard.tasks.end()) return nullptr;
        return it->second;
    }

private:
    static constexpr size_t kShardCount = 64;
    struct Shard {
        std::mutex mutex;
        std::unordered_map<JITTask*, std::shared_ptr<JITTask>> tasks;
    };

    static size_t indexForKey(uint64_t key) {
        uint64_t mixed = (key >> 4) * 0x9E3779B97F4A7C15ULL;
        mixed ^= mixed >> 29;
        return static_cast<size_t>(mixed) & (kShardCount - 1);
    }

    Shard& shardFor(JITTask* task) {
        return shards[indexForKey(reinterpret_cast<uintptr_t>(task))];
    }

    std::array<Shard, kShardCount> shards;
};

