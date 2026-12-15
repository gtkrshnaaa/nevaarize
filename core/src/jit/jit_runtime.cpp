#include "jit_internal.hpp"

thread_local bool in_jit_execution = false;
thread_local sigjmp_buf jit_recovery_env;

// Recursion depth guard per execution thread (scaled dynamically from thread stack bounds)
thread_local int64_t jit_call_depth = 0;
thread_local int64_t jit_dynamic_max_depth = JIT_DEFAULT_MAX_CALL_DEPTH;
thread_local uintptr_t jit_stack_limit_low = 0;

void jit_init_thread_stack_bounds() {
    jit_dynamic_max_depth = JIT_DEFAULT_MAX_CALL_DEPTH;
    jit_stack_limit_low = 0;
    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
        void* stackAddr = nullptr;
        size_t stackSize = 0;
        if (pthread_attr_getstack(&attr, &stackAddr, &stackSize) == 0 && stackAddr != nullptr && stackSize > 0) {
#if defined(__SANITIZE_ADDRESS__)
            constexpr size_t kSafetyMargin = 512 * 1024;
            constexpr size_t kFrameEstimate = 512;
#else
            constexpr size_t kSafetyMargin = 256 * 1024;
            constexpr size_t kFrameEstimate = 256;
#endif
            uintptr_t low = reinterpret_cast<uintptr_t>(stackAddr);
            size_t usable = stackSize > kSafetyMargin ? (stackSize - kSafetyMargin) : (stackSize / 2);
            jit_stack_limit_low = low + (stackSize > kSafetyMargin ? kSafetyMargin : (stackSize / 2));
            jit_dynamic_max_depth = std::clamp<int64_t>(
                static_cast<int64_t>(usable / kFrameEstimate), 1024, 65536
            );
        }
        pthread_attr_destroy(&attr);
    }
}

// Hardware trap handler
extern "C" void nevaarize_hardware_trap_handler(int sig, siginfo_t *si, void *unused) {
    (void)unused; // Fix -Wunused-parameter
    if (in_jit_execution) {
        siglongjmp(jit_recovery_env, 1);
    } else {
        fprintf(stderr, "\n[Nevaarize Core Panic] Fatal hardware trap %d at %p\n", sig, si->si_addr);
        exit(1);
    }
}

// Hardware trap initialization (called from main)
void setup_hardware_traps() {
#if !defined(__SANITIZE_ADDRESS__)
    // Alternate signal stack for Stack Overflow recovery
    static constexpr size_t ALT_STACK_SIZE = 64 * 1024;
    static uint8_t altstack[ALT_STACK_SIZE];
    stack_t ss;
    ss.ss_sp = altstack;
    ss.ss_size = sizeof(altstack);
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);

    struct sigaction sa;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK; // Run on alternate stack
    sigemptyset(&sa.sa_mask);
    sa.sa_sigaction = nevaarize_hardware_trap_handler;
    
    sigaction(SIGSEGV, &sa, NULL); 
    sigaction(SIGILL, &sa, NULL);  
    sigaction(SIGBUS, &sa, NULL);  
    sigaction(SIGFPE, &sa, NULL);
#endif
}

static inline bool jit_is_whole_printable_double(double val) {
    return std::isfinite(val) &&
           val >= -9007199254740992.0 &&
           val <= 9007199254740992.0 &&
           val == static_cast<double>(static_cast<int64_t>(val));
}

// Helper for JIT to call for float printing (with newline)
extern "C" void jit_print_double(double val) {
    JITExecutionGuard guard;
    if (jit_is_whole_printable_double(val)) {
        printf("%.1f\n", val); // Print 1.0 as 1.0 not 1
    } else {
        printf("%g\n", val);
    }
    fflush(stdout);
}

// Helper for JIT to call for float printing (no newline - for multiple args)
extern "C" void jit_print_double_no_newline(double val) {
    JITExecutionGuard guard;
    if (jit_is_whole_printable_double(val)) {
        printf("%.1f", val);
    } else {
        printf("%g", val);
    }
    fflush(stdout);
}

// Helper for JIT to get nanosecond timestamp (for t.nanos())
extern "C" int64_t jit_get_nanos() {
    JITExecutionGuard guard;
    auto now = std::chrono::steady_clock::now();
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        now.time_since_epoch()).count();
    return static_cast<int64_t>(ns);
}

// Helper for JIT to get clock in nanoseconds (for t.clock())
extern "C" int64_t jit_get_clock_ns() {
    JITExecutionGuard guard;
    auto now = std::chrono::high_resolution_clock::now();
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        now.time_since_epoch()).count();
    return static_cast<int64_t>(ns);
}

// Exception handling globals (thread_local for async safety)
thread_local void* current_exception_frame = nullptr;
thread_local int64_t current_exception_val = 0;
thread_local int64_t current_exception_type = 0;
thread_local jmp_buf* current_async_task_env = nullptr;

/**
 * Handle unhandled exceptions with human-readable output.
 * Detects string exceptions and prints the message directly.
 */
extern "C" void jit_unhandled_exception() {
    JITExecutionGuard guard;
    if (current_async_task_env) {
        longjmp(*current_async_task_env, 1);
    }
    if (current_exception_type == 4 && current_exception_val != 0) {
        // String exception: print the message
        void* dataPtr = reinterpret_cast<void*>(current_exception_val);
        JITString* str = reinterpret_cast<JITString*>(
            reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
        std::cerr << "Unhandled Exception: ";
        std::cerr.write(str->data, str->length);
        std::cerr << std::endl;
    } else if (current_exception_type == 0) {
        std::cerr << "Unhandled Exception: " << current_exception_val << std::endl;
    } else {
        std::cerr << "Unhandled Exception (type=" << current_exception_type
                  << ", value=" << current_exception_val << ")" << std::endl;
    }
    exit(1);
}

/**
 * Throw exception into active JIT frame or unhandled handler.
 */
extern "C" [[noreturn]] void jit_throw_from_runtime(int64_t val, int64_t type) {
    current_exception_val = val;
    current_exception_type = type;
    if (current_exception_frame) {
        void* framePtr = current_exception_frame;
        void* prevFrame = *reinterpret_cast<void**>(framePtr);
        void* catchRip = *reinterpret_cast<void**>(static_cast<char*>(framePtr) + 8);
        void* savedRbp = *reinterpret_cast<void**>(static_cast<char*>(framePtr) + 16);
        void* savedRsp = *reinterpret_cast<void**>(static_cast<char*>(framePtr) + 24);
        int64_t savedDepth = *reinterpret_cast<int64_t*>(static_cast<char*>(framePtr) + 32);
        
        jit_call_depth = savedDepth;
        current_exception_frame = prevFrame;
        
        asm volatile (
            "mov %0, %%rsp\n\t"
            "mov %1, %%rbp\n\t"
            "jmp *%2\n\t"
            :
            : "r"(savedRsp), "r"(savedRbp), "r"(catchRip)
            : "memory"
        );
        __builtin_unreachable();
    } else {
        jit_unhandled_exception();
        __builtin_unreachable();
    }
}


extern "C" void jit_push_exception_frame(void** framePtr) {
    framePtr[0] = current_exception_frame;
    framePtr[4] = reinterpret_cast<void*>(jit_call_depth);
    current_exception_frame = framePtr;
}

extern "C" void jit_pop_exception_frame(void** framePtr) {
    current_exception_frame = framePtr[0];
}

extern "C" JITExceptionValue jit_get_current_exception() {
    return {current_exception_val, current_exception_type};
}

extern "C" void jit_pop_frames_for_rbp(void* targetRbp) {
    while (current_exception_frame) {
        void* savedRbp = *reinterpret_cast<void**>(static_cast<char*>(current_exception_frame) + 16);
        if (savedRbp != targetRbp) break;
        current_exception_frame = *reinterpret_cast<void**>(current_exception_frame);
    }
}

/**
 * Print a JITString data pointer's content without newline.
 * Expects the data pointer from jit_alloc_string (points to JITString.data).
 */
extern "C" void jit_print_jitstring_no_newline(void* dataPtr) {
    JITExecutionGuard guard;
    if (!dataPtr) {
        std::cout << "nil";
        std::cout.flush();
        return;
    }
    JITString* str = reinterpret_cast<JITString*>(
        reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
    std::cout << std::string(str->data, str->length);
    std::cout.flush();
}

extern "C" void jit_debug_value_type(int64_t value, int64_t type) {
    JITExecutionGuard guard;
    std::cout << "DEBUG_JIT: value=0x" << std::hex << value << " type=" << std::dec << type << std::endl;
}

// Recursive container renderer. Guards against cycles and pathological nesting
// because JIT arrays and maps are mutable and may legitimately contain
// themselves, which would otherwise recurse until the stack is exhausted.
static void jit_render_typed_value(int64_t val, int64_t type, int depth, int containerCap);

static constexpr int JIT_RENDER_MAX_DEPTH = 8;
static constexpr int JIT_RENDER_MAX_ELEMENTS = 256;

static void jit_render_container(int64_t val, int64_t type, int depth, int containerCap) {
    void* dataPtr = reinterpret_cast<void*>(val);
    if (!dataPtr) {
        std::printf("nil");
        return;
    }
    if (depth >= JIT_RENDER_MAX_DEPTH) {
        std::printf(type == 5 ? "[...]" : "{...}");
        return;
    }

    if (type == 5) {
        JITArray* arr = jit_array_from_data(dataPtr);
        if (!arr || arr->magic != JIT_ARRAY_MAGIC) {
            std::printf("[Array at %p]", dataPtr);
            return;
        }
        int64_t size = arr->size > 0 ? arr->size : 0;
        const uint8_t* tags = jit_array_type_tags(arr);
        std::printf("[");
        for (int64_t i = 0; i < size; ++i) {
            if (i > 0) std::printf(", ");
            if (containerCap > 0 && i >= containerCap) {
                std::printf("... %lld more", static_cast<long long>(size - i));
                break;
            }
            jit_render_typed_value(arr->data[i], static_cast<int64_t>(tags[i]), depth + 1, containerCap);
        }
        std::printf("]");
        return;
    }

    JITMap* map = jit_map_from_entries(dataPtr);
    if (!map || map->magic != JIT_MAP_MAGIC) {
        std::printf("[Map at %p]", dataPtr);
        return;
    }
    std::printf("{");
    bool first = true;
    int emitted = 0;
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state != 1) continue;
        if (containerCap > 0 && emitted >= containerCap) {
            std::printf(", ...");
            break;
        }
        if (!first) std::printf(", ");
        first = false;
        ++emitted;
        jit_render_typed_value(map->entries[i].key,
                               static_cast<int64_t>(map->entries[i].keyType),
                               depth + 1, containerCap);
        std::printf(": ");
        jit_render_typed_value(map->entries[i].value,
                               static_cast<int64_t>(map->entries[i].valType),
                               depth + 1, containerCap);
    }
    std::printf("}");
}

static void jit_render_typed_value(int64_t val, int64_t type, int depth, int containerCap) {
    switch (type) {
        case 0: // INT
            std::printf("%lld", static_cast<long long>(val));
            return;
        case 1: { // FLOAT
            double d = 0.0;
            std::memcpy(&d, &val, sizeof(d));
            if (jit_is_whole_printable_double(d)) {
                std::printf("%.1f", d);
            } else {
                std::printf("%g", d);
            }
            return;
        }
        case 2: // BOOL
            std::printf("%lld", static_cast<long long>(val ? 1 : 0));
            return;
        case 3: // NIL
            std::printf("nil");
            return;
        case 4: { // STRING
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::printf("nil");
                return;
            }
            JITString* str = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
            if (str->magic == JIT_STRING_MAGIC && str->length > 0) {
                std::fwrite(str->data, 1, static_cast<size_t>(str->length), stdout);
            }
            return;
        }
        case 5: // ARRAY
        case 6: // MAP
            jit_render_container(val, type, depth, containerCap);
            return;
        case 7: { // STRUCT
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::printf("nil");
            } else {
                std::printf("[Struct at %p]", dataPtr);
            }
            return;
        }
        default:
            std::printf("%lld", static_cast<long long>(val));
            return;
    }
}

extern "C" void jit_print_map_no_newline(void* dataPtr) {
    JITExecutionGuard guard;
    jit_render_container(reinterpret_cast<int64_t>(dataPtr), 6, 0, 0);
    std::cout.flush();
}

extern "C" void jit_print_array_no_newline(void* dataPtr) {
    JITExecutionGuard guard;
    jit_render_container(reinterpret_cast<int64_t>(dataPtr), 5, 0, 0);
    std::cout.flush();
}


// Thread-local garbage collector instance for JIT heap allocations
// Ensures memory isolation and eliminates race conditions during async execution
thread_local nevaarize::GarbageCollector jitGC;


// Immortal compile-time string pool backed by SharedMemoryRegion (survives GC and worker threads)
static std::mutex g_immortalStringMutex;
static std::unordered_map<std::string, void*> g_immortalStringPool;

void* jit_alloc_immortal_string(const std::string& text) {
    {
        std::lock_guard<std::mutex> lock(g_immortalStringMutex);
        auto it = g_immortalStringPool.find(text);
        if (it != g_immortalStringPool.end()) {
            return it->second;
        }
    }
    size_t len = text.size();
    size_t totalBytes = sizeof(JITString) + len + 1;
    void* mem = nevaarize::allocateShared(totalBytes);
    if (!mem) return nullptr;

    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = static_cast<int64_t>(len);
    str->length = static_cast<int32_t>(len);
    if (len > 0) {
        std::memcpy(str->data, text.data(), len);
    }
    str->data[len] = '\0';

    std::lock_guard<std::mutex> lock(g_immortalStringMutex);
    auto [it, inserted] = g_immortalStringPool.emplace(text, static_cast<void*>(str->data));
    return it->second;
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

// Structure to track heap-allocated arrays in JIT
// Trailing elemTypes byte array follows data[capacity] inside the same GC allocation.





extern "C" void* jit_alloc_array(int64_t size) {
    JITExecutionGuard guard;
    int64_t capacity = size > 8 ? size : 8;
    size_t totalBytes = jit_array_alloc_bytes(capacity);
    
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) {
        mem = std::calloc(1, totalBytes);
    }
    if (!mem) return nullptr;
    
    JITArray* arr = static_cast<JITArray*>(mem);
    arr->magic = JIT_ARRAY_MAGIC;
    arr->elemType = 0; // Default: INT (0)
    arr->capacity = capacity;
    arr->size = size;
    return static_cast<void*>(arr->data);
}

extern "C" void* jit_alloc_typed_array(int64_t size, int64_t elemType) {
    void* ptr = jit_alloc_array(size);
    if (ptr) {
        JITArray* arr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
        arr->elemType = static_cast<uint32_t>(elemType);
        std::memset(jit_array_type_tags(arr), static_cast<uint8_t>(elemType), static_cast<size_t>(arr->capacity));
    }
    return ptr;
}

extern "C" void jit_print_value_no_newline(int64_t val, int64_t type) {
    JITExecutionGuard guard;
    switch (type) {
        case 0: // INT
            std::printf("%lld", static_cast<long long>(val));
            break;
        case 1: { // FLOAT
            double d = 0.0;
            std::memcpy(&d, &val, sizeof(d));
            if (jit_is_whole_printable_double(d)) {
                std::printf("%.1f", d);
            } else {
                std::printf("%g", d);
            }
            break;
        }
        case 2: // BOOL
            std::printf("%lld", static_cast<long long>(val ? 1 : 0));
            break;
        case 3: // NIL
            std::printf("nil");
            break;
        case 4: { // STRING
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::printf("nil");
                break;
            }
            JITString* str = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
            if (str->length > 0) {
                std::fwrite(str->data, 1, static_cast<size_t>(str->length), stdout);
            }
            break;
        }
        case 5: // ARRAY
            jit_render_container(val, 5, 0, 0);
            break;
        case 6: // MAP
            jit_render_container(val, 6, 0, 0);
            break;
        case 7: { // STRUCT
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::printf("nil");
            } else {
                std::printf("[Struct at %p]", dataPtr);
            }
            break;
        }
        default:
            std::printf("%lld", static_cast<long long>(val));
            break;
    }
    std::fflush(stdout);
}

extern "C" void jit_repl_print_result(int64_t val, int64_t type) {
    JITExecutionGuard guard;
    switch (type) {
        case 0: // INT
            std::cout << val << std::endl;
            break;
            
        case 1: { // FLOAT
            double d;
            std::memcpy(&d, &val, sizeof(d));
            if (jit_is_whole_printable_double(d)) {
                printf("%.1f\n", d);
            } else {
                printf("%g\n", d);
            }
            fflush(stdout);
            break;
        }
            
        case 2: // BOOL
            std::cout << (val ? "true" : "false") << std::endl;
            break;
            
        case 3: // NIL
            std::cout << "nil" << std::endl;
            break;
            
        case 4: { // STRING
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::cout << "nil" << std::endl;
                break;
            }
            JITString* str = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
            std::cout << "\"" << std::string(str->data, str->length) << "\"" << std::endl;
            break;
        }
            
        case 5: { // ARRAY
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::cout << "nil" << std::endl;
                break;
            }
            JITArray* arr = jit_array_from_data(dataPtr);
            uint8_t* tags = jit_array_type_tags(arr);
            std::cout << "[";
            for (int64_t i = 0; i < arr->size; ++i) {
                if (i > 0) std::cout << ", ";
                uint8_t et = tags[i];
                if (et == 0) {
                    std::cout << arr->data[i];
                } else if (et == 1) {
                    double d;
                    std::memcpy(&d, &arr->data[i], sizeof(d));
                    if (jit_is_whole_printable_double(d)) printf("%.1f", d);
                    else printf("%g", d);
                } else if (et == 2) {
                    std::cout << (arr->data[i] ? "true" : "false");
                } else if (et == 3) {
                    std::cout << "nil";
                } else if (et == 4) {
                    void* strPtr = reinterpret_cast<void*>(arr->data[i]);
                    if (strPtr) {
                        JITString* s = reinterpret_cast<JITString*>(
                            reinterpret_cast<char*>(strPtr) - offsetof(JITString, data));
                        std::cout << "\"" << std::string(s->data, s->length) << "\"";
                    } else {
                        std::cout << "nil";
                    }
                } else {
                    std::cout << arr->data[i];
                }
            }
            std::cout << "]" << std::endl;
            break;
        }
            
        case 6: { // MAP
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::cout << "nil" << std::endl;
            } else {
                std::cout << "[Map at " << dataPtr << "]" << std::endl;
            }
            break;
        }

        case 7: { // STRUCT
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::cout << "nil" << std::endl;
            } else {
                std::cout << "[Struct at " << dataPtr << "]" << std::endl;
            }
            break;
        }
            
        default:
            std::cout << val << std::endl;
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
        void* err = jit_alloc_immortal_string("Invalid struct member access on nil");
        jit_throw_from_runtime(reinterpret_cast<int64_t>(err), 4);
    }
    JITStruct* st = reinterpret_cast<JITStruct*>(
        static_cast<char*>(fieldsPtr) - offsetof(JITStruct, fields));
    if (st->magic != JIT_STRUCT_MAGIC) {
        void* err = jit_alloc_immortal_string("Member access target is not a struct");
        jit_throw_from_runtime(reinterpret_cast<int64_t>(err), 4);
    }
    int64_t structId = st->reserved;
    std::lock_guard<std::mutex> lock(g_structMetaMutex);
    if (structId <= 0 || static_cast<size_t>(structId) >= g_structFieldMaps.size()) {
        void* err = jit_alloc_immortal_string("Unknown struct metadata descriptor");
        jit_throw_from_runtime(reinterpret_cast<int64_t>(err), 4);
    }
    const auto& fmap = g_structFieldMaps[static_cast<size_t>(structId)];
    auto it = fmap.find(fieldName);
    if (it == fmap.end()) {
        void* err = jit_alloc_immortal_string(std::string("Unknown struct field: ") + fieldName);
        jit_throw_from_runtime(reinterpret_cast<int64_t>(err), 4);
    }
    return static_cast<int64_t>(it->second);
}

extern "C" void* jit_struct_get_field_ptr(void* fieldsPtr, const char* fieldName) {
    int64_t off = jit_struct_get_field_offset(fieldsPtr, fieldName);
    return static_cast<char*>(fieldsPtr) + off;
}

extern "C" void* jit_alloc_struct_typed(int64_t numFields, int64_t structId) {
    JITExecutionGuard guard;
    if (numFields < 0) numFields = 0;
    size_t count = static_cast<size_t>(numFields > 0 ? numFields : 1);
    size_t totalBytes = sizeof(JITStruct) + (count - 1) * sizeof(JITStructField);
    
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) {
        mem = std::calloc(1, totalBytes);
    }
    if (!mem) return nullptr;
    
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
    return jit_alloc_struct_typed(numFields, 0);
}

extern "C" int64_t jit_array_get_type(void* dataPtr) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data(dataPtr);
    if (!arr) return 0;
    return static_cast<int64_t>(arr->elemType);
}

extern "C" void* jit_array_push_typed(void* dataPtr, int64_t value, int64_t type) {
    JITExecutionGuard guard;
    if (!dataPtr) return nullptr;
    JITArray* orig = reinterpret_cast<JITArray*>(static_cast<char*>(dataPtr) - offsetof(JITArray, data));
    JITArray* arr = jit_array_from_data(dataPtr);
    
    if (arr->size >= arr->capacity) {
        int64_t oldCap = arr->capacity;
        int64_t newCap = oldCap * 2;
        size_t newBytes = jit_array_alloc_bytes(newCap);

        void* newMem = jitGC.allocate(newBytes);
        if (!newMem) {
            newMem = std::calloc(1, newBytes);
        }
        if (!newMem) return nullptr;

        JITArray* newArr = static_cast<JITArray*>(newMem);
        newArr->magic = arr->magic;
        newArr->elemType = arr->elemType;
        newArr->capacity = newCap;
        newArr->size = arr->size;
        std::memcpy(newArr->data, arr->data, static_cast<size_t>(arr->size) * sizeof(int64_t));
        std::memcpy(jit_array_type_tags(newArr), jit_array_type_tags(arr), static_cast<size_t>(arr->size));
        arr->size = -1;
        arr->data[0] = reinterpret_cast<int64_t>(newArr->data);
        if (oldCap > 1) {
            std::memset(arr->data + 1, 0, static_cast<size_t>(oldCap - 1) * sizeof(int64_t));
        }
        if (orig != arr && orig->magic == JIT_ARRAY_MAGIC && orig->size < 0) {
            orig->data[0] = reinterpret_cast<int64_t>(newArr->data);
        }
        arr = newArr;
    }
    
    if (arr->size == 0) {
        arr->elemType = static_cast<uint32_t>(type);
    } else if (arr->elemType != static_cast<uint32_t>(type)) {
        arr->elemType = 255;
    }
    jit_array_type_tags(arr)[arr->size] = static_cast<uint8_t>(type);
    arr->data[arr->size] = value;
    arr->size++;
    return (void*)arr->data;
}

extern "C" void* jit_array_push(void* dataPtr, int64_t value) {
    return jit_array_push_typed(dataPtr, value, 0);
}

extern "C" void* jit_array_set_typed(void* dataPtr, int64_t index, int64_t value, int64_t type) {
    JITExecutionGuard guard;
    if (!dataPtr) return nullptr;
    JITArray* orig = reinterpret_cast<JITArray*>(static_cast<char*>(dataPtr) - offsetof(JITArray, data));
    JITArray* arr = jit_array_from_data(dataPtr);
    if (index < 0) return static_cast<void*>(arr->data);
    if (index >= arr->capacity) {
        int64_t oldCap = arr->capacity;
        int64_t newCap = std::max<int64_t>(oldCap * 2, index + 1);
        if (newCap < 8) newCap = 8;
        size_t newBytes = jit_array_alloc_bytes(newCap);

        void* newMem = jitGC.allocate(newBytes);
        if (!newMem) {
            newMem = std::calloc(1, newBytes);
        }
        if (!newMem) return static_cast<void*>(arr->data);

        JITArray* newArr = static_cast<JITArray*>(newMem);
        newArr->magic = arr->magic;
        newArr->elemType = arr->elemType;
        newArr->capacity = newCap;
        newArr->size = arr->size;
        std::memcpy(newArr->data, arr->data, static_cast<size_t>(arr->size) * sizeof(int64_t));
        std::memcpy(jit_array_type_tags(newArr), jit_array_type_tags(arr), static_cast<size_t>(arr->size));
        arr->size = -1;
        arr->data[0] = reinterpret_cast<int64_t>(newArr->data);
        if (oldCap > 1) {
            std::memset(arr->data + 1, 0, static_cast<size_t>(oldCap - 1) * sizeof(int64_t));
        }
        if (orig != arr && orig->magic == JIT_ARRAY_MAGIC && orig->size < 0) {
            orig->data[0] = reinterpret_cast<int64_t>(newArr->data);
        }
        arr = newArr;
    }
    arr->data[index] = value;
    jit_array_type_tags(arr)[index] = static_cast<uint8_t>(type);
    if (index == 0 && arr->size <= 1) {
        arr->elemType = static_cast<uint32_t>(type);
    } else if (arr->elemType != static_cast<uint32_t>(type)) {
        arr->elemType = 255;
    }
    if (index >= arr->size) {
        arr->size = index + 1;
    }
    return static_cast<void*>(arr->data);
}

extern "C" void* jit_array_set(void* dataPtr, int64_t index, int64_t value) {
    return jit_array_set_typed(dataPtr, index, value, 0);
}



extern "C" JITArrayGetResult jit_array_get(void* dataPtr, int64_t index) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data(dataPtr);
    if (!arr) return {0, 0};
    if (index >= 0 && index < arr->size) {
        return {arr->data[index], static_cast<int64_t>(jit_array_type_tags(arr)[index])};
    }
    return {0, 0};
}

/**
 * Return the number of elements in a JITArray.
 * Expects the data pointer (same as jit_alloc_array returns).
 */
extern "C" int64_t jit_array_size(void* dataPtr) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data(dataPtr);
    if (!arr) return 0;
    return arr->size;
}

extern "C" JITArrayGetResult jit_array_pop(void* dataPtr) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data(dataPtr);
    if (!arr) return {0, 0};
    if (arr->size > 0) {
        arr->size--;
        return {arr->data[arr->size], static_cast<int64_t>(jit_array_type_tags(arr)[arr->size])};
    }
    return {0, 0};
}

extern "C" int64_t jit_array_remove(void* dataPtr, int64_t index) {
    JITExecutionGuard guard;
    JITArray* arr = jit_array_from_data(dataPtr);
    if (!arr || arr->magic != JIT_ARRAY_MAGIC) return 0;
    if (index < 0) index += arr->size;
    if (index < 0 || index >= arr->size) return 0;
    uint8_t* tags = jit_array_type_tags(arr);
    for (int64_t i = index; i + 1 < arr->size; ++i) {
        arr->data[i] = arr->data[i + 1];
        tags[i] = tags[i + 1];
    }
    arr->size--;
    return 1;
}

extern "C" int64_t jit_remove_value(int64_t container, int64_t type, int64_t key) {
    JITExecutionGuard guard;
    if (type == 5) {
        return jit_array_remove(reinterpret_cast<void*>(container), key);
    }
    if (type == 6) {
        return jit_map_remove(reinterpret_cast<void*>(container), key);
    }
    return 0;
}


// Structure to track heap-allocated maps in JIT



extern "C" int64_t jit_len(void* ptr, int64_t type) {
    JITExecutionGuard guard;
    if (!ptr) return 0;
    if (type == 4) {
        JITString* s = (JITString*)((char*)ptr - offsetof(JITString, data));
        if (s->magic == JIT_STRING_MAGIC) return s->length;
        return 0;
    }
    if (type == 5) {
        JITArray* arr = jit_array_from_data(ptr);
        if (arr && arr->magic == JIT_ARRAY_MAGIC) return arr->size;
        return 0;
    }
    if (type == 6) {
        JITMap* m = jit_map_from_entries(ptr);
        if (m && m->magic == JIT_MAP_MAGIC) return m->size;
        return 0;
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
static bool jit_is_string_key(int64_t key) {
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
static uint64_t jit_fnv1a(const char* data, int64_t len) {
    uint64_t hash = 14695981039346656037ull;
    for (int64_t i = 0; i < len; ++i) {
        hash ^= static_cast<uint8_t>(data[i]);
        hash *= 1099511628211ull;
    }
    return hash;
}

/**
 * Compute hash for a map key. Dispatches to FNV-1a for string keys
 * and multiplicative hash for integer keys.
 */
static uint64_t jit_hash_key(int64_t key) {
    if (jit_is_string_key(key)) {
        JITString* s = (JITString*)((char*)key - offsetof(JITString, data));
        return jit_fnv1a(s->data, s->length);
    }
    return static_cast<uint64_t>(key) * 2654435761ull;
}

/**
 * Compare two map keys for equality. String keys are compared by
 * content; all other keys are compared by raw value.
 */
static bool jit_keys_equal(int64_t a, int64_t b) {
    if (a == b) return true;
    bool aStr = jit_is_string_key(a);
    bool bStr = jit_is_string_key(b);
    if (aStr && bStr) {
        JITString* sa = (JITString*)((char*)a - offsetof(JITString, data));
        JITString* sb = (JITString*)((char*)b - offsetof(JITString, data));
        if (sa->length != sb->length) return false;
        return std::memcmp(sa->data, sb->data, sa->length) == 0;
    }
    return false;
}

extern "C" void* jit_alloc_map(int64_t initial_capacity) {
    JITExecutionGuard guard;
    if (initial_capacity < 8) initial_capacity = 8;
    int64_t cap = 1;
    while (cap < initial_capacity) cap *= 2;

    size_t totalBytes = sizeof(JITMap) + (cap - 1) * sizeof(JITMapEntry);
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) mem = calloc(1, totalBytes);
    if (!mem) return nullptr;

    JITMap* map = static_cast<JITMap*>(mem);
    map->magic = JIT_MAP_MAGIC;
    map->padding = 0;
    map->capacity = cap;
    map->size = 0;
    for (int64_t i = 0; i < cap; ++i) {
        map->entries[i].state = 0;
        map->entries[i].keyType = 0;
        map->entries[i].valType = 0;
    }
    return static_cast<void*>(map->entries);
}

/**
 * Resize map to double capacity and rehash all occupied entries.
 * Returns pointer to the new map.
 */
static void* jit_map_resize(JITMap* old) {
    int64_t newCap = old->capacity * 2;
    size_t totalBytes = sizeof(JITMap) + (newCap - 1) * sizeof(JITMapEntry);
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) mem = calloc(1, totalBytes);
    if (!mem) return old;

    JITMap* newMap = static_cast<JITMap*>(mem);
    newMap->magic = JIT_MAP_MAGIC;
    newMap->padding = 0;
    newMap->capacity = newCap;
    newMap->size = 0;
    for (int64_t i = 0; i < newCap; ++i) {
        newMap->entries[i].state = 0;
        newMap->entries[i].keyType = 0;
        newMap->entries[i].valType = 0;
    }

    // Rehash all occupied entries from old map preserving type tags
    for (int64_t i = 0; i < old->capacity; ++i) {
        if (old->entries[i].state == 1) {
            uint64_t hash = jit_hash_key(old->entries[i].key);
            int64_t idx = hash & (newCap - 1);
            while (newMap->entries[idx].state == 1) {
                idx = (idx + 1) & (newCap - 1);
            }
            newMap->entries[idx].key = old->entries[i].key;
            newMap->entries[idx].value = old->entries[i].value;
            newMap->entries[idx].state = 1;
            newMap->entries[idx].keyType = old->entries[i].keyType;
            newMap->entries[idx].valType = old->entries[i].valType;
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
    JITMap* orig = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    JITMap* map = jit_map_from_entries(entriesPtr);

    // Ensure load factor < 0.75
    if (map->size >= map->capacity * 0.75) {
        JITMap* resized = (JITMap*)jit_map_resize(map);
        if (orig != map && orig->magic == JIT_MAP_MAGIC && orig->size < 0) {
            orig->entries[0].key = reinterpret_cast<int64_t>(resized->entries);
        }
        map = resized;
    }

    uint64_t hash = jit_hash_key(key);
    int64_t index = hash & (map->capacity - 1);
    int64_t firstTombstone = -1;

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 && jit_keys_equal(map->entries[index].key, key)) {
            map->entries[index].value = value;
            map->entries[index].keyType = static_cast<int8_t>(keyType);
            map->entries[index].valType = static_cast<int8_t>(valType);
            return static_cast<void*>(map->entries);
        }
        if (map->entries[index].state == -1 && firstTombstone == -1) {
            firstTombstone = index;
        }
        index = (index + 1) & (map->capacity - 1);
    }

    int64_t insertIdx = (firstTombstone != -1) ? firstTombstone : index;
    map->entries[insertIdx].key = key;
    map->entries[insertIdx].value = value;
    map->entries[insertIdx].state = 1;
    map->entries[insertIdx].keyType = static_cast<int8_t>(keyType);
    map->entries[insertIdx].valType = static_cast<int8_t>(valType);
    map->size++;
    return static_cast<void*>(map->entries);
}

extern "C" void* jit_map_set(void* entriesPtr, int64_t key, int64_t value) {
    return jit_map_set_typed(entriesPtr, key, value, jit_detect_type(key), jit_detect_type(value));
}

/**
 * Retrieve typed value and type tag for a key. Returns {0, 0} if not found.
 */
extern "C" JITArrayGetResult jit_map_get_typed(void* entriesPtr, int64_t key) {
    JITExecutionGuard guard;
    JITMap* map = jit_map_from_entries(entriesPtr);
    if (!map) return {0, 0};

    uint64_t hash = jit_hash_key(key);
    int64_t index = hash & (map->capacity - 1);

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 && jit_keys_equal(map->entries[index].key, key)) {
            return {map->entries[index].value, static_cast<int64_t>(map->entries[index].valType)};
        }
        index = (index + 1) & (map->capacity - 1);
    }
    return {0, 0};
}

/**
 * Retrieve value for a key. Returns 0 if not found.
 */
extern "C" int64_t jit_map_get(void* entriesPtr, int64_t key) {
    return jit_map_get_typed(entriesPtr, key).value;
}

/**
 * Remove a key from the map using tombstone marker.
 * Returns 1 if removed, 0 if key was not found.
 */
extern "C" int64_t jit_map_remove(void* entriesPtr, int64_t key) {
    JITExecutionGuard guard;
    JITMap* map = jit_map_from_entries(entriesPtr);
    if (!map) return 0;

    uint64_t hash = jit_hash_key(key);
    int64_t index = hash & (map->capacity - 1);

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 && jit_keys_equal(map->entries[index].key, key)) {
            map->entries[index].state = -1; // tombstone
            map->size--;
            return 1;
        }
        index = (index + 1) & (map->capacity - 1);
    }
    return 0;
}

/**
 * Check if map contains key. Returns 1 if found, 0 otherwise.
 */
extern "C" int64_t jit_map_has(void* entriesPtr, int64_t key) {
    JITExecutionGuard guard;
    JITMap* map = jit_map_from_entries(entriesPtr);
    if (!map) return 0;

    uint64_t hash = jit_hash_key(key);
    int64_t index = hash & (map->capacity - 1);

    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 && jit_keys_equal(map->entries[index].key, key)) {
            return 1;
        }
        index = (index + 1) & (map->capacity - 1);
    }
    return 0;
}

/**
 * Return the number of entries in the map.
 */
extern "C" int64_t jit_map_size(void* entriesPtr) {
    JITExecutionGuard guard;
    JITMap* map = jit_map_from_entries(entriesPtr);
    if (!map) return 0;
    return map->size;
}

/**
 * Return a JITArray containing all occupied keys.
 */
extern "C" void* jit_map_keys(void* entriesPtr) {
    JITExecutionGuard guard;
    JITMap* map = jit_map_from_entries(entriesPtr);
    if (!map) return jit_alloc_array(0);

    void* arr = jit_alloc_array(0);
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state == 1) {
            arr = jit_array_push_typed(arr, map->entries[i].key, static_cast<int64_t>(map->entries[i].keyType));
        }
    }
    return arr;
}

/**
 * Return a JITArray containing all occupied values.
 */
extern "C" void* jit_map_values(void* entriesPtr) {
    JITExecutionGuard guard;
    JITMap* map = jit_map_from_entries(entriesPtr);
    if (!map) return jit_alloc_array(0);

    void* arr = jit_alloc_array(0);
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state == 1) {
            arr = jit_array_push_typed(arr, map->entries[i].value, static_cast<int64_t>(map->entries[i].valType));
        }
    }
    return arr;
}

extern "C" void* jit_alloc_string_len(int64_t len) {
    JITExecutionGuard guard;
    if (len < 0) return nullptr;
    int64_t capacity = len;
    size_t totalBytes = sizeof(JITString) + capacity;
    
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) mem = malloc(totalBytes);
    if (!mem) return nullptr;
    
    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = capacity;
    str->length = len;
    str->data[len] = '\0';
    return static_cast<void*>(str->data);
}

extern "C" void* jit_alloc_string(const char* s) {
    JITExecutionGuard guard;
    if (!s) return nullptr;
    size_t len = strlen(s);
    
    // Calculate required capacity including null terminator
    // Use exact capacity to mark this as an IMMUTABLE compile-time literal
    int64_t capacity = len; 
    size_t totalBytes = sizeof(JITString) + capacity;
    
    // Attempt GC-managed allocation
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) mem = malloc(totalBytes);
    if (!mem) return nullptr;
    
    JITString* str = static_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->padding = 0;
    str->capacity = capacity;
    str->length = len;
    
    memcpy(str->data, s, len);
    str->data[len] = '\0';
    
    return static_cast<void*>(str->data);
}

extern "C" void jit_gc_collect() {
    JITExecutionGuard guard;
    jitGC.collectYoung();
}

extern "C" void jit_gc_inhibit() {
    JITExecutionGuard guard;
    jitGC.inhibitGC();
}

extern "C" void jit_gc_resume() {
    JITExecutionGuard guard;
    jitGC.resumeGC();
}

extern "C" char* jit_string_concat(char* s1, char* s2) {
    JITExecutionGuard guard;
    if (!s1 || !s2) return nullptr;
    
    JITString* str1 = reinterpret_cast<JITString*>(s1 - offsetof(JITString, data));
    JITString* str2 = reinterpret_cast<JITString*>(s2 - offsetof(JITString, data));

    // Assume all strings in JIT are JITStrings for max performance
    size_t l1 = str1->length;
    size_t l2 = str2->length;
    size_t newLength = l1 + l2;
    int64_t newCapacity = static_cast<int64_t>(newLength + 1);
    size_t totalBytes = sizeof(JITString) + newLength + 1;

    // Preserve string immutability so aliased references are never mutated in place
    void* mem = jitGC.allocate(totalBytes);
    if (!mem) mem = malloc(totalBytes);
    if (!mem) return nullptr;
    
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = newCapacity;
    res->length = newLength;
    
    memcpy(res->data, str1->data, l1);
    memcpy(res->data + l1, s2, l2);
    res->data[newLength] = '\0';
    return res->data;
}

extern "C" void* jit_string_concat_dynamic(int64_t val1, int64_t type1, int64_t val2, int64_t type2) {
    JITExecutionGuard guard;
    auto valToString = [](int64_t val, int64_t type) -> std::string {
        if (type == 4) { // STRING
            if (val == 0) return "";
            uint64_t u = static_cast<uint64_t>(val);
            if ((u & 0x7) == 0 && u >= 0x400000 && u <= 0x7fffffffffff) {
                volatile JITString* js = reinterpret_cast<volatile JITString*>(u - offsetof(JITString, data));
                if (js->magic == JIT_STRING_MAGIC) {
                    return std::string(reinterpret_cast<const char*>(val), js->length);
                }
            }
            const char* p = reinterpret_cast<const char*>(val);
            return p ? std::string(p) : std::string("");
        } else if (type == 0) { // INT
            return std::to_string(val);
        } else if (type == 1) { // FLOAT
            double d;
            std::memcpy(&d, &val, sizeof(double));
            std::ostringstream ss;
            ss << d;
            return ss.str();
        } else if (type == 5) { // ARRAY
            return "[Array at " + std::to_string(val) + "]";
        } else if (type == 6) { // MAP
            return "[Map at " + std::to_string(val) + "]";
        } else {
            return std::to_string(val);
        }
    };

    std::string s1 = valToString(val1, type1);
    std::string s2 = valToString(val2, type2);
    std::string combined = s1 + s2;
    return jit_alloc_string(combined.c_str());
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
};

struct JITTask {
    uint32_t magic{JIT_TASK_MAGIC};
    std::shared_future<JITTaskResult> future;
    std::mutex arenaMutex;
    std::vector<void*> sharedBlocks;

    ~JITTask() {
        std::lock_guard<std::mutex> lock(arenaMutex);
        nevaarize::SharedMemoryRegion::instance().freeTrackedBatch(sharedBlocks);
    }
};

static std::mutex g_taskRegistryMutex;
static std::unordered_map<JITTask*, std::shared_ptr<JITTask>> g_taskRegistry;

static std::shared_ptr<JITTask> lookup_task(void* ptr) {
    if (!ptr) return nullptr;
    uintptr_t uaddr = reinterpret_cast<uintptr_t>(ptr);
    if (uaddr < 0x1000 || (uaddr & 0x7) != 0) return nullptr;
    std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
    auto it = g_taskRegistry.find(static_cast<JITTask*>(ptr));
    if (it == g_taskRegistry.end()) return nullptr;
    return it->second;
}

static bool is_valid_task(void* ptr) {
    return lookup_task(ptr) != nullptr;
}


template <typename AllocFn>
static void* cloneStringWithAllocator(const char* str, AllocFn&& allocFn) {
    if (!str) return nullptr;
    int64_t len = static_cast<int64_t>(strlen(str));
    size_t totalBytes = sizeof(JITString) + len + 1;
    void* mem = allocFn(totalBytes);
    if (!mem) return nullptr;
    JITString* s = reinterpret_cast<JITString*>(mem);
    s->magic = JIT_STRING_MAGIC;
    s->padding = 0;
    s->capacity = len + 1;
    s->length = static_cast<int32_t>(len);
    memcpy(s->data, str, len);
    s->data[len] = '\0';
    return s->data;
}

template <typename AllocFn>
static void* cloneValueWithAllocator(void* ptr, int64_t type, AllocFn&& allocFn) {
    if (!ptr) return nullptr;
    if (nevaarize::SharedMemoryRegion::instance().isPermanent(ptr)) {
        return ptr;
    }

    if (type == 4) { // STRING
        JITString* s = reinterpret_cast<JITString*>(static_cast<char*>(ptr) - offsetof(JITString, data));
        if (s->magic == JIT_STRING_MAGIC) {
            size_t totalBytes = sizeof(JITString) + s->length + 1;
            void* mem = allocFn(totalBytes);
            if (!mem) return ptr;
            JITString* cloned = reinterpret_cast<JITString*>(mem);
            cloned->magic = JIT_STRING_MAGIC;
            cloned->padding = 0;
            cloned->capacity = s->length + 1;
            cloned->length = s->length;
            memcpy(cloned->data, s->data, s->length);
            cloned->data[s->length] = '\0';
            return cloned->data;
        }
    } else if (type == 5) { // ARRAY
        JITArray* rawArr = reinterpret_cast<JITArray*>(static_cast<char*>(ptr) - offsetof(JITArray, data));
        if (rawArr->magic == JIT_ARRAY_MAGIC) {
            JITArray* arr = jit_array_from_data(ptr);
            int64_t cap = arr->capacity > arr->size ? arr->capacity : arr->size;
            if (cap < 8) cap = 8;
            size_t totalBytes = jit_array_alloc_bytes(cap);
            void* mem = allocFn(totalBytes);
            if (!mem) return ptr;
            std::memset(mem, 0, totalBytes);
            JITArray* cloned = reinterpret_cast<JITArray*>(mem);
            cloned->magic = JIT_ARRAY_MAGIC;
            cloned->elemType = arr->elemType;
            cloned->capacity = cap;
            cloned->size = 0;
            uint8_t* srcTags = jit_array_type_tags(arr);
            uint8_t* dstTags = jit_array_type_tags(cloned);
            for (int64_t i = 0; i < arr->size; ++i) {
                uint8_t et = srcTags[i];
                dstTags[i] = et;
                if (et == 4 || et == 5 || et == 6 || et == 7) {
                    cloned->data[i] = reinterpret_cast<int64_t>(
                        cloneValueWithAllocator(reinterpret_cast<void*>(arr->data[i]), static_cast<int64_t>(et), allocFn)
                    );
                } else {
                    cloned->data[i] = arr->data[i];
                }
                cloned->size = i + 1;
            }
            return cloned->data;
        }
    } else if (type == 6) { // MAP
        JITMap* rawMap = reinterpret_cast<JITMap*>(static_cast<char*>(ptr) - offsetof(JITMap, entries));
        if (rawMap->magic == JIT_MAP_MAGIC) {
            JITMap* map = jit_map_from_entries(ptr);
            size_t totalBytes = sizeof(JITMap) + (map->capacity > 0 ? map->capacity - 1 : 0) * sizeof(JITMapEntry);
            void* mem = allocFn(totalBytes);
            if (!mem) return ptr;
            std::memset(mem, 0, totalBytes);
            JITMap* cloned = reinterpret_cast<JITMap*>(mem);
            cloned->magic = JIT_MAP_MAGIC;
            cloned->padding = 0;
            cloned->capacity = map->capacity;
            cloned->size = map->size;
            for (int64_t i = 0; i < map->capacity; ++i) {
                JITMapEntry entry = map->entries[i];
                if (entry.state == 1) {
                    int8_t kt = entry.keyType;
                    if (kt == 4 || kt == 5 || kt == 6 || kt == 7) {
                        entry.key = reinterpret_cast<int64_t>(
                            cloneValueWithAllocator(reinterpret_cast<void*>(entry.key), static_cast<int64_t>(kt), allocFn)
                        );
                    }
                    int8_t vt = entry.valType;
                    if (vt == 4 || vt == 5 || vt == 6 || vt == 7) {
                        entry.value = reinterpret_cast<int64_t>(
                            cloneValueWithAllocator(reinterpret_cast<void*>(entry.value), static_cast<int64_t>(vt), allocFn)
                        );
                    }
                }
                cloned->entries[i] = entry;
            }
            return cloned->entries;
        }
    } else if (type == 7) { // STRUCT
        JITStruct* st = reinterpret_cast<JITStruct*>(static_cast<char*>(ptr) - offsetof(JITStruct, fields));
        if (st->magic == JIT_STRUCT_MAGIC) {
            size_t count = st->numFields > 0 ? static_cast<size_t>(st->numFields) : 1;
            size_t totalBytes = sizeof(JITStruct) + (count - 1) * sizeof(JITStructField);
            void* mem = allocFn(totalBytes);
            if (!mem) return ptr;
            std::memset(mem, 0, totalBytes);
            JITStruct* cloned = reinterpret_cast<JITStruct*>(mem);
            cloned->magic = JIT_STRUCT_MAGIC;
            cloned->numFields = st->numFields;
            cloned->reserved = st->reserved;
            for (size_t i = 0; i < count; ++i) {
                int64_t ft = st->fields[i].type;
                cloned->fields[i].type = ft;
                if (ft == 4 || ft == 5 || ft == 6 || ft == 7) {
                    cloned->fields[i].value = reinterpret_cast<int64_t>(
                        cloneValueWithAllocator(reinterpret_cast<void*>(st->fields[i].value), ft, allocFn)
                    );
                } else {
                    cloned->fields[i].value = st->fields[i].value;
                }
            }
            return cloned->fields;
        }
    }
    return ptr;
}

static void* cloneForTaskArena(JITTask& task, void* ptr, int64_t type) {
    std::lock_guard<std::mutex> lock(task.arenaMutex);
    return cloneValueWithAllocator(ptr, type, [&task](size_t bytes) {
        return nevaarize::allocateSharedTracked(bytes, task.sharedBlocks);
    });
}

static void* cloneStringForTaskArena(JITTask& task, const char* str) {
    std::lock_guard<std::mutex> lock(task.arenaMutex);
    return cloneStringWithAllocator(str, [&task](size_t bytes) {
        return nevaarize::allocateSharedTracked(bytes, task.sharedBlocks);
    });
}

static void* cloneToLocalGC(void* ptr, int64_t type) {
    return cloneValueWithAllocator(ptr, type, [](size_t bytes) {
        return jitGC.allocate(bytes);
    });
}


static JITTaskResult executeAsyncWorker(const std::shared_ptr<JITTask>& task,
                                          JITCompiledFunc fn,
                                          const int64_t* rawArgs,
                                          int64_t argCount) {
    AsyncWorkerGCScope workerGc(__builtin_frame_address(0));
    int64_t prevCallDepth = jit_call_depth;
    jit_call_depth = 0;
    void* prevExFrame = current_exception_frame;
    current_exception_frame = nullptr;
    JITTaskResult result;
    jmp_buf env;
    current_async_task_env = &env;
    if (setjmp(env) == 0) {
        try {
            JITExceptionValue ret = fn(rawArgs, argCount);
            int64_t safeVal = ret.val;
            if (ret.type == 4 || ret.type == 5 || ret.type == 6 || ret.type == 7) {
                safeVal = reinterpret_cast<int64_t>(
                    cloneForTaskArena(*task, reinterpret_cast<void*>(ret.val), ret.type)
                );
            }
            result.val = safeVal;
            result.type = ret.type;
            result.hasError = false;
        } catch (const std::exception& e) {
            result.hasError = true;
            result.errorType = 4;
            result.errorVal = reinterpret_cast<int64_t>(cloneStringForTaskArena(*task, e.what()));
            result.errorMsg = e.what();
        } catch (...) {
            result.hasError = true;
            result.errorType = 4;
            result.errorVal = reinterpret_cast<int64_t>(cloneStringForTaskArena(*task, "Unknown runtime exception in async task"));
            result.errorMsg = "Unknown runtime exception in async task";
        }
    } else {
        result.hasError = true;
        result.errorType = current_exception_type;
        result.errorVal = reinterpret_cast<int64_t>(
            cloneForTaskArena(*task, reinterpret_cast<void*>(current_exception_val), current_exception_type)
        );
        if (current_exception_type == 4 && current_exception_val != 0) {
            JITString* s = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(current_exception_val) - offsetof(JITString, data));
            result.errorMsg = std::string(s->data, s->length);
        } else {
            result.errorMsg = "Task threw exception: " + std::to_string(current_exception_val);
        }
    }
    current_async_task_env = nullptr;
    current_exception_frame = prevExFrame;
    jit_call_depth = prevCallDepth;
    return result;
}

extern "C" void* jit_async_spawn(void* funcPtr) {
    JITExecutionGuard guard;
    auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
    auto task = std::make_shared<JITTask>();
    {
        std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
        g_taskRegistry.emplace(task.get(), task);
    }
    task->future = nevaarize::ThreadPool::instance().submit([task, fn]() -> JITTaskResult {
        return executeAsyncWorker(task, fn, nullptr, 0);
    });
    return static_cast<void*>(task.get());
}

extern "C" void* jit_async_spawn_multi(void* funcPtr, const int64_t* argsBuf, int64_t argCount) {
    JITExecutionGuard guard;
    auto task = std::make_shared<JITTask>();
    std::vector<int64_t> clonedArgs;
    if (argCount > 0 && argsBuf) {
        clonedArgs.resize(static_cast<size_t>(argCount) * 2);
        for (int64_t i = 0; i < argCount; ++i) {
            int64_t v = argsBuf[2 * i];
            int64_t t = argsBuf[2 * i + 1];
            if (t == 4 || t == 5 || t == 6 || t == 7) {
                v = reinterpret_cast<int64_t>(
                    cloneForTaskArena(*task, reinterpret_cast<void*>(v), t)
                );
            }
            clonedArgs[2 * static_cast<size_t>(i)] = v;
            clonedArgs[2 * static_cast<size_t>(i) + 1] = t;
        }
    }

    auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
    {
        std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
        g_taskRegistry.emplace(task.get(), task);
    }
    task->future = nevaarize::ThreadPool::instance().submit(
        [task, fn, args = std::move(clonedArgs), argCount]() -> JITTaskResult {
        const int64_t* rawPtr = args.empty() ? nullptr : args.data();
        return executeAsyncWorker(task, fn, rawPtr, argCount);
    });
    return static_cast<void*>(task.get());
}

extern "C" void* jit_async_spawn_with_arg(void* funcPtr, int64_t argVal, int64_t argType) {
    int64_t pair[2] = {argVal, argType};
    return jit_async_spawn_multi(funcPtr, pair, 1);
}

extern "C" JITExceptionValue jit_await_task(void* taskPtr) {
    JITExecutionGuard guard;
    bool hasDirectFallback = false;
    bool shouldThrow = false;
    int64_t throwVal = 0;
    int64_t throwType = 0;
    int64_t localVal = 0;
    int64_t localType = 0;

    {
        std::shared_ptr<JITTask> task = lookup_task(taskPtr);
        if (!task) {
            hasDirectFallback = true;
        } else {
            JITTaskResult res;
            try {
                res = task->future.get();
            } catch (const std::exception& e) {
                res.hasError = true;
                res.errorType = 4;
                res.errorVal = reinterpret_cast<int64_t>(jit_alloc_string(e.what()));
            } catch (...) {
                res.hasError = true;
                res.errorType = 4;
                res.errorVal = reinterpret_cast<int64_t>(jit_alloc_string("Async task error"));
            }

            if (!res.hasError) {
                localVal = res.val;
                if (res.type == 4 || res.type == 5 || res.type == 6 || res.type == 7) {
                    localVal = reinterpret_cast<int64_t>(
                        cloneToLocalGC(reinterpret_cast<void*>(res.val), res.type)
                    );
                }
                localType = res.type;
            } else {
                shouldThrow = true;
                throwVal = res.errorVal;
                throwType = res.errorType;
                if (res.errorType == 4 || res.errorType == 5 || res.errorType == 6 || res.errorType == 7) {
                    if (nevaarize::SharedMemoryRegion::instance().contains(reinterpret_cast<const void*>(res.errorVal))) {
                        throwVal = reinterpret_cast<int64_t>(
                            cloneToLocalGC(reinterpret_cast<void*>(res.errorVal), res.errorType)
                        );
                    }
                }
            }

            {
                std::lock_guard<std::mutex> lock(task->arenaMutex);
                nevaarize::SharedMemoryRegion::instance().freeTrackedBatch(task->sharedBlocks);
            }
            {
                std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
                g_taskRegistry.erase(task.get());
            }
        }
    } // Ensure task and res destructors run before any longjmp-based throw

    if (hasDirectFallback) {
        return {reinterpret_cast<int64_t>(taskPtr), 0};
    }
    if (shouldThrow) {
        jit_throw_from_runtime(throwVal, throwType);
    }
    return {localVal, localType};
}

extern "C" int64_t jit_is_task(void* taskPtr) {
    return is_valid_task(taskPtr) ? 1 : 0;
}

extern "C" void* jit_task_status(void* taskPtr) {
    JITExecutionGuard guard;
    std::shared_ptr<JITTask> task = lookup_task(taskPtr);
    if (!task) return jit_alloc_string("invalid");
    
    auto status = task->future.wait_for(std::chrono::seconds(0));
    if (status == std::future_status::ready) {
        return jit_alloc_string("ready");
    } else {
        return jit_alloc_string("pending");
    }
}

extern "C" void jit_task_free(void* taskPtr) {
    JITExecutionGuard guard;
    if (!taskPtr) return;
    JITTask* task = static_cast<JITTask*>(taskPtr);
    std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
    g_taskRegistry.erase(task);
}

extern "C" [[noreturn]] void jit_throw_arithmetic_error(int64_t isOverflow) {
    JITExecutionGuard guard;
    const char* msg = isOverflow ? "Signed integer division overflow" : "Division by zero";
    void* s = jit_alloc_immortal_string(msg);
    jit_throw_from_runtime(reinterpret_cast<int64_t>(s), 4);
}

// Check if an AST node is statically known to be an Int
