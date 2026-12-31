extern "C" void* jit_array_push_typed(void* dataPtr, int64_t value, int64_t type) {
    JITExecutionGuard guard;
    if (!dataPtr) jit_raise_runtime_error("push requires an array receiver");
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) jit_raise_runtime_error("push requires an array receiver");
    JITArray* orig = reinterpret_cast<JITArray*>(static_cast<char*>(dataPtr) - offsetof(JITArray, data));
    nevaarize::RootHandle origRoot(jitGC, orig);
    nevaarize::RootHandle arrRoot(jitGC, arr);
    uint32_t elemType = static_cast<uint32_t>(type);

    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        bool fits = jit_fits_i32(value);
        if (elemType == 0u && fits) {
            if (arr->size >= arr->capacity) {
                int64_t oldCap = arr->capacity;
                if (oldCap > (1ll << 40) || oldCap <= 0) jit_raise_runtime_error("Array capacity overflow");
                int64_t newCap = oldCap * 2;
                if (newCap > (1ll << 41)) jit_raise_runtime_error("Array capacity exceeds addressable memory");
                arr = jit_array_rebuild(orig, arr, newCap, JIT_ARRAY_PACKED_INT, "array growth");
            }
            reinterpret_cast<int32_t*>(arr->data)[arr->size] = static_cast<int32_t>(value);
            arr->size++;
            return static_cast<void*>(arr->data);
        }
        int64_t newCap = arr->capacity;
        if (arr->size >= newCap) {
            if (newCap > (1ll << 40) || newCap <= 0) jit_raise_runtime_error("Array capacity overflow");
            newCap *= 2;
            if (newCap > (1ll << 41)) jit_raise_runtime_error("Array capacity exceeds addressable memory");
        }
        if (elemType == 0u) {
            arr = jit_array_rebuild(orig, arr, newCap, 0u, "array widen");
            arr->data[arr->size] = value;
            arr->size++;
            return static_cast<void*>(arr->data);
        }
        if (arr->size == 0) {
            arr = jit_array_rebuild(orig, arr, newCap, elemType, "array retype");
            arr->data[0] = value;
            arr->size = 1;
            return static_cast<void*>(arr->data);
        }
        arr = jit_array_rebuild(orig, arr, newCap, 255u, "array growth");
        jit_array_type_tags(arr)[arr->size] = static_cast<uint8_t>(elemType);
        arr->data[arr->size] = value;
        arr->size++;
        return static_cast<void*>(arr->data);
    }

    bool needGrow = arr->size >= arr->capacity;
    bool transition = arr->size > 0 && arr->elemType != 255u && arr->elemType != elemType;
    if (needGrow || transition) {
        int64_t newCap = arr->capacity;
        if (needGrow) {
            if (newCap > (1ll << 40) || newCap <= 0) {
                jit_raise_runtime_error("Array capacity overflow");
            }
            newCap *= 2;
            if (newCap > (1ll << 41)) jit_raise_runtime_error("Array capacity exceeds addressable memory");
        }
        uint32_t targetType = transition ? 255u : arr->elemType;
        arr = jit_array_rebuild(orig, arr, newCap, targetType, "array growth");
    }

    if (arr->size == 0 && arr->elemType != 255u) {
        arr->elemType = elemType;
    }
    if (arr->elemType == 255u) {
        jit_array_type_tags(arr)[arr->size] = static_cast<uint8_t>(type);
    }
    arr->data[arr->size] = value;
    arr->size++;
    return static_cast<void*>(arr->data);
}

extern "C" void* jit_array_push(void* dataPtr, int64_t value) {
    JITExecutionGuard guard;
    return jit_array_push_typed(dataPtr, value, 0);
}

extern "C" void* jit_array_set_typed(void* dataPtr, int64_t index, int64_t value, int64_t type) {
    JITExecutionGuard guard;
    if (!dataPtr) return nullptr;
    JITArray* orig = reinterpret_cast<JITArray*>(static_cast<char*>(dataPtr) - offsetof(JITArray, data));
    JITArray* arr = jit_array_from_data(dataPtr);
    nevaarize::RootHandle origRoot(jitGC, orig);
    nevaarize::RootHandle arrRoot(jitGC, arr);
    if (index < 0) return static_cast<void*>(arr->data);
    if (index > (1ll << 40)) {
        jit_raise_runtime_error("Array index exceeds addressable memory");
    }
    uint32_t elemType = static_cast<uint32_t>(type);

    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        bool fits = jit_fits_i32(value);
        if (elemType == 0u && fits) {
            if (index >= arr->capacity) {
                int64_t oldCap = arr->capacity;
                if (oldCap > (1ll << 40) || oldCap <= 0) jit_raise_runtime_error("Array capacity overflow");
                int64_t newCap = std::max<int64_t>(oldCap * 2, index + 1);
                if (newCap < 8) newCap = 8;
                arr = jit_array_rebuild(orig, arr, newCap, JIT_ARRAY_PACKED_INT, "array growth");
            }
            reinterpret_cast<int32_t*>(arr->data)[index] = static_cast<int32_t>(value);
            if (index >= arr->size) arr->size = index + 1;
            return static_cast<void*>(arr->data);
        }
        if (index == 0 && arr->size <= 1) {
            int64_t newCap = arr->capacity;
            if (index >= newCap) {
                if (newCap > (1ll << 40) || newCap <= 0) jit_raise_runtime_error("Array capacity overflow");
                newCap = std::max<int64_t>(newCap * 2, index + 1);
                if (newCap < 8) newCap = 8;
            }
            arr = jit_array_rebuild(orig, arr, newCap, elemType, "array retype");
            arr->data[0] = value;
            arr->size = 1;
            return static_cast<void*>(arr->data);
        }
        int64_t newCap = arr->capacity;
        if (index >= newCap) {
            if (newCap > (1ll << 40) || newCap <= 0) jit_raise_runtime_error("Array capacity overflow");
            newCap = std::max<int64_t>(newCap * 2, index + 1);
            if (newCap < 8) newCap = 8;
        }
        if (elemType == 0u) {
            arr = jit_array_rebuild(orig, arr, newCap, 0u, "array widen");
            arr->data[index] = value;
            if (index >= arr->size) arr->size = index + 1;
            return static_cast<void*>(arr->data);
        }
        arr = jit_array_rebuild(orig, arr, newCap, 255u, "array growth");
        arr->data[index] = value;
        jit_array_type_tags(arr)[index] = static_cast<uint8_t>(type);
        if (index >= arr->size) arr->size = index + 1;
        return static_cast<void*>(arr->data);
    }

    if (arr->size == 0 && index == 0) {
        arr->elemType = elemType;
        arr->data[0] = value;
        arr->size = 1;
        return static_cast<void*>(arr->data);
    }
    if (index == 0 && arr->size == 1) {
        arr->elemType = elemType;
        arr->data[0] = value;
        return static_cast<void*>(arr->data);
    }

    bool needGrow = index >= arr->capacity;
    bool transition = arr->elemType != 255u && arr->elemType != elemType &&
                      !(index == 0 && arr->size <= 1);
    if (needGrow || transition) {
        int64_t newCap = arr->capacity;
        if (needGrow) {
            if (newCap > (1ll << 40) || newCap <= 0) jit_raise_runtime_error("Array capacity overflow");
            int64_t doubled = newCap * 2;
            newCap = std::max<int64_t>(doubled, index + 1);
            if (newCap < 8) newCap = 8;
        }
        uint32_t targetType = transition ? 255u : arr->elemType;
        arr = jit_array_rebuild(orig, arr, newCap, targetType, "array growth");
    }
    arr->data[index] = value;
    if (arr->elemType == 255u) {
        jit_array_type_tags(arr)[index] = static_cast<uint8_t>(type);
    }
    if (index >= arr->size) {
        arr->size = index + 1;
    }
    return static_cast<void*>(arr->data);
}

extern "C" void* jit_index_assign_typed(void* container, int64_t containerType, int64_t key, int64_t keyType, int64_t value, int64_t valType) {
    JITExecutionGuard guard;
    if (containerType == 5) {
        return jit_array_set_typed(container, key, value, valType);
    }
    if (containerType == 6) {
        return jit_map_set_typed(container, key, value, keyType, valType);
    }
    jit_raise_index_assign_error();
    return nullptr;
}

extern "C" void* jit_array_set(void* dataPtr, int64_t index, int64_t value) {
    JITExecutionGuard guard;
    return jit_array_set_typed(dataPtr, index, value, 0);
}

extern "C" JITArrayGetResult jit_array_get(void* dataPtr, int64_t index) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data(dataPtr);
    if (!arr) return {0, 0};
    if (index < 0) index += arr->size;
    if (index >= 0 && index < arr->size) {
        return {jit_array_load_value(arr, index), static_cast<int64_t>(jit_array_elem_type(arr, index))};
    }
    return {0, 0};
}

/**
 * Return the number of elements in a JITArray.
 * Expects the data pointer (same as jit_alloc_array returns).
 */
extern "C" int64_t jit_array_size(void* dataPtr) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) return 0;
    return arr->size;
}

extern "C" JITArrayGetResult jit_array_pop(void* dataPtr) {
    JITExecutionGuard guard;
    if (!dataPtr) return {0, 0};
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) jit_raise_runtime_error("pop requires an array receiver");
    if (arr->size > 0) {
        arr->size--;
        return {jit_array_load_value(arr, arr->size),
                static_cast<int64_t>(jit_array_elem_type(arr, arr->size))};
    }
    return {0, 0};
}

extern "C" int64_t jit_array_remove(void* dataPtr, int64_t index) {
    JITExecutionGuard guard;
    if (!dataPtr) return 0;
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) jit_raise_runtime_error("remove requires an array receiver");
    if (index < 0) index += arr->size;
    if (index < 0 || index >= arr->size) return 0;
    bool mixed = arr->elemType == 255u;
    uint8_t* tags = mixed ? jit_array_type_tags(arr) : nullptr;
    for (int64_t i = index; i + 1 < arr->size; ++i) {
        jit_array_store_value(arr, i, jit_array_load_value(arr, i + 1));
        if (mixed) tags[i] = tags[i + 1];
    }
    arr->size--;
    return 1;
}

extern "C" int64_t jit_remove_value(int64_t container, int64_t type, int64_t key) {
    return jit_remove_value_typed(container, type, key, jit_detect_type(key));
}

extern "C" int64_t jit_remove_value_typed(int64_t container, int64_t type, int64_t key, int64_t keyType) {
    JITExecutionGuard guard;
    if (type == 5) {
        return jit_array_remove(reinterpret_cast<void*>(static_cast<intptr_t>(container)), key);
    }
    if (type == 6) {
        return jit_map_remove_key_typed(reinterpret_cast<void*>(static_cast<intptr_t>(container)), key, keyType);
    }
    return 0;
}


// Structure to track heap-allocated maps in JIT



extern "C" int64_t jit_len(void* ptr, int64_t type) {
    JITExecutionGuard guard;
    if (!ptr) return 0;
    if (type == 4) {
        JITString* s = jit_string_from_data_checked(ptr);
        return s ? s->length : 0;
    }
    if (type == 5) {
        JITArray* arr = jit_array_from_data_checked(ptr);
        return arr ? arr->size : 0;
    }
    if (type == 6) {
        JITMap* m = jit_map_from_entries_checked(ptr);
        return m ? m->size : 0;
    }
    uint64_t uval = reinterpret_cast<uint64_t>(ptr);
    if (jit_is_tracked_heap_ptr(uval, offsetof(JITArray, data))) {
        JITArray* rawArr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
        if (rawArr->magic == JIT_ARRAY_MAGIC) return jit_array_from_data(ptr)->size;
        JITString* s = (JITString*)((char*)ptr - offsetof(JITString, data));
        if (s->magic == JIT_STRING_MAGIC) return s->length;
        JITMap* rawMap = (JITMap*)((char*)ptr - offsetof(JITMap, entries));
        if (rawMap->magic == JIT_MAP_MAGIC) return jit_map_from_entries(ptr)->size;
    }
    return 0;
}

/**
 * Safely detect if key is a JITString pointer via GC/Shared region verification
 * before checking magic bytes (prevents faults on aligned integer keys such as 5242880).
 */
[[gnu::always_inline]] static inline bool jit_is_string_key(int64_t key) {
    if (key == 0) return false;
    uint64_t ukey = static_cast<uint64_t>(key);
    if (!jit_is_tracked_heap_ptr(ukey, offsetof(JITString, data))) return false;
    const JITString* s = reinterpret_cast<const JITString*>(ukey - offsetof(JITString, data));
    return s->magic == JIT_STRING_MAGIC;
}

extern "C" int64_t jit_detect_type(int64_t val) {
    JITExecutionGuard guard;
    if (val == 0) {
        return 0; // INT (0)
    }
    
    uint64_t uval = static_cast<uint64_t>(val);
    if (jit_is_tracked_heap_ptr(uval, offsetof(JITStruct, fields))) {
        const JITStruct* st = reinterpret_cast<const JITStruct*>(uval - offsetof(JITStruct, fields));
        if (st->magic == JIT_STRUCT_MAGIC) {
            return 7; // STRUCT tag
        }
    }
    if (!jit_is_tracked_heap_ptr(uval, offsetof(JITString, data))) {
        return 0; // JIT INT tag is 0
    }
    
    const JITString* sStr = reinterpret_cast<const JITString*>(uval - offsetof(JITString, data));
    if (sStr->magic == JIT_STRING_MAGIC) {
        return 4; // STRING tag is 4
    }

    const JITArray* sArr = reinterpret_cast<const JITArray*>(uval - offsetof(JITArray, data));
    if (sArr->magic == JIT_ARRAY_MAGIC) {
        return 5; // ARRAY tag is 5
    }

    const JITMap* sMap = reinterpret_cast<const JITMap*>(uval - offsetof(JITMap, entries));
    if (sMap->magic == JIT_MAP_MAGIC) {
        return 6; // MAP tag is 6
    }

    return 0; // Default to INT (0)
}

/**
 * FNV-1a hash for arbitrary byte sequences.
 */
static uint32_t jit_text_hash_cached(const JITString* s) {
    uint32_t cached = __atomic_load_n(const_cast<uint32_t*>(&s->padding), __ATOMIC_RELAXED);
    if (cached == 0) {
        cached = jitHashBytes32(s->data, static_cast<size_t>(s->length));
        __atomic_store_n(const_cast<uint32_t*>(&s->padding), cached, __ATOMIC_RELAXED);
    }
    return cached;
}

static bool jit_is_numeric_key_type(int64_t type) {
    return type == 0 || type == 1 || type == 2;
}

static double jit_numeric_key_double(int64_t key, int64_t keyType) {
    if (keyType == 1) {
        double d = 0.0;
        std::memcpy(&d, &key, sizeof(d));
        if (d == 0.0) d = 0.0;
        return d;
    }
    if (keyType == 2) return key != 0 ? 1.0 : 0.0;
    return static_cast<double>(key);
}

static uint64_t jit_hash_key_typed(int64_t key, int64_t keyType) {
    if (keyType == 4 && jit_is_string_key(key)) {
        const JITString* s = reinterpret_cast<const JITString*>(
            static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(key))) - offsetof(JITString, data));
        return static_cast<uint64_t>(jit_text_hash_cached(s));
    }
    return jitMapHashNonStringKey(key, keyType);
}

static bool jit_keys_equal_typed(int64_t a, int64_t aType, int64_t b, int64_t bType) {
    if (jit_is_numeric_key_type(aType) && jit_is_numeric_key_type(bType)) {
        return jit_numeric_key_double(a, aType) == jit_numeric_key_double(b, bType);
    }
    if (aType != bType) return false;
    if (aType == 4) {
        if (a == b) return true;
        const JITString* sa = reinterpret_cast<const JITString*>(
            static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(a))) - offsetof(JITString, data));
        const JITString* sb = reinterpret_cast<const JITString*>(
            static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(b))) - offsetof(JITString, data));
        if (sa->length != sb->length) return false;
        uint32_t ha = __atomic_load_n(const_cast<uint32_t*>(&sa->padding), __ATOMIC_RELAXED);
        uint32_t hb = __atomic_load_n(const_cast<uint32_t*>(&sb->padding), __ATOMIC_RELAXED);
        if (ha != 0 && hb != 0 && ha != hb) return false;
        return std::memcmp(sa->data, sb->data, static_cast<size_t>(sa->length)) == 0;
    }
    return a == b;
}

static int64_t jit_key_type_hint(int64_t key) {
    return jit_detect_type(key);
}

extern "C" uint64_t jit_value_hash(int64_t value, int64_t type);

[[maybe_unused]] static uint64_t jit_hash_key(int64_t key) {
    return jit_hash_key_typed(key, jit_key_type_hint(key));
}

[[maybe_unused]] static bool jit_keys_equal(int64_t a, int64_t b) {
    int64_t aType = jit_key_type_hint(a);
    int64_t bType = jit_key_type_hint(b);
    return jit_keys_equal_typed(a, aType, b, bType);
}

extern "C" void* jit_alloc_map(int64_t initial_capacity) {
    JITExecutionGuard guard;
    if (initial_capacity < 0) initial_capacity = 0;
    if (initial_capacity > (1ll << 32)) jit_raise_runtime_error("Map capacity exceeds addressable memory");
    int64_t desired = initial_capacity == 0 ? 1 : initial_capacity;
    int64_t cap = 1;
    while (cap * 4 < desired * 5) cap *= 2;

    size_t totalBytes = sizeof(JITMap) + (cap - 1) * sizeof(JITMapEntry);
    void* mem = jit_gc_alloc(totalBytes, "map");

    JITMap* map = static_cast<JITMap*>(mem);
    map->magic = JIT_MAP_MAGIC;
    map->padding = 0;
    map->capacity = cap;
    map->size = 0;
    return static_cast<void*>(map->entries);
}

std::atomic<const JitMapJsonInfo*> g_jitMapJsonEntries[JIT_MAP_JSON_MAX_ENTRIES] = {};
static std::mutex g_jitMapJsonMutex;
static uint32_t g_jitMapJsonNextId = 1;

static void appendJsonEscapedKey(std::string& out, const char* text, size_t length) {
    static constexpr char hex[] = "0123456789abcdef";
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

static bool isValidHeaderNameText(const char* data, size_t length) {
    if (length == 0) return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = static_cast<unsigned char>(data[i]);
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9');
        if (!ok) {
            switch (c) {
                case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
                case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~':
                    ok = true;
                    break;
                default:
                    break;
            }
        }
        if (!ok) return false;
    }
    return true;
}

static bool isValidHeaderValueText(const char* data, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = static_cast<unsigned char>(data[i]);
        if (c == 0x7F) return false;
        if (c < 0x20 && c != '\t') return false;
    }
    return true;
}

uint32_t jit_register_map_literal_template_json(const JitMapLiteralTemplate* tpl) {
    if (!tpl || tpl->count == 0 || tpl->count > tpl->capacity) return 0;
    struct SortKey {
        uint32_t slot;
        const char* data;
        size_t length;
        int64_t keyPtr;
        int64_t constantValue;
        int8_t constantType;
        int8_t dynamicIndex;
    };
    std::vector<SortKey> temp;
    temp.reserve(tpl->count);
    bool allConstantHeaders = true;
    for (uint32_t i = 0; i < tpl->count; ++i) {
        const JitMapLiteralEntry& entry = tpl->entries[i];
        const JITString* s = reinterpret_cast<const JITString*>(
            static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(entry.key))) -
            offsetof(JITString, data));
        temp.push_back({entry.slot, s->data, static_cast<size_t>(s->length), entry.key,
                        entry.constantValue, entry.constantType, entry.dynamicIndex});
        if (entry.dynamicIndex >= 0 || entry.constantType != 4) {
            allConstantHeaders = false;
        } else {
            if (!isValidHeaderNameText(s->data, static_cast<size_t>(s->length))) {
                allConstantHeaders = false;
            } else {
                const JITString* vs = reinterpret_cast<const JITString*>(
                    static_cast<const char*>(
                        reinterpret_cast<const void*>(static_cast<intptr_t>(entry.constantValue))) -
                    offsetof(JITString, data));
                if (vs->magic != JIT_STRING_MAGIC ||
                    !isValidHeaderValueText(vs->data, static_cast<size_t>(vs->length))) {
                    allConstantHeaders = false;
                }
            }
        }
    }
    std::sort(temp.begin(), temp.end(), [](const SortKey& a, const SortKey& b) {
        size_t common = a.length < b.length ? a.length : b.length;
        for (size_t i = 0; i < common; ++i) {
            unsigned char ca = static_cast<unsigned char>(a.data[i]);
            unsigned char cb = static_cast<unsigned char>(b.data[i]);
            if (ca != cb) return ca < cb;
        }
        return a.length < b.length;
    });
    auto info = std::make_shared<JitMapJsonInfo>();
    info->count = tpl->count;
    info->allConstantStringHeaders = allConstantHeaders;
    info->fields.reserve(tpl->count);
    for (size_t idx = 0; idx < temp.size(); ++idx) {
        const SortKey& key = temp[idx];
        JitMapJsonField field{};
        field.slot = key.slot;
        field.keyOffset = static_cast<uint32_t>(info->keys.size());
        if (idx > 0) info->keys += ", ";
        appendJsonEscapedKey(info->keys, key.data, key.length);
        info->keys += ": ";
        field.keyLength = static_cast<uint32_t>(info->keys.size()) - field.keyOffset;
        field.key = key.keyPtr;
        field.constantValue = key.constantValue;
        info->fields.push_back(field);
    }
    std::lock_guard<std::mutex> lock(g_jitMapJsonMutex);
    if (g_jitMapJsonNextId >= JIT_MAP_JSON_MAX_ENTRIES) return 0;
    uint32_t id = g_jitMapJsonNextId++;
    g_jitMapJsonEntries[id].store(info.get(), std::memory_order_release);
    static std::vector<std::shared_ptr<JitMapJsonInfo>> keepAlive;
    keepAlive.push_back(std::move(info));
    return id;
}

[[gnu::always_inline]] static inline void copyMapTemplateImage(void* destination,
                                                                 const void* source,
                                                                 size_t length) {
    unsigned char* dst = static_cast<unsigned char*>(destination);
    const unsigned char* src = static_cast<const unsigned char*>(source);
    if (length > 128) {
        std::memcpy(destination, source, length);
        return;
    }
    if (length == sizeof(JITMap) + sizeof(JITMapEntry) * 0) {
        std::memcpy(dst, src, 32);
        std::memcpy(dst + 32, src + 32, 16);
        return;
    }
    if (length == sizeof(JITMap) + sizeof(JITMapEntry) * 1) {
        std::memcpy(dst, src, 32);
        std::memcpy(dst + 32, src + 32, 32);
        std::memcpy(dst + 64, src + 64, 8);
        return;
    }
    if (length == sizeof(JITMap) + sizeof(JITMapEntry) * 3) {
        std::memcpy(dst, src, 32);
        std::memcpy(dst + 32, src + 32, 32);
        std::memcpy(dst + 64, src + 64, 32);
        std::memcpy(dst + 96, src + 96, 16);
        std::memcpy(dst + 112, src + 112, 8);
        return;
    }
    size_t offset = 0;
    while (offset + 32 <= length) {
        std::memcpy(dst + offset, src + offset, 32);
        offset += 32;
    }
    if (offset + 16 <= length) {
        std::memcpy(dst + offset, src + offset, 16);
        std::memcpy(dst + length - 16, src + length - 16, 16);
        return;
    }
    if (offset + 8 <= length) {
        std::memcpy(dst + offset, src + offset, 8);
        std::memcpy(dst + length - 8, src + length - 8, 8);
        return;
    }
    if (offset + 4 <= length) {
        std::memcpy(dst + offset, src + offset, 4);
        std::memcpy(dst + length - 4, src + length - 4, 4);
        return;
    }
    if (offset + 2 <= length) {
        std::memcpy(dst + offset, src + offset, 2);
        std::memcpy(dst + length - 2, src + length - 2, 2);
        return;
    }
    if (offset < length) dst[offset] = src[offset];
}

[[gnu::always_inline]] static inline void* jitMapCreateFromTemplateImage(
    const JitMapLiteralTemplate* tpl,
    bool hasValue0, int64_t value0, int64_t type0,
    bool hasValue1, int64_t value1, int64_t type1) {
    if (!tpl || !tpl->mapImage || tpl->capacity == 0 || tpl->count > tpl->capacity) {
        jit_raise_runtime_error("Invalid map literal template");
    }
    const size_t totalBytes = tpl->reserved != 0 ? tpl->reserved
        : sizeof(JITMap) + static_cast<size_t>(tpl->capacity - 1) * sizeof(JITMapEntry);
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_raise_runtime_error("Out of memory while allocating map");
    copyMapTemplateImage(mem, tpl->mapImage, totalBytes);
    JITMap* map = static_cast<JITMap*>(mem);
    map->padding |= JIT_MAP_REF_FLAG;
    if (hasValue0) {
        JITMapEntry& entry = map->entries[tpl->dynamicSlot0];
        entry.value = value0;
        entry.valType = static_cast<int8_t>(type0);
    }
    if (hasValue1) {
        JITMapEntry& entry = map->entries[tpl->dynamicSlot1];
        entry.value = value1;
        entry.valType = static_cast<int8_t>(type1);
    }
    return static_cast<void*>(map->entries);
}

extern "C" void* jit_map_create_const_template(const void* templatePtr) {
    JITExecutionGuard guard;
    return jitMapCreateFromTemplateImage(
        static_cast<const JitMapLiteralTemplate*>(templatePtr), false, 0, 3, false, 0, 3);
}

extern "C" void* jit_map_create_template1(const void* templatePtr, int64_t value0, int64_t type0) {
    JITExecutionGuard guard;
    return jitMapCreateFromTemplateImage(
        static_cast<const JitMapLiteralTemplate*>(templatePtr), true, value0, type0, false, 0, 3);
}

extern "C" void* jit_map_create_template2(const void* templatePtr,
                                          int64_t value0, int64_t type0,
                                          int64_t value1, int64_t type1) {
    JITExecutionGuard guard;
    return jitMapCreateFromTemplateImage(
        static_cast<const JitMapLiteralTemplate*>(templatePtr), true, value0, type0, true, value1, type1);
}

/**
 * Resize map to double capacity and rehash all occupied entries.
 * Returns pointer to the new map.
 */
static void* jit_map_resize(JITMap* old) {
    if (old->capacity > (1ll << 33)) jit_raise_runtime_error("Map capacity overflow");
    int64_t newCap = old->capacity * 2;
    size_t totalBytes = sizeof(JITMap) + (newCap - 1) * sizeof(JITMapEntry);
    void* mem = jit_gc_alloc(totalBytes, "map growth");

    JITMap* newMap = static_cast<JITMap*>(mem);
    newMap->magic = JIT_MAP_MAGIC;
    newMap->padding = old->padding & JIT_MAP_REF_FLAG;
    newMap->capacity = newCap;
    newMap->size = 0;

    // Rehash all occupied entries from old map preserving type tags
    for (int64_t i = 0; i < old->capacity; ++i) {
        if (old->entries[i].state == 1) {
            uint64_t hash = old->entries[i].hash != 0 ? static_cast<uint64_t>(old->entries[i].hash)
                                                      : jit_hash_key_typed(old->entries[i].key, old->entries[i].keyType);
            int64_t idx = hash & (newCap - 1);
            while (newMap->entries[idx].state == 1) {
                idx = (idx + 1) & (newCap - 1);
            }
            newMap->entries[idx].key = old->entries[i].key;
            newMap->entries[idx].value = old->entries[i].value;
            newMap->entries[idx].state = 1;
            newMap->entries[idx].keyType = old->entries[i].keyType;
            newMap->entries[idx].valType = old->entries[i].valType;
            newMap->entries[idx].hash = static_cast<uint32_t>(hash);
            newMap->size++;
        }
    }
    int64_t oldCap = old->capacity;
    old->size = -1;
    old->entries[0].state = 0;
    old->entries[0].key = reinterpret_cast<int64_t>(newMap->entries);
    old->entries[0].value = 0;
    old->entries[0].keyType = 0;
    old->entries[0].valType = 0;
    if (oldCap > 1) {
        std::memset(&old->entries[1], 0, static_cast<size_t>(oldCap - 1) * sizeof(JITMapEntry));
    }
    return static_cast<void*>(newMap);
}

/**
 * Insert or update a typed key-value pair. Returns the (possibly new) map pointer.
 */
extern "C" void* jit_map_set_typed(void* entriesPtr, int64_t key, int64_t value, int64_t keyType, int64_t valType) {
    JITExecutionGuard guard;
    if (!entriesPtr) return nullptr;
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map assignment requires a map receiver");
    JITMap* orig = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    map->padding &= JIT_MAP_REF_FLAG;
    if (keyType == 4 || keyType == 5 || keyType == 6 || keyType == 7 || keyType == 10 ||
        valType == 4 || valType == 5 || valType == 6 || valType == 7 || valType == 10) {
        map->padding |= JIT_MAP_REF_FLAG;
    }

