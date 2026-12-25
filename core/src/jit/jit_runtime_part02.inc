extern "C" JITValueResult jit_value_to_float(int64_t val, int64_t type) {
    JITExecutionGuard guard;
    double result = 0.0;
    const char* error = nullptr;
    switch (type) {
        case 0:
            result = static_cast<double>(val);
            break;
        case 1:
            std::memcpy(&result, &val, sizeof(result));
            break;
        case 2:
            result = val ? 1.0 : 0.0;
            break;
        case 3:
            error = "Cannot convert nil to float";
            break;
        case 4: {
            const char* data = nullptr;
            size_t length = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(val)), data, length);
            if (!data || length == 0) {
                error = "Cannot convert empty or invalid string to float";
                break;
            }
            std::string text(data, length);
            double parsed = 0.0;
            if (!nevaarize::stdio_io::parseDoubleStrict(text, parsed)) {
                error = "Invalid float string";
            } else {
                result = parsed;
            }
            break;
        }
        default:
            error = "Unsupported value type for float conversion";
            break;
    }
    if (error) {
        jit_raise_runtime_error(error);
    }
    int64_t bits = 0;
    std::memcpy(&bits, &result, sizeof(bits));
    return {reinterpret_cast<void*>(static_cast<intptr_t>(bits)), 1};
}

static void* jit_alloc_string_uninit(int64_t len) {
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

extern "C" void* jit_value_to_string(int64_t val, int64_t type) {
    JITExecutionGuard guard;
    if (type == 4) {
        return reinterpret_cast<void*>(static_cast<intptr_t>(val));
    }
    void* result = nullptr;
    if (type == 0) {
        char digits[24];
        size_t pos = sizeof(digits);
        bool negative = val < 0;
        uint64_t magnitude = negative ? (~static_cast<uint64_t>(val) + 1ULL)
                                      : static_cast<uint64_t>(val);
        do {
            digits[--pos] = static_cast<char>('0' + (magnitude % 10));
            magnitude /= 10;
        } while (magnitude != 0);
        if (negative && pos > 0) digits[--pos] = '-';
        size_t len = sizeof(digits) - pos;
        result = jit_alloc_string_uninit(static_cast<int64_t>(len));
        std::memcpy(result, digits + pos, len);
    } else if (type == 2) {
        const char* text = val ? "true" : "false";
        size_t len = val ? 4 : 5;
        result = jit_alloc_string_uninit(static_cast<int64_t>(len));
        std::memcpy(result, text, len);
    } else if (type == 3) {
        result = jit_alloc_string_uninit(3);
        std::memcpy(result, "nil", 3);
    } else {
        std::string out;
        std::unordered_set<uint64_t> active;
        appendTypedText(val, type, out, 0, active);
        result = jit_alloc_string_uninit(static_cast<int64_t>(out.size()));
        if (!out.empty()) std::memcpy(result, out.data(), out.size());
    }
    return result;
}


// Immortal compile-time string pool backed by SharedMemoryRegion (survives GC and worker threads)
static std::mutex g_immortalStringMutex;
static std::unordered_map<std::string, void*> g_immortalStringPool;
static bool g_immortalLogActive = false;
static std::vector<std::string> g_immortalLog;

void jit_immortal_log_begin() {
    std::lock_guard<std::mutex> lock(g_immortalStringMutex);
    g_immortalLog.clear();
    g_immortalLogActive = true;
}

std::vector<std::string> jit_immortal_log_end() {
    std::lock_guard<std::mutex> lock(g_immortalStringMutex);
    g_immortalLogActive = false;
    std::vector<std::string> out = std::move(g_immortalLog);
    g_immortalLog.clear();
    return out;
}

NEVAARIZE_HOT_CODE size_t jit_immortal_pool_size() {
    std::lock_guard<std::mutex> lock(g_immortalStringMutex);
    return g_immortalStringPool.size();
}

NEVAARIZE_HOT_CODE size_t jit_permanent_arena_used_bytes() {
    return nevaarize::SharedMemoryRegion::instance().permanentArenaUsedBytes();
}

static NEVAARIZE_HOT_CODE void* jit_alloc_immortal_string_impl(const std::string& text) {
    {
        std::lock_guard<std::mutex> lock(g_immortalStringMutex);
        auto it = g_immortalStringPool.find(text);
        if (it != g_immortalStringPool.end()) {
            return it->second;
        }
    }
    size_t len = text.size();
    if (len >= (1ull << 62)) return nullptr;
    size_t totalBytes = offsetof(JITString, data) + len + 1;
    void* mem = nevaarize::allocateShared(totalBytes);
    if (!mem) return nullptr;

    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = static_cast<int64_t>(len);
    str->length = static_cast<int64_t>(len);
    if (len > 0) {
        std::memcpy(str->data, text.data(), len);
    }
    str->data[len] = '\0';

    std::lock_guard<std::mutex> lock(g_immortalStringMutex);
    auto [it, inserted] = g_immortalStringPool.emplace(text, static_cast<void*>(str->data));
    if (inserted && g_immortalLogActive && g_immortalLog.size() < 4096) {
        g_immortalLog.push_back(text);
    }
    return it->second;
}

NEVAARIZE_HOT_CODE void* jit_alloc_immortal_string(const std::string& text) {
    return jit_alloc_immortal_string_impl(text);
}

NEVAARIZE_HOT_CODE void* jit_replay_immortal_string_raw(const char* data, size_t len) {
    if (len >= (1ull << 62)) return nullptr;
    if (len > 0 && !data) return nullptr;
    size_t totalBytes = offsetof(JITString, data) + len + 1;
    void* mem = nevaarize::allocateShared(totalBytes);
    if (!mem) return nullptr;
    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = static_cast<int64_t>(len);
    str->length = static_cast<int64_t>(len);
    if (len > 0) std::memcpy(str->data, data, len);
    str->data[len] = '\0';
    return static_cast<void*>(str->data);
}

NEVAARIZE_HOT_CODE void* jit_replay_immortal_string(const std::string& text) {
    return jit_replay_immortal_string_raw(text.data(), text.size());
}

NEVAARIZE_HOT_CODE void* jit_alloc_immortal_string(const char* text) {
    std::string copy(text ? text : "");
    return jit_alloc_immortal_string_impl(copy);
}

extern "C" void jit_enter_call() {
    jit_call_depth++;
    uintptr_t frameAddr = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    if ((jit_stack_limit_low != 0 && frameAddr <= jit_stack_limit_low) ||
        jit_call_depth > jit_dynamic_max_depth) {
        JITExecutionGuard guard;
        jit_call_depth--;
        void* err = jit_alloc_immortal_string("Maximum call stack depth exceeded");
        jit_throw_from_runtime(reinterpret_cast<int64_t>(err), 4);
    }
}

extern "C" void jit_exit_call() {
    if (jit_call_depth > 0) {
        jit_call_depth--;
    }
}

extern "C" [[noreturn]] void jit_call_depth_overflow() {
    JITExecutionGuard guard;
    if (jit_call_depth > 0) {
        jit_call_depth--;
    }
    void* err = jit_alloc_immortal_string("Maximum call stack depth exceeded");
    jit_throw_from_runtime(reinterpret_cast<int64_t>(err), 4);
    std::abort();
}

int64_t jit_call_depth_tls_offset() {
    uintptr_t address = reinterpret_cast<uintptr_t>(&jit_call_depth);
    uintptr_t threadPointer = reinterpret_cast<uintptr_t>(__builtin_thread_pointer());
    return static_cast<int64_t>(address - threadPointer);
}

int64_t jit_dynamic_max_depth_tls_offset() {
    uintptr_t address = reinterpret_cast<uintptr_t>(&jit_dynamic_max_depth);
    uintptr_t threadPointer = reinterpret_cast<uintptr_t>(__builtin_thread_pointer());
    return static_cast<int64_t>(address - threadPointer);
}

int64_t jit_stack_limit_low_tls_offset() {
    uintptr_t address = reinterpret_cast<uintptr_t>(&jit_stack_limit_low);
    uintptr_t threadPointer = reinterpret_cast<uintptr_t>(__builtin_thread_pointer());
    return static_cast<int64_t>(address - threadPointer);
}

// Structure to track heap-allocated arrays in JIT
// Trailing elemTypes byte array follows data[capacity] inside the same GC allocation.





extern "C" void* jit_alloc_array(int64_t size) {
    JITExecutionGuard guard;
    if (size < 0) jit_raise_runtime_error("Array size cannot be negative");
    if (size > (1ll << 40)) jit_raise_runtime_error("Array size exceeds addressable memory");
    int64_t capacity = size > 8 ? size : 8;
    size_t totalBytes = jit_array_alloc_bytes(capacity, 0u);

    void* mem = jit_gc_alloc(totalBytes, "array");

    JITArray* arr = static_cast<JITArray*>(mem);
    arr->magic = JIT_ARRAY_MAGIC;
    arr->elemType = 0; // Default: INT (0), homogeneous without per-element tags.
    arr->capacity = capacity;
    arr->size = size;
    return static_cast<void*>(arr->data);
}

extern "C" void* jit_alloc_empty_array() {
    JITExecutionGuard guard;
    constexpr int64_t capacity = 128;
    constexpr uint32_t type = JIT_ARRAY_PACKED_INT;
    size_t totalBytes = jit_array_alloc_bytes(capacity, type);
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_gc_alloc_failed(totalBytes, "array");
    JITArray* arr = static_cast<JITArray*>(mem);
    arr->magic = JIT_ARRAY_MAGIC;
    arr->elemType = type;
    arr->capacity = capacity;
    arr->size = 0;
    return static_cast<void*>(arr->data);
}

extern "C" void* jit_alloc_empty_map() {
    JITExecutionGuard guard;
    size_t totalBytes = sizeof(JITMap);
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_gc_alloc_failed(totalBytes, "map");
    std::memset(mem, 0, totalBytes);
    JITMap* map = static_cast<JITMap*>(mem);
    map->magic = JIT_MAP_MAGIC;
    map->padding = 0;
    map->capacity = 1;
    map->size = 0;
    return static_cast<void*>(map->entries);
}

extern "C" void* jit_alloc_typed_array(int64_t size, int64_t elemType) {
    JITExecutionGuard guard;
    if (size < 0) jit_raise_runtime_error("Array size cannot be negative");
    if (size > (1ll << 40)) jit_raise_runtime_error("Array size exceeds addressable memory");
    int64_t capacity = size > 8 ? size : 8;
    uint32_t type = static_cast<uint32_t>(elemType);
    if (size == 0 && type == 0u) {
        type = JIT_ARRAY_PACKED_INT;
        capacity = 128;
    }
    size_t totalBytes = jit_array_alloc_bytes(capacity, type);

    void* mem = nullptr;
    if (size == 0) {
        mem = jitGC.allocateDeferredNoZero(totalBytes);
        if (!mem) jit_gc_alloc_failed(totalBytes, "array");
    } else {
        mem = jit_gc_alloc(totalBytes, "array");
    }
    JITArray* arr = static_cast<JITArray*>(mem);
    arr->magic = JIT_ARRAY_MAGIC;
    arr->elemType = type;
    arr->capacity = capacity;
    arr->size = size;
    return static_cast<void*>(arr->data);
}

extern "C" void* jit_alloc_typed_array_uninit(int64_t size, int64_t elemType) {
    JITExecutionGuard guard;
    if (size < 0) jit_raise_runtime_error("Array size cannot be negative");
    if (size > (1ll << 40)) jit_raise_runtime_error("Array size exceeds addressable memory");
    int64_t capacity = size > 8 ? size : 8;
    uint32_t type = static_cast<uint32_t>(elemType);
    if (size == 0 && type == 0u) type = JIT_ARRAY_PACKED_INT;
    size_t totalBytes = jit_array_alloc_bytes(capacity, type);
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_gc_alloc_failed(totalBytes, "array");
    JITArray* arr = static_cast<JITArray*>(mem);
    arr->magic = JIT_ARRAY_MAGIC;
    arr->elemType = type;
    arr->capacity = capacity;
    arr->size = size;
    return static_cast<void*>(arr->data);
}

void* jit_try_alloc_typed_array(int64_t size, int64_t elemType) {
    if (size < 0 || size > (1ll << 40)) return nullptr;
    int64_t capacity = size > 8 ? size : 8;
    uint32_t type = static_cast<uint32_t>(elemType);
    if (size == 0 && type == 0u) type = JIT_ARRAY_PACKED_INT;
    size_t totalBytes = jit_array_alloc_bytes(capacity, type);
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) return nullptr;
    JITArray* arr = static_cast<JITArray*>(mem);
    arr->magic = JIT_ARRAY_MAGIC;
    arr->elemType = type;
    arr->capacity = capacity;
    arr->size = size;
    return static_cast<void*>(arr->data);
}

void* jit_try_alloc_map(int64_t initialCapacity) {
    if (initialCapacity < 0 || initialCapacity > (1ll << 32)) return nullptr;
    int64_t cap = 8;
    while (cap < initialCapacity * 2 && cap < (1ll << 32)) cap <<= 1;
    if (cap > (1ll << 32)) return nullptr;
    size_t totalBytes = sizeof(JITMap) + static_cast<size_t>(cap - 1) * sizeof(JITMapEntry);
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) return nullptr;
    JITMap* map = static_cast<JITMap*>(mem);
    map->magic = JIT_MAP_MAGIC;
    map->padding = 0;
    map->capacity = cap;
    map->size = 0;
    return static_cast<void*>(map->entries);
}

extern "C" void jit_print_value_no_newline(int64_t val, int64_t type) {
    JITExecutionGuard guard;
    switch (type) {
        case 0: // INT
            nevaarize::console::out << val;
            break;
        case 1: { // FLOAT
            double d = 0.0;
            std::memcpy(&d, &val, sizeof(d));
            if (jit_is_whole_printable_double(d)) {
                nevaarize::console::out << nevaarize::stdio_io::formatDoubleFixed1(d);
            } else {
                nevaarize::console::out << nevaarize::stdio_io::formatDoubleDefault(d);
            }
            break;
        }
        case 2: // BOOL
            nevaarize::console::out << (val ? 1 : 0);
            break;
        case 3: // NIL
            nevaarize::console::out << "nil";
            break;
        case 4: { // STRING
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                nevaarize::console::out << "nil";
                break;
            }
            JITString* str = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
            if (str->length > 0) {
                nevaarize::console::out.write(str->data, static_cast<size_t>(str->length));
            }
            break;
        }
        case 5: // ARRAY
            jit_render_top(val, 5);
            break;
        case 6: // MAP
            jit_render_top(val, 6);
            break;
        case 7: { // STRUCT
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                nevaarize::console::out << "nil";
            } else {
                nevaarize::console::out << "[Struct at " << dataPtr << "]";
            }
            break;
        }
        default:
            nevaarize::console::out << val;
            break;
    }
    nevaarize::console::out.flush();
}

extern "C" void jit_repl_print_result(int64_t val, int64_t type) {
    JITExecutionGuard guard;
    switch (type) {
        case 0: // INT
            nevaarize::console::out << val << nevaarize::console::endl;
            break;
            
        case 1: { // FLOAT
            double d;
            std::memcpy(&d, &val, sizeof(d));
            if (jit_is_whole_printable_double(d)) {
                nevaarize::console::out << nevaarize::stdio_io::formatDoubleFixed1(d);
            } else {
                nevaarize::console::out << nevaarize::stdio_io::formatDoubleDefault(d);
            }
            nevaarize::console::out << '\n';
            nevaarize::console::out.flush();
            break;
        }
            
        case 2: // BOOL
            nevaarize::console::out << (val ? "true" : "false") << nevaarize::console::endl;
            break;
            
        case 3: // NIL
            nevaarize::console::out << "nil" << nevaarize::console::endl;
            break;
            
        case 4: { // STRING
            void* dataPtr = reinterpret_cast<void*>(val);
            JITString* str = jit_string_from_data_checked(dataPtr);
            if (!str) {
                nevaarize::console::out << "nil" << nevaarize::console::endl;
                break;
            }
            nevaarize::console::out << "\"" << std::string(str->data, str->length) << "\"" << nevaarize::console::endl;
            break;
        }
            
        case 5: { // ARRAY
            void* dataPtr = reinterpret_cast<void*>(val);
            JITArray* arr = jit_array_from_data_checked(dataPtr);
            if (!arr) {
                nevaarize::console::out << "nil" << nevaarize::console::endl;
                break;
            }
            nevaarize::console::out << "[";
            for (int64_t i = 0; i < arr->size; ++i) {
                if (i > 0) nevaarize::console::out << ", ";
                int64_t elemVal = jit_array_load_value(arr, i);
                uint8_t et = jit_array_elem_type(arr, i);
                if (et == 0) {
                    nevaarize::console::out << elemVal;
                } else if (et == 1) {
                    double d;
                    std::memcpy(&d, &elemVal, sizeof(d));
                    if (jit_is_whole_printable_double(d)) {
                        nevaarize::console::out << nevaarize::stdio_io::formatDoubleFixed1(d);
                    } else {
                        nevaarize::console::out << nevaarize::stdio_io::formatDoubleDefault(d);
                    }
                } else if (et == 2) {
                    nevaarize::console::out << (elemVal ? "true" : "false");
                } else if (et == 3) {
                    nevaarize::console::out << "nil";
                } else if (et == 4) {
                    void* strPtr = reinterpret_cast<void*>(elemVal);
                    JITString* s = jit_string_from_data_checked(strPtr);
                    if (s) {
                        nevaarize::console::out << "\"" << std::string(s->data, s->length) << "\"";
                    } else {
                        nevaarize::console::out << "nil";
                    }
                } else {
                    nevaarize::console::out << elemVal;
                }
            }
            nevaarize::console::out << "]" << nevaarize::console::endl;
            break;
        }
            
        case 6: { // MAP
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                nevaarize::console::out << "nil" << nevaarize::console::endl;
            } else {
                nevaarize::console::out << "[Map at " << dataPtr << "]" << nevaarize::console::endl;
            }
            break;
        }

        case 7: { // STRUCT
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                nevaarize::console::out << "nil" << nevaarize::console::endl;
            } else {
                nevaarize::console::out << "[Struct at " << dataPtr << "]" << nevaarize::console::endl;
            }
            break;
        }
            
        default:
            nevaarize::console::out << val << nevaarize::console::endl;
            break;
    }
}

static std::mutex g_structMetaMutex;
static std::vector<std::unordered_map<std::string, int32_t>> g_structFieldMaps(1);
static std::unordered_map<std::string, std::unique_ptr<std::string>> g_internedFieldNames;

int64_t jit_register_struct_meta(const std::vector<std::string>& fieldNames) {
    std::lock_guard<std::mutex> lock(g_structMetaMutex);
    int64_t id = static_cast<int64_t>(g_structFieldMaps.size());
    std::unordered_map<std::string, int32_t> fieldMap;
    for (size_t i = 0; i < fieldNames.size(); ++i) {
        fieldMap[fieldNames[i]] = static_cast<int32_t>(i * sizeof(JITStructField));
    }
    g_structFieldMaps.push_back(std::move(fieldMap));
    return id;
}

const char* jit_intern_field_name(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_structMetaMutex);
    auto it = g_internedFieldNames.find(name);
    if (it != g_internedFieldNames.end()) return it->second->c_str();
    auto persistent = std::make_unique<std::string>(name);
    const char* cstr = persistent->c_str();
    g_internedFieldNames.emplace(name, std::move(persistent));
    return cstr;
}

extern "C" int64_t jit_struct_get_field_offset(void* fieldsPtr, const char* fieldName) {
    JITExecutionGuard guard;
    if (!fieldsPtr || !fieldName) {
        jit_raise_runtime_error("Invalid struct member access on nil");
    }
    JITStruct* st = jit_struct_from_fields_checked(fieldsPtr);
    if (!st) {
        jit_raise_runtime_error("Member access target is not a struct");
    }
    int64_t structId = st->reserved;
    int64_t offset = 0;
    int errorKind = 0;
    {
        std::lock_guard<std::mutex> lock(g_structMetaMutex);
        if (structId <= 0 || static_cast<size_t>(structId) >= g_structFieldMaps.size()) {
            errorKind = 1;
        } else {
            const auto& fmap = g_structFieldMaps[static_cast<size_t>(structId)];
            auto it = fmap.find(fieldName);
            if (it == fmap.end()) {
                errorKind = 2;
            } else {
                offset = it->second;
            }
        }
    }
    if (errorKind == 1) jit_raise_runtime_error("Unknown struct metadata descriptor");
    if (errorKind == 2) {
        char message[160];
        size_t pos = 0;
        auto append = [&](const char* text) {
            while (text && *text && pos + 1 < sizeof(message)) message[pos++] = *text++;
        };
        append("Unknown struct field: ");
        append(fieldName);
        message[pos] = '\0';
        jit_raise_runtime_error(message);
    }
    return offset;
}

extern "C" void* jit_struct_get_field_ptr(void* fieldsPtr, const char* fieldName) {
    int64_t off = jit_struct_get_field_offset(fieldsPtr, fieldName);
    return static_cast<char*>(fieldsPtr) + off;
}

extern "C" void* jit_alloc_struct_typed(int64_t numFields, int64_t structId) {
    JITExecutionGuard guard;
    if (numFields < 0) jit_raise_runtime_error("Struct field count cannot be negative");
    if (numFields > (1ll << 32)) jit_raise_runtime_error("Struct field count exceeds limit");
    size_t count = static_cast<size_t>(numFields > 0 ? numFields : 1);
    size_t totalBytes = sizeof(JITStruct) + (count - 1) * sizeof(JITStructField);
    
    void* mem = jit_gc_alloc(totalBytes, "struct");
    
    JITStruct* st = static_cast<JITStruct*>(mem);
    st->magic = JIT_STRUCT_MAGIC;
    st->numFields = static_cast<uint32_t>(numFields);
    st->reserved = structId;
    for (size_t i = 0; i < count; ++i) {
        st->fields[i].value = 0;
        st->fields[i].type = 0;
    }
    return static_cast<void*>(st->fields);
}

extern "C" void* jit_alloc_struct(int64_t numFields) {
    JITExecutionGuard guard;
    return jit_alloc_struct_typed(numFields, 0);
}

extern "C" int64_t jit_array_get_type(void* dataPtr) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) return 0;
    return static_cast<int64_t>(arr->elemType);
}

static inline bool jit_fits_i32(int64_t value) {
    return value >= -2147483648LL && value <= 2147483647LL;
}

static JITArray* jit_array_rebuild(JITArray* orig, JITArray* arr, int64_t newCap,
                                   uint32_t newElemType, const char* context) {
    int64_t oldSize = arr->size;
    uint32_t oldType = arr->elemType;
    size_t newBytes = jit_array_alloc_bytes(newCap, newElemType);
    void* newMem = jitGC.allocateDeferredNoZero(newBytes);
    if (!newMem) newMem = jit_gc_alloc(newBytes, context);
    JITArray* newArr = static_cast<JITArray*>(newMem);
    newArr->magic = arr->magic;
    newArr->elemType = newElemType;
    newArr->capacity = newCap;
    newArr->size = oldSize;
    if (oldSize > 0) {
        if (newElemType == JIT_ARRAY_PACKED_INT) {
            int32_t* dst = reinterpret_cast<int32_t*>(newArr->data);
            if (oldType == JIT_ARRAY_PACKED_INT) {
                std::memcpy(dst, arr->data, static_cast<size_t>(oldSize) * sizeof(int32_t));
            } else {
                for (int64_t i = 0; i < oldSize; ++i) dst[i] = static_cast<int32_t>(arr->data[i]);
            }
        } else if (oldType == JIT_ARRAY_PACKED_INT) {
            const int32_t* src = reinterpret_cast<const int32_t*>(arr->data);
            for (int64_t i = 0; i < oldSize; ++i) newArr->data[i] = static_cast<int64_t>(src[i]);
            if (newElemType == 255u) {
                std::memset(jit_array_type_tags(newArr), 0, static_cast<size_t>(oldSize));
            }
        } else {
            std::memcpy(newArr->data, arr->data, static_cast<size_t>(oldSize) * sizeof(int64_t));
            if (newElemType == 255u) {
                uint8_t* dstTags = jit_array_type_tags(newArr);
                if (oldType == 255u) {
                    std::memcpy(dstTags, jit_array_type_tags(arr), static_cast<size_t>(oldSize));
                } else {
                    std::memset(dstTags, static_cast<uint8_t>(oldType), static_cast<size_t>(oldSize));
                }
            }
        }
    }
    arr->size = -1;
    arr->data[0] = reinterpret_cast<int64_t>(newArr->data);
    if (orig != arr && orig->magic == JIT_ARRAY_MAGIC && orig->size < 0) {
        orig->data[0] = reinterpret_cast<int64_t>(newArr->data);
    }
    return newArr;
}

extern "C" void* jit_array_reserve_append(void* dataPtr, int64_t additional) {
    JITExecutionGuard guard;
    if (!dataPtr || additional <= 0) return dataPtr;
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) return dataPtr;
    JITArray* orig = reinterpret_cast<JITArray*>(static_cast<char*>(dataPtr) - offsetof(JITArray, data));
    if (additional > (1ll << 40) || arr->size > (1ll << 40) - additional) {
        jit_raise_runtime_error("Array capacity exceeds addressable memory");
    }
    int64_t required = arr->size + additional;
    if (required <= arr->capacity) return arr->data;
    if (required < 8) required = 8;
    if (jitGC.wouldExceedBudget(jit_array_alloc_bytes(required, arr->elemType))) {
        return arr->data;
    }
    nevaarize::RootHandle origRoot(jitGC, orig);
    nevaarize::RootHandle arrRoot(jitGC, arr);
    JITArray* newArr = jit_array_rebuild(orig, arr, required, arr->elemType, "array reserve");
    return static_cast<void*>(newArr->data);
}

extern "C" int64_t jit_array_sum_range(void* dataPtr, int64_t start, int64_t end) {
    if (!dataPtr || end <= start || start < 0) return 0;
    JITArray* arr = jit_array_from_data_checked(dataPtr);
    if (!arr) return 0;
    if (end > arr->size) end = arr->size;
    if (end <= start) return 0;
    size_t count = static_cast<size_t>(end - start);
    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        const int32_t* src = reinterpret_cast<const int32_t*>(arr->data) + start;
        return nevaarize::vecSum_i32(src, count);
    }
    if (arr->elemType == 0) {
        return nevaarize::vecSum_i64(arr->data + start, count);
    }
    return 0;
}

