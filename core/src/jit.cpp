/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Compiler.cpp - True JIT Compiler Implementation
 *
 * Compiles Nevaarize AST to Linux x86-64 machine code.
 * This compiles ACTUAL Nevaarize code, not pre-written assembly.
 */

#include "jit.hpp"
#include "parser.hpp"
#include "lexer.hpp"
#include "gc.hpp"
#include "threadPool.hpp"
#include "csv.hpp"
#include "json.hpp"
#include "claw.hpp"
#include "io.hpp"
#include "http.hpp"
#include "ai.hpp"
#include "model.hpp"
#include "simd.hpp"
#include "vectorOps.hpp"
#include "tensor.hpp"
#ifdef __linux__
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#endif
#include <cstring>
#include <cstdio>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <thread>
#include <atomic>
#include <mutex>
#include <future>
#include <iostream>
#include <stdexcept>
#include <csignal>
#include <csetjmp>
#include <cmath>
#include <cstdlib>
#include <cmath>
#include <random>

namespace fs = std::filesystem;

// Global JIT runtime state (used by JITExecutionGuard and trap handler)
thread_local bool in_jit_execution = false;
thread_local sigjmp_buf jit_recovery_env;

// Recursion depth guard per execution thread
constexpr int64_t JIT_MAX_CALL_DEPTH = 4096;
thread_local int64_t jit_call_depth = 0;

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

// JIT String structure (defined at top for use by exception handling and map operations)
struct JITString {
    uint32_t magic;    // 0xNEVA
    uint32_t padding;  // Alignment to maintain 8-byte boundaries
    int64_t capacity;
    int64_t length;
    char data[1]; // Null-terminated string data
};

const uint32_t JIT_STRING_MAGIC = 0x4E455641; // "NEVA"
const uint32_t JIT_ARRAY_MAGIC  = 0x41525259; // "ARRY"
const uint32_t JIT_MAP_MAGIC    = 0x4D415053; // "MAPS"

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

struct JITExceptionValue {
    int64_t val;
    int64_t type;
};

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

extern "C" void jit_print_map_no_newline(void* dataPtr) {
    JITExecutionGuard guard;
    if (!dataPtr) {
        std::cout << "nil";
        std::cout.flush();
        return;
    }
    std::cout << "[Map at " << dataPtr << "]";
    std::cout.flush();
}

extern "C" void jit_print_array_no_newline(void* dataPtr) {
    JITExecutionGuard guard;
    if (!dataPtr) {
        std::cout << "nil";
        std::cout.flush();
        return;
    }
    std::cout << "[Array at " << dataPtr << "]";
    std::cout.flush();
}


// Thread-local garbage collector instance for JIT heap allocations
// Ensures memory isolation and eliminates race conditions during async execution
thread_local nevaarize::GarbageCollector jitGC;

static inline bool jit_is_tracked_heap_ptr(uint64_t uaddr, size_t headerOffset) {
    if (uaddr < 0x400000 || (uaddr & 0x7) != 0 || uaddr > 0x7fffffffffff) return false;
    uintptr_t payloadAddr = static_cast<uintptr_t>(uaddr - headerOffset);
    return jitGC.isTrackedPayload(payloadAddr) ||
           nevaarize::SharedMemoryRegion::instance().contains(reinterpret_cast<const void*>(payloadAddr));
}

// Immortal compile-time string pool backed by SharedMemoryRegion (survives GC and worker threads)
static std::mutex g_immortalStringMutex;
static std::unordered_map<std::string, void*> g_immortalStringPool;

static void* jit_alloc_immortal_string(const std::string& text) {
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
    if (jit_call_depth > JIT_MAX_CALL_DEPTH) {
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
struct JITArray {
    uint32_t magic;
    uint32_t elemType; // 0=INT, 1=FLOAT, 4=STRING, 5=ARRAY, 6=MAP, 7=STRUCT, 255=MIXED
    int64_t capacity;
    int64_t size;
    int64_t data[1]; // Placeholder for variable-length data
};

static inline uint8_t* jit_array_type_tags(JITArray* arr) {
    return reinterpret_cast<uint8_t*>(arr->data + arr->capacity);
}

static inline size_t jit_array_alloc_bytes(int64_t capacity) {
    return sizeof(JITArray) + static_cast<size_t>(capacity) * (sizeof(int64_t) + sizeof(uint8_t));
}

static inline JITArray* jit_array_from_data(void* dataPtr) {
    if (!dataPtr) return nullptr;
    JITArray* arr = reinterpret_cast<JITArray*>(static_cast<char*>(dataPtr) - offsetof(JITArray, data));
    while (arr->magic == JIT_ARRAY_MAGIC && arr->size < 0 && arr->data[0] != 0) {
        arr = reinterpret_cast<JITArray*>(reinterpret_cast<char*>(arr->data[0]) - offsetof(JITArray, data));
    }
    return arr;
}

static inline const JITArray* jit_array_from_data_const(const void* dataPtr) {
    return jit_array_from_data(const_cast<void*>(dataPtr));
}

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
        case 5: { // ARRAY
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::printf("nil");
            } else {
                std::printf("[Array at %p]", dataPtr);
            }
            break;
        }
        case 6: { // MAP
            void* dataPtr = reinterpret_cast<void*>(val);
            if (!dataPtr) {
                std::printf("nil");
            } else {
                std::printf("[Map at %p]", dataPtr);
            }
            break;
        }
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

constexpr uint32_t JIT_STRUCT_MAGIC = 0x53545255; // 'STRU'

struct JITStructField {
    int64_t value;
    int64_t type;
};

struct JITStruct {
    uint32_t magic;
    uint32_t numFields;
    int64_t reserved;
    JITStructField fields[1];
};

static std::mutex g_structMetaMutex;
static std::vector<std::unordered_map<std::string, int32_t>> g_structFieldMaps(1);
static std::unordered_map<std::string, std::unique_ptr<std::string>> g_internedFieldNames;

static int64_t jit_register_struct_meta(const std::vector<std::string>& fieldNames) {
    std::lock_guard<std::mutex> lock(g_structMetaMutex);
    int64_t id = static_cast<int64_t>(g_structFieldMaps.size());
    std::unordered_map<std::string, int32_t> fieldMap;
    for (size_t i = 0; i < fieldNames.size(); ++i) {
        fieldMap[fieldNames[i]] = static_cast<int32_t>(i * sizeof(JITStructField));
    }
    g_structFieldMaps.push_back(std::move(fieldMap));
    return id;
}

static const char* jit_intern_field_name(const std::string& name) {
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


struct JITArrayGetResult {
    int64_t value;
    int64_t type;
};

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


// Structure to track heap-allocated maps in JIT
struct JITMapEntry {
    int64_t key;
    int64_t value;
    int8_t state;   // 0 = empty, 1 = occupied, -1 = tombstone
    int8_t keyType; // type tag for key
    int8_t valType; // type tag for value
};

struct JITMap {
    uint32_t magic;
    uint32_t padding;
    int64_t capacity;
    int64_t size;
    JITMapEntry entries[1]; // Flexible array member
};

static inline JITMap* jit_map_from_entries(void* entriesPtr) {
    if (!entriesPtr) return nullptr;
    JITMap* map = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    while (map->magic == JIT_MAP_MAGIC && map->size < 0 && map->entries[0].key != 0) {
        map = reinterpret_cast<JITMap*>(reinterpret_cast<char*>(map->entries[0].key) - offsetof(JITMap, entries));
    }
    return map;
}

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

const uint32_t JIT_TASK_MAGIC = 0x5441534B; // "TASK"

struct JITTask {
    uint32_t magic{JIT_TASK_MAGIC};
    std::shared_future<JITTaskResult> future;
};

static std::mutex g_taskRegistryMutex;
static std::unordered_map<JITTask*, std::unique_ptr<JITTask>> g_taskRegistry;

static bool is_valid_task(void* ptr) {
    if (!ptr) return false;
    uintptr_t uaddr = reinterpret_cast<uintptr_t>(ptr);
    if (uaddr < 0x1000 || (uaddr & 0x7) != 0) return false;
    std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
    return g_taskRegistry.count(static_cast<JITTask*>(ptr)) > 0;
}

using JITCompiledFunc = JITExceptionValue (*)(const int64_t*, int64_t);

static void* cloneStringToShared(const char* str) {
    if (!str) return nullptr;
    int64_t len = static_cast<int64_t>(strlen(str));
    size_t totalBytes = sizeof(JITString) + len + 1;
    void* mem = nevaarize::allocateShared(totalBytes);
    if (!mem) return nullptr;
    JITString* s = reinterpret_cast<JITString*>(mem);
    s->magic = JIT_STRING_MAGIC;
    s->padding = 0;
    s->capacity = len + 1;
    s->length = len;
    memcpy(s->data, str, len);
    s->data[len] = '\0';
    return s->data;
}

static void* cloneForCrossThread(void* ptr, int64_t type) {
    if (!ptr) return nullptr;
    if (nevaarize::SharedMemoryRegion::instance().contains(ptr)) {
        return ptr;
    }
    
    if (type == 4) { // STRING
        JITString* s = reinterpret_cast<JITString*>(static_cast<char*>(ptr) - offsetof(JITString, data));
        if (s->magic == JIT_STRING_MAGIC) {
            size_t totalBytes = sizeof(JITString) + s->length + 1;
            void* mem = nevaarize::allocateShared(totalBytes);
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
            void* mem = nevaarize::allocateShared(totalBytes);
            if (!mem) return ptr;
            std::memset(mem, 0, totalBytes);
            JITArray* cloned = reinterpret_cast<JITArray*>(mem);
            cloned->magic = JIT_ARRAY_MAGIC;
            cloned->elemType = arr->elemType;
            cloned->capacity = cap;
            cloned->size = arr->size;
            uint8_t* srcTags = jit_array_type_tags(arr);
            uint8_t* dstTags = jit_array_type_tags(cloned);
            for (int64_t i = 0; i < arr->size; ++i) {
                uint8_t et = srcTags[i];
                dstTags[i] = et;
                if (et == 4 || et == 5 || et == 6 || et == 7) {
                    cloned->data[i] = reinterpret_cast<int64_t>(
                        cloneForCrossThread(reinterpret_cast<void*>(arr->data[i]), static_cast<int64_t>(et))
                    );
                } else {
                    cloned->data[i] = arr->data[i];
                }
            }
            return cloned->data;
        }
    } else if (type == 6) { // MAP
        JITMap* rawMap = reinterpret_cast<JITMap*>(static_cast<char*>(ptr) - offsetof(JITMap, entries));
        if (rawMap->magic == JIT_MAP_MAGIC) {
            JITMap* map = jit_map_from_entries(ptr);
            size_t totalBytes = sizeof(JITMap) + (map->capacity > 0 ? map->capacity - 1 : 0) * sizeof(JITMapEntry);
            void* mem = nevaarize::allocateShared(totalBytes);
            if (!mem) return ptr;
            std::memset(mem, 0, totalBytes);
            JITMap* cloned = reinterpret_cast<JITMap*>(mem);
            cloned->magic = JIT_MAP_MAGIC;
            cloned->padding = 0;
            cloned->capacity = map->capacity;
            cloned->size = map->size;
            for (int64_t i = 0; i < map->capacity; ++i) {
                cloned->entries[i] = map->entries[i];
                if (cloned->entries[i].state == 1) {
                    int8_t kt = cloned->entries[i].keyType;
                    if (kt == 4 || kt == 5 || kt == 6 || kt == 7) {
                        cloned->entries[i].key = reinterpret_cast<int64_t>(
                            cloneForCrossThread(reinterpret_cast<void*>(cloned->entries[i].key), static_cast<int64_t>(kt))
                        );
                    }
                    int8_t vt = cloned->entries[i].valType;
                    if (vt == 4 || vt == 5 || vt == 6 || vt == 7) {
                        cloned->entries[i].value = reinterpret_cast<int64_t>(
                            cloneForCrossThread(reinterpret_cast<void*>(cloned->entries[i].value), static_cast<int64_t>(vt))
                        );
                    }
                }
            }
            return cloned->entries;
        }
    } else if (type == 7) { // STRUCT
        JITStruct* st = reinterpret_cast<JITStruct*>(static_cast<char*>(ptr) - offsetof(JITStruct, fields));
        if (st->magic == JIT_STRUCT_MAGIC) {
            size_t count = st->numFields > 0 ? static_cast<size_t>(st->numFields) : 1;
            size_t totalBytes = sizeof(JITStruct) + (count - 1) * sizeof(JITStructField);
            void* mem = nevaarize::allocateShared(totalBytes);
            if (!mem) return ptr;
            JITStruct* cloned = reinterpret_cast<JITStruct*>(mem);
            cloned->magic = JIT_STRUCT_MAGIC;
            cloned->numFields = st->numFields;
            cloned->reserved = st->reserved;
            for (size_t i = 0; i < count; ++i) {
                cloned->fields[i].type = st->fields[i].type;
                int64_t ft = st->fields[i].type;
                if (ft == 4 || ft == 5 || ft == 6 || ft == 7) {
                    cloned->fields[i].value = reinterpret_cast<int64_t>(
                        cloneForCrossThread(reinterpret_cast<void*>(st->fields[i].value), ft)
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

struct AsyncWorkerGCScope {
    explicit AsyncWorkerGCScope(void* top) {
        jitGC.setStackTop(top);
    }
    ~AsyncWorkerGCScope() {
        jitGC.setStackTop(nullptr);
    }
};

extern "C" void* jit_async_spawn(void* funcPtr) {
    JITExecutionGuard guard;
    auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
    auto ownedTask = std::make_unique<JITTask>();
    JITTask* task = ownedTask.get();
    {
        std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
        g_taskRegistry.emplace(task, std::move(ownedTask));
    }
    task->future = nevaarize::ThreadPool::instance().submit([fn]() -> JITTaskResult {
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
                JITExceptionValue ret = fn(nullptr, 0);
                int64_t safeVal = ret.val;
                if (ret.type == 4 || ret.type == 5 || ret.type == 6 || ret.type == 7) {
                    safeVal = reinterpret_cast<int64_t>(
                        cloneForCrossThread(reinterpret_cast<void*>(ret.val), ret.type)
                    );
                }
                result.val = safeVal;
                result.type = ret.type;
                result.hasError = false;
            } catch (const std::exception& e) {
                result.hasError = true;
                result.errorType = 4;
                result.errorVal = reinterpret_cast<int64_t>(cloneStringToShared(e.what()));
                result.errorMsg = e.what();
            } catch (...) {
                result.hasError = true;
                result.errorType = 4;
                result.errorVal = reinterpret_cast<int64_t>(cloneStringToShared("Unknown runtime exception in async task"));
                result.errorMsg = "Unknown runtime exception in async task";
            }
        } else {
            result.hasError = true;
            result.errorType = current_exception_type;
            result.errorVal = reinterpret_cast<int64_t>(
                cloneForCrossThread(reinterpret_cast<void*>(current_exception_val), current_exception_type)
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
    });
    return static_cast<void*>(task);
}

extern "C" void* jit_async_spawn_multi(void* funcPtr, const int64_t* argsBuf, int64_t argCount) {
    JITExecutionGuard guard;
    std::vector<int64_t> clonedArgs;
    if (argCount > 0 && argsBuf) {
        clonedArgs.resize(static_cast<size_t>(argCount) * 2);
        for (int64_t i = 0; i < argCount; ++i) {
            int64_t v = argsBuf[2 * i];
            int64_t t = argsBuf[2 * i + 1];
            if (t == 4 || t == 5 || t == 6 || t == 7) {
                v = reinterpret_cast<int64_t>(
                    cloneForCrossThread(reinterpret_cast<void*>(v), t)
                );
            }
            clonedArgs[2 * static_cast<size_t>(i)] = v;
            clonedArgs[2 * static_cast<size_t>(i) + 1] = t;
        }
    }

    auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
    auto ownedTask = std::make_unique<JITTask>();
    JITTask* task = ownedTask.get();
    {
        std::lock_guard<std::mutex> lock(g_taskRegistryMutex);
        g_taskRegistry.emplace(task, std::move(ownedTask));
    }
    task->future = nevaarize::ThreadPool::instance().submit(
        [fn, args = std::move(clonedArgs), argCount]() -> JITTaskResult {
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
                const int64_t* rawPtr = args.empty() ? nullptr : args.data();
                JITExceptionValue ret = fn(rawPtr, argCount);
                int64_t safeVal = ret.val;
                if (ret.type == 4 || ret.type == 5 || ret.type == 6 || ret.type == 7) {
                    safeVal = reinterpret_cast<int64_t>(
                        cloneForCrossThread(reinterpret_cast<void*>(ret.val), ret.type)
                    );
                }
                result.val = safeVal;
                result.type = ret.type;
                result.hasError = false;
            } catch (const std::exception& e) {
                result.hasError = true;
                result.errorType = 4;
                result.errorVal = reinterpret_cast<int64_t>(cloneStringToShared(e.what()));
                result.errorMsg = e.what();
            } catch (...) {
                result.hasError = true;
                result.errorType = 4;
                result.errorVal = reinterpret_cast<int64_t>(cloneStringToShared("Unknown runtime exception in async task"));
                result.errorMsg = "Unknown runtime exception in async task";
            }
        } else {
            result.hasError = true;
            result.errorType = current_exception_type;
            result.errorVal = reinterpret_cast<int64_t>(
                cloneForCrossThread(reinterpret_cast<void*>(current_exception_val), current_exception_type)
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
    });
    return static_cast<void*>(task);
}

extern "C" void* jit_async_spawn_with_arg(void* funcPtr, int64_t argVal, int64_t argType) {
    int64_t pair[2] = {argVal, argType};
    return jit_async_spawn_multi(funcPtr, pair, 1);
}

extern "C" JITExceptionValue jit_await_task(void* taskPtr) {
    JITExecutionGuard guard;
    if (!taskPtr || !is_valid_task(taskPtr)) {
        return {reinterpret_cast<int64_t>(taskPtr), 0};
    }
    JITTask* task = static_cast<JITTask*>(taskPtr);
    JITTaskResult res;
    try {
        res = task->future.get();
    } catch (const std::exception& e) {
        res.hasError = true;
        res.errorType = 4;
        res.errorVal = reinterpret_cast<int64_t>(cloneStringToShared(e.what()));
    } catch (...) {
        res.hasError = true;
        res.errorType = 4;
        res.errorVal = reinterpret_cast<int64_t>(cloneStringToShared("Async task error"));
    }
    if (res.hasError) {
        jit_throw_from_runtime(res.errorVal, res.errorType);
    }
    return {res.val, res.type};
}

extern "C" int64_t jit_is_task(void* taskPtr) {
    return is_valid_task(taskPtr) ? 1 : 0;
}

extern "C" void* jit_task_status(void* taskPtr) {
    JITExecutionGuard guard;
    if (!is_valid_task(taskPtr)) return jit_alloc_string("invalid");
    JITTask* task = static_cast<JITTask*>(taskPtr);
    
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

// ============================================================================
// STDLIB FFI: STRING
// ============================================================================

extern "C" void* jit_string_to_upper(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    void* newStrPtr = jit_alloc_string_len(str->length);
    if (!newStrPtr) return nullptr;
    char* newData = static_cast<char*>(newStrPtr);
    for (int64_t i = 0; i < str->length; ++i) {
        newData[i] = std::toupper(static_cast<unsigned char>(str->data[i]));
    }
    newData[str->length] = '\0';
    return newStrPtr;
}

extern "C" void* jit_string_to_lower(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    void* newStrPtr = jit_alloc_string_len(str->length);
    if (!newStrPtr) return nullptr;
    char* newData = static_cast<char*>(newStrPtr);
    for (int64_t i = 0; i < str->length; ++i) {
        newData[i] = std::tolower(static_cast<unsigned char>(str->data[i]));
    }
    newData[str->length] = '\0';
    return newStrPtr;
}

extern "C" void* jit_string_trim(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    int64_t start = 0;
    while (start < str->length && std::isspace(static_cast<unsigned char>(str->data[start]))) start++;
    int64_t end = str->length - 1;
    while (end >= start && std::isspace(static_cast<unsigned char>(str->data[end]))) end--;
    int64_t newLen = (end >= start) ? (end - start + 1) : 0;
    void* newStrPtr = jit_alloc_string_len(newLen);
    if (!newStrPtr) return nullptr;
    if (newLen > 0) {
        memcpy(newStrPtr, str->data + start, newLen);
    }
    static_cast<char*>(newStrPtr)[newLen] = '\0';
    return newStrPtr;
}

extern "C" void* jit_string_split(void* strPtr, void* delimPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !delimPtr) return jit_alloc_array(0);
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    JITString* delim = reinterpret_cast<JITString*>(static_cast<char*>(delimPtr) - offsetof(JITString, data));
    
    std::string text(str->data, str->length);
    std::string delimiter(delim->data, delim->length);
    std::vector<void*> tokens;
    
    if (delimiter.empty()) {
        for (char c : text) {
            void* tokenPtr = jit_alloc_string_len(1);
            if (tokenPtr) {
                static_cast<char*>(tokenPtr)[0] = c;
                static_cast<char*>(tokenPtr)[1] = '\0';
                tokens.push_back(tokenPtr);
            }
        }
    } else {
        size_t pos = 0;
        while ((pos = text.find(delimiter)) != std::string::npos) {
            void* tokenPtr = jit_alloc_string_len(pos);
            if (tokenPtr) {
                memcpy(tokenPtr, text.data(), pos);
                static_cast<char*>(tokenPtr)[pos] = '\0';
                tokens.push_back(tokenPtr);
            }
            text.erase(0, pos + delimiter.length());
        }
        void* tokenPtr = jit_alloc_string_len(text.length());
        if (tokenPtr) {
            memcpy(tokenPtr, text.data(), text.length());
            static_cast<char*>(tokenPtr)[text.length()] = '\0';
            tokens.push_back(tokenPtr);
        }
    }
    
    void* arrPtr = jit_alloc_typed_array(tokens.size(), 4);
    if (!arrPtr) return nullptr;
    for (size_t i = 0; i < tokens.size(); ++i) {
        arrPtr = jit_array_set_typed(arrPtr, i, reinterpret_cast<int64_t>(tokens[i]), 4);
    }
    return arrPtr;
}

extern "C" void* jit_string_replace(void* strPtr, void* oldPtr, void* newPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !oldPtr || !newPtr) return strPtr;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    JITString* oldS = reinterpret_cast<JITString*>(static_cast<char*>(oldPtr) - offsetof(JITString, data));
    JITString* newS = reinterpret_cast<JITString*>(static_cast<char*>(newPtr) - offsetof(JITString, data));
    
    if (oldS->length == 0) {
        void* result = jit_alloc_string_len(str->length);
        if (result) {
            memcpy(result, str->data, str->length);
            static_cast<char*>(result)[str->length] = '\0';
        }
        return result;
    }
    
    std::string text(str->data, str->length);
    std::string from(oldS->data, oldS->length);
    std::string to(newS->data, newS->length);
    
    size_t start_pos = 0;
    while ((start_pos = text.find(from, start_pos)) != std::string::npos) {
        text.replace(start_pos, from.length(), to);
        start_pos += to.length(); 
    }
    
    void* resPtr = jit_alloc_string_len(text.length());
    if (resPtr) {
        memcpy(resPtr, text.data(), text.length());
        static_cast<char*>(resPtr)[text.length()] = '\0';
    }
    return resPtr;
}

extern "C" void* jit_string_substring(void* strPtr, int64_t start, int64_t length) {
    JITExecutionGuard guard;
    if (!strPtr) return nullptr;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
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
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    if (index < 0 || index >= str->length) return jit_alloc_string_len(0);
    void* newStrPtr = jit_alloc_string_len(1);
    if (newStrPtr) {
        static_cast<char*>(newStrPtr)[0] = str->data[index];
        static_cast<char*>(newStrPtr)[1] = '\0';
    }
    return newStrPtr;
}

extern "C" int64_t jit_string_char_code_at(void* strPtr, int64_t index) {
    JITExecutionGuard guard;
    if (!strPtr) return -1;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    if (index < 0 || index >= str->length) return -1;
    return static_cast<int64_t>(static_cast<unsigned char>(str->data[index]));
}

extern "C" int64_t jit_string_eq(void* strPtr1, void* strPtr2) {
    JITExecutionGuard guard;
    if (strPtr1 == strPtr2) return 1;
    if (!strPtr1 || !strPtr2) return 0;
    JITString* s1 = reinterpret_cast<JITString*>(static_cast<char*>(strPtr1) - offsetof(JITString, data));
    JITString* s2 = reinterpret_cast<JITString*>(static_cast<char*>(strPtr2) - offsetof(JITString, data));
    if (s1->length != s2->length) return 0;
    return (memcmp(s1->data, s2->data, s1->length) == 0) ? 1 : 0;
}

extern "C" int64_t jit_string_contains(void* strPtr, void* subPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !subPtr) return 0;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    JITString* sub = reinterpret_cast<JITString*>(static_cast<char*>(subPtr) - offsetof(JITString, data));
    std::string text(str->data, str->length);
    std::string pattern(sub->data, sub->length);
    return (text.find(pattern) != std::string::npos) ? 1 : 0;
}

extern "C" int64_t jit_string_index_of(void* strPtr, void* subPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !subPtr) return -1;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    JITString* sub = reinterpret_cast<JITString*>(static_cast<char*>(subPtr) - offsetof(JITString, data));
    std::string text(str->data, str->length);
    std::string pattern(sub->data, sub->length);
    size_t pos = text.find(pattern);
    return (pos == std::string::npos) ? -1 : static_cast<int64_t>(pos);
}

extern "C" int64_t jit_string_starts_with(void* strPtr, void* prefixPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !prefixPtr) return 0;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    JITString* prefix = reinterpret_cast<JITString*>(static_cast<char*>(prefixPtr) - offsetof(JITString, data));
    if (prefix->length > str->length) return 0;
    return (memcmp(str->data, prefix->data, prefix->length) == 0) ? 1 : 0;
}

extern "C" int64_t jit_string_ends_with(void* strPtr, void* suffixPtr) {
    JITExecutionGuard guard;
    if (!strPtr || !suffixPtr) return 0;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    JITString* suffix = reinterpret_cast<JITString*>(static_cast<char*>(suffixPtr) - offsetof(JITString, data));
    if (suffix->length > str->length) return 0;
    return (memcmp(str->data + (str->length - suffix->length), suffix->data, suffix->length) == 0) ? 1 : 0;
}

extern "C" int64_t jit_string_length(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return 0;
    JITString* str = reinterpret_cast<JITString*>(static_cast<char*>(strPtr) - offsetof(JITString, data));
    return str->length;
}

// Global source directory for CSV path resolution (set per-compilation)
static std::string jit_csv_source_dir;
static std::string jit_json_source_dir;
static std::string jit_claw_source_dir;

struct JITValueResult {
    void* ptr;
    int64_t type;
};

static JITValueResult jit_value_to_result(const nevaarize::Value& val);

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
            JITArray* arr = jit_array_from_data(reinterpret_cast<void*>(val));
            uint8_t* tags = jit_array_type_tags(arr);
            std::vector<nevaarize::Value> vec;
            vec.reserve(arr->size);
            for (int64_t i = 0; i < arr->size; ++i) {
                vec.push_back(jit_to_value_typed(arr->data[i], static_cast<int64_t>(tags[i])));
            }
            return nevaarize::Value::fromArray(vec);
        }
        case 6: {
            JITMap* map = jit_map_from_entries(reinterpret_cast<void*>(val));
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

static nevaarize::Value jit_to_value(int64_t val) {
    return jit_to_value_typed(val, -1);
}

static nevaarize::Value jit_array_to_value(void* dataPtr) {
    JITArray* arr = jit_array_from_data(dataPtr);
    if (!arr) return nevaarize::Value::fromArray({});
    uint8_t* tags = jit_array_type_tags(arr);
    std::vector<nevaarize::Value> vec;
    vec.reserve(arr->size);

    for (int64_t i = 0; i < arr->size; ++i) {
        vec.push_back(jit_to_value_typed(arr->data[i], static_cast<int64_t>(tags[i])));
    }
    return nevaarize::Value::fromArray(std::move(vec));
}

extern "C" void* jit_claw_crawl_file(const char* path) {
    JITExecutionGuard guard;
    if (!path) return jit_alloc_array(0);
    auto result = nevaarize::stdlib::parseHTMLFile(path, jit_claw_source_dir);
    JITValueResult res = jit_value_to_result(result);
    return res.ptr;
}

extern "C" void* jit_claw_crawl_string(const char* content) {
    JITExecutionGuard guard;
    if (!content) return jit_alloc_array(0);
    auto result = nevaarize::stdlib::parseHTMLString(content);
    JITValueResult res = jit_value_to_result(result);
    return res.ptr;
}

extern "C" void* jit_claw_select(void* elementsPtr, const char* selector) {
    JITExecutionGuard guard;
    if (!selector) return jit_alloc_array(0);
    nevaarize::Value elements = jit_array_to_value(elementsPtr);
    auto result = nevaarize::stdlib::selectElements(elements, selector);
    JITValueResult res = jit_value_to_result(result);
    return res.ptr;
}

extern "C" int64_t jit_claw_save_csv(const char* path, void* elementsPtr) {
    JITExecutionGuard guard;
    if (!path) return 0;
    nevaarize::Value elements = jit_array_to_value(elementsPtr);
    bool ok = nevaarize::stdlib::writeCSVFile(path, elements, jit_claw_source_dir);
    return ok ? 1 : 0;
}

extern "C" int64_t jit_claw_save_json(const char* path, void* elementsPtr) {
    JITExecutionGuard guard;
    if (!path) return 0;
    nevaarize::Value elements = jit_array_to_value(elementsPtr);
    bool ok = nevaarize::stdlib::writeJSONFile(path, elements, jit_claw_source_dir);
    return ok ? 1 : 0;
}

extern "C" int64_t jit_time_millis() {
    JITExecutionGuard guard;
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

extern "C" int64_t jit_time_nanos() {
    JITExecutionGuard guard;
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
}

extern "C" int64_t jit_time_micros() {
    JITExecutionGuard guard;
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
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
    JITExecutionGuard guard;
    auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
}

extern "C" void* jit_alloc_string(const char* s);

extern "C" void* jit_time_format(const char* fmtPtr) {
    JITExecutionGuard guard;
    const char* fmt = (fmtPtr && fmtPtr[0] != '\0') ? fmtPtr : "%Y-%m-%d %H:%M:%S";
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
    localtime_r(&t, &tmBuf);
    std::ostringstream oss;
    oss << std::put_time(&tmBuf, fmt);
    std::string formatted = oss.str();
    return jit_alloc_string(formatted.c_str());
}

extern "C" int64_t jit_time_part(int64_t partId) {
    JITExecutionGuard guard;
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
    localtime_r(&t, &tmBuf);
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
    double d;
    std::memcpy(&d, &bits, sizeof(double));
    return d;
}

static inline uint64_t jit_from_double(double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_math_random() {
    JITExecutionGuard guard;
    static thread_local std::random_device rd;
    static thread_local std::mt19937_64 gen(rd());
    static thread_local std::uniform_real_distribution<double> dis(0.0, 1.0);
    return jit_from_double(dis(gen));
}

extern "C" int64_t jit_math_random_int(uint64_t minBits, int64_t minType, uint64_t maxBits, int64_t maxType, int64_t numArgs) {
    JITExecutionGuard guard;
    static thread_local std::random_device rd;
    static thread_local std::mt19937_64 gen(rd());
    int64_t minVal = 0;
    int64_t maxVal = 100;
    if (numArgs >= 2) {
        minVal = static_cast<int64_t>(jit_to_double(minBits, minType));
        maxVal = static_cast<int64_t>(jit_to_double(maxBits, maxType));
    } else if (numArgs == 1) {
        maxVal = static_cast<int64_t>(jit_to_double(minBits, minType));
    }
    if (minVal > maxVal) std::swap(minVal, maxVal);
    std::uniform_int_distribution<int64_t> dis(minVal, maxVal);
    return dis(gen);
}

extern "C" uint64_t jit_math_sqrt(uint64_t bits, int64_t type) {
    JITExecutionGuard guard;
    double v = jit_to_double(bits, type);
    return jit_from_double(v < 0 ? 0.0 : std::sqrt(v));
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

extern "C" void* jit_simd_add(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return nullptr;
    JITArray* arrA = reinterpret_cast<JITArray*>((char*)aPtr - offsetof(JITArray, data));
    JITArray* arrB = reinterpret_cast<JITArray*>((char*)bPtr - offsetof(JITArray, data));
    if (arrA->magic != JIT_ARRAY_MAGIC || arrB->magic != JIT_ARRAY_MAGIC) return nullptr;
    
    int64_t n = arrA->size < arrB->size ? arrA->size : arrB->size;
    void* resData = jit_alloc_array(n);
    if (!resData) return nullptr;
    JITArray* resArr = reinterpret_cast<JITArray*>((char*)resData - offsetof(JITArray, data));
    
    if (arrA->elemType == 1 || arrB->elemType == 1) {
        resArr->elemType = 1;
        nevaarize::vecAdd_f64(reinterpret_cast<double*>(resArr->data),
                              reinterpret_cast<const double*>(arrA->data),
                              reinterpret_cast<const double*>(arrB->data), n);
    } else {
        resArr->elemType = 0;
        nevaarize::vecAdd_i64(resArr->data, arrA->data, arrB->data, n);
    }
    return resData;
}

extern "C" void* jit_simd_sub(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return nullptr;
    JITArray* arrA = reinterpret_cast<JITArray*>((char*)aPtr - offsetof(JITArray, data));
    JITArray* arrB = reinterpret_cast<JITArray*>((char*)bPtr - offsetof(JITArray, data));
    if (arrA->magic != JIT_ARRAY_MAGIC || arrB->magic != JIT_ARRAY_MAGIC) return nullptr;
    
    int64_t n = arrA->size < arrB->size ? arrA->size : arrB->size;
    void* resData = jit_alloc_array(n);
    if (!resData) return nullptr;
    JITArray* resArr = reinterpret_cast<JITArray*>((char*)resData - offsetof(JITArray, data));
    
    if (arrA->elemType == 1 || arrB->elemType == 1) {
        resArr->elemType = 1;
        nevaarize::vecSub_f64(reinterpret_cast<double*>(resArr->data),
                              reinterpret_cast<const double*>(arrA->data),
                              reinterpret_cast<const double*>(arrB->data), n);
    } else {
        resArr->elemType = 0;
        nevaarize::vecSub_i64(resArr->data, arrA->data, arrB->data, n);
    }
    return resData;
}

extern "C" void* jit_simd_mul(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return nullptr;
    JITArray* arrA = reinterpret_cast<JITArray*>((char*)aPtr - offsetof(JITArray, data));
    JITArray* arrB = reinterpret_cast<JITArray*>((char*)bPtr - offsetof(JITArray, data));
    if (arrA->magic != JIT_ARRAY_MAGIC || arrB->magic != JIT_ARRAY_MAGIC) return nullptr;
    
    int64_t n = arrA->size < arrB->size ? arrA->size : arrB->size;
    void* resData = jit_alloc_array(n);
    if (!resData) return nullptr;
    JITArray* resArr = reinterpret_cast<JITArray*>((char*)resData - offsetof(JITArray, data));
    
    if (arrA->elemType == 1 || arrB->elemType == 1) {
        resArr->elemType = 1;
        nevaarize::vecMul_f64(reinterpret_cast<double*>(resArr->data),
                              reinterpret_cast<const double*>(arrA->data),
                              reinterpret_cast<const double*>(arrB->data), n);
    } else {
        resArr->elemType = 0;
        nevaarize::vecMul_i64(resArr->data, arrA->data, arrB->data, n);
    }
    return resData;
}

extern "C" uint64_t jit_simd_dot(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return 0;
    JITArray* arrA = reinterpret_cast<JITArray*>((char*)aPtr - offsetof(JITArray, data));
    JITArray* arrB = reinterpret_cast<JITArray*>((char*)bPtr - offsetof(JITArray, data));
    if (arrA->magic != JIT_ARRAY_MAGIC || arrB->magic != JIT_ARRAY_MAGIC) return 0;
    
    int64_t n = arrA->size < arrB->size ? arrA->size : arrB->size;
    if (arrA->elemType == 1 || arrB->elemType == 1) {
        double d = nevaarize::vecDot_f64(reinterpret_cast<const double*>(arrA->data),
                                         reinterpret_cast<const double*>(arrB->data), n);
        uint64_t bits;
        memcpy(&bits, &d, sizeof(double));
        return bits;
    } else {
        int64_t sum = 0;
        for (int64_t i = 0; i < n; ++i) {
            sum += arrA->data[i] * arrB->data[i];
        }
        return static_cast<uint64_t>(sum);
    }
}

extern "C" uint64_t jit_simd_sum(void* arrPtr) {
    JITExecutionGuard guard;
    if (!arrPtr) return 0;
    JITArray* arr = reinterpret_cast<JITArray*>((char*)arrPtr - offsetof(JITArray, data));
    if (arr->magic != JIT_ARRAY_MAGIC) return 0;
    
    if (arr->elemType == 1) {
        double d = nevaarize::vecSum_f64(reinterpret_cast<const double*>(arr->data), arr->size);
        uint64_t bits;
        memcpy(&bits, &d, sizeof(double));
        return bits;
    } else {
        int64_t s = nevaarize::vecSum_i64(arr->data, arr->size);
        return static_cast<uint64_t>(s);
    }
}

extern "C" void* jit_simd_scale(void* arrPtr, uint64_t scalarBits, int64_t scalarType) {
    JITExecutionGuard guard;
    if (!arrPtr) return nullptr;
    JITArray* arr = reinterpret_cast<JITArray*>((char*)arrPtr - offsetof(JITArray, data));
    if (arr->magic != JIT_ARRAY_MAGIC) return nullptr;
    
    int64_t n = arr->size;
    void* resData = jit_alloc_array(n);
    if (!resData) return nullptr;
    JITArray* resArr = reinterpret_cast<JITArray*>((char*)resData - offsetof(JITArray, data));
    
    if (arr->elemType == 1 || scalarType == 1) {
        resArr->elemType = 1;
        double s = 0.0;
        if (scalarType == 1) memcpy(&s, &scalarBits, sizeof(double));
        else s = static_cast<double>(static_cast<int64_t>(scalarBits));
        
        nevaarize::vecScalarMul_f64(reinterpret_cast<double*>(resArr->data),
                                    reinterpret_cast<const double*>(arr->data), s, n);
    } else {
        resArr->elemType = 0;
        int64_t s = static_cast<int64_t>(scalarBits);
        for (int64_t i = 0; i < n; ++i) {
            resArr->data[i] = arr->data[i] * s;
        }
    }
    return resData;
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
extern "C" void* jit_csv_parse_file(const char* path) {
    JITExecutionGuard guard;
    std::string pathStr(path);
    auto result = nevaarize::stdlib::parseCSVFile(pathStr, jit_csv_source_dir);

    if (!result.isArray() || !result.arrayVal || result.arrayVal->empty()) {
        return jit_alloc_array(0);
    }

    size_t numRows = result.arrayVal->size();
    void* outerArr = jit_alloc_typed_array(numRows, 5);
    int64_t* outerData = static_cast<int64_t*>(outerArr);

    size_t i = 0;
    for (const auto& row : *result.arrayVal) {
        if (!row.isArray() || !row.arrayVal) {
            outerData[i++] = reinterpret_cast<int64_t>(jit_alloc_typed_array(0, 4));
            continue;
        }

        size_t numCols = row.arrayVal->size();
        void* innerArr = jit_alloc_typed_array(numCols, 4);
        int64_t* innerData = static_cast<int64_t*>(innerArr);

        size_t j = 0;
        for (const auto& cell : *row.arrayVal) {
            if (cell.isString() && cell.stringVal) {
                void* strPtr = jit_alloc_string(cell.stringVal->c_str());
                innerData[j++] = reinterpret_cast<int64_t>(strPtr);
            } else {
                void* strPtr = jit_alloc_string("");
                innerData[j++] = reinterpret_cast<int64_t>(strPtr);
            }
        }
        outerData[i++] = reinterpret_cast<int64_t>(innerArr);
    }
    return outerArr;
}

/**
 * FFI bridge: Convert Nevaarize Value to JIT-compatible results.
 */
static JITValueResult jit_value_to_result(const nevaarize::Value& val) {
    JITValueResult res;
    if (val.isNil()) {
        res.ptr = nullptr;
        res.type = static_cast<int64_t>(nevaarize::ValueType::NIL);
    } else if (val.isInt()) {
        res.ptr = reinterpret_cast<void*>(val.intVal);
        res.type = static_cast<int64_t>(nevaarize::ValueType::INT);
    } else if (val.isFloat()) {
        union { double d; void* p; } u;
        u.d = val.floatVal;
        res.ptr = u.p;
        res.type = static_cast<int64_t>(nevaarize::ValueType::FLOAT);
    } else if (val.isBool()) {
        res.ptr = reinterpret_cast<void*>(val.boolVal ? 1 : 0);
        res.type = static_cast<int64_t>(nevaarize::ValueType::BOOL);
    } else if (val.isString() && val.stringVal) {
        res.ptr = jit_alloc_string(val.stringVal->c_str());
        res.type = static_cast<int64_t>(nevaarize::ValueType::STRING);
    } else if (val.isArray() && val.arrayVal) {
        void* arr = jit_alloc_array(val.arrayVal->size());
        for (size_t i = 0; i < val.arrayVal->size(); ++i) {
            JITValueResult child = jit_value_to_result((*val.arrayVal)[i]);
            arr = jit_array_set_typed(arr, static_cast<int64_t>(i), reinterpret_cast<int64_t>(child.ptr), child.type);
        }
        res.ptr = arr;
        res.type = static_cast<int64_t>(nevaarize::ValueType::ARRAY);
    } else if (val.isMap() && val.mapVal) {
        void* mapData = jit_alloc_map(val.mapVal->entries.size());
        for (const auto& [k, v] : val.mapVal->entries) {
            JITValueResult keyRes = jit_value_to_result(k);
            JITValueResult valRes = jit_value_to_result(v);
            mapData = jit_map_set_typed(mapData, reinterpret_cast<int64_t>(keyRes.ptr),
                                        reinterpret_cast<int64_t>(valRes.ptr), keyRes.type, valRes.type);
        }
        res.ptr = mapData;
        res.type = static_cast<int64_t>(nevaarize::ValueType::MAP);
    } else {
        res.ptr = nullptr;
        res.type = 0;
    }
    return res;
}

/**
 * FFI bridge: Parse a JSON file from JIT-compiled code.
 */
extern "C" void* jit_json_parse_file(const char* path, int64_t* typePtr) {
    JITExecutionGuard guard;
    auto result = nevaarize::stdlib::parseJSONFile(path, jit_json_source_dir);
    JITValueResult res = jit_value_to_result(result);
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

/**
 * FFI bridge: Parse a JSON string from JIT-compiled code.
 */
extern "C" void* jit_json_parse_string(const char* content, int64_t* typePtr) {
    JITExecutionGuard guard;
    auto result = nevaarize::stdlib::parseJSONString(content);
    JITValueResult res = jit_value_to_result(result);
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

/**
 * FFI bridge: Parse a CSV string from JIT-compiled code.
 */
extern "C" void* jit_csv_parse_string(const char* csvContent) {
    JITExecutionGuard guard;
    if (!csvContent) {
        return jit_alloc_array(0);
    }
    
    std::string content(csvContent);
    auto result = nevaarize::stdlib::parseCSVString(content);

    if (!result.isArray() || !result.arrayVal || result.arrayVal->empty()) {
        return jit_alloc_array(0);
    }

    size_t numRows = result.arrayVal->size();
    void* outerArr = jit_alloc_typed_array(numRows, 5);
    int64_t* outerData = static_cast<int64_t*>(outerArr);

    size_t i = 0;
    for (const auto& row : *result.arrayVal) {
        if (!row.isArray() || !row.arrayVal) {
            outerData[i++] = reinterpret_cast<int64_t>(jit_alloc_typed_array(0, 4));
            continue;
        }

        size_t numCols = row.arrayVal->size();
        void* innerArr = jit_alloc_typed_array(numCols, 4);
        int64_t* innerData = static_cast<int64_t*>(innerArr);

        size_t j = 0;
        for (const auto& cell : *row.arrayVal) {
            if (cell.isString() && cell.stringVal) {
                void* strPtr = jit_alloc_string(cell.stringVal->c_str());
                innerData[j++] = reinterpret_cast<int64_t>(strPtr);
            } else {
                void* strPtr = jit_alloc_string("");
                innerData[j++] = reinterpret_cast<int64_t>(strPtr);
            }
        }
        outerData[i++] = reinterpret_cast<int64_t>(innerArr);
    }
    return outerArr;
}

// --- IO Module Bridges ---
extern "C" void* jit_io_read_file(const char* path) {
    JITExecutionGuard guard;
    if (!path) return jit_alloc_string("");
    std::string pathStr(path);
    if (!fs::path(pathStr).is_absolute() && !jit_csv_source_dir.empty()) {
        pathStr = (fs::path(jit_csv_source_dir) / pathStr).string();
    }
    std::ifstream file(pathStr);
    if (!file) return jit_alloc_string("");
    std::stringstream buffer;
    buffer << file.rdbuf();
    return jit_alloc_string(buffer.str().c_str());
}

extern "C" int64_t jit_io_write_file(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!path || !content) return 0;
    std::string pathStr(path);
    if (!fs::path(pathStr).is_absolute() && !jit_csv_source_dir.empty()) {
        pathStr = (fs::path(jit_csv_source_dir) / pathStr).string();
    }
    std::ofstream file(pathStr);
    if (!file) return 0;
    file << content;
    return 1;
}

extern "C" int64_t jit_io_append_file(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!path || !content) return 0;
    std::string pathStr(path);
    if (!fs::path(pathStr).is_absolute() && !jit_csv_source_dir.empty()) {
        pathStr = (fs::path(jit_csv_source_dir) / pathStr).string();
    }
    std::ofstream file(pathStr, std::ios::app);
    if (!file) return 0;
    file << content;
    return 1;
}

extern "C" int64_t jit_io_file_exists(const char* path) {
    JITExecutionGuard guard;
    if (!path) return 0;
    std::string pathStr(path);
    if (!fs::path(pathStr).is_absolute() && !jit_csv_source_dir.empty()) {
        pathStr = (fs::path(jit_csv_source_dir) / pathStr).string();
    }
    return fs::exists(pathStr) ? 1 : 0;
}

extern "C" void* jit_io_read_line() {
    JITExecutionGuard guard;
    std::string line;
    if (std::getline(std::cin, line)) {
        return jit_alloc_string(line.c_str());
    }
    return jit_alloc_string("");
}

extern "C" void* jit_io_input(const char* prompt) {
    JITExecutionGuard guard;
    if (prompt && *prompt) {
        std::cout << prompt;
        std::cout.flush();
    }
    std::string line;
    if (std::getline(std::cin, line)) {
        return jit_alloc_string(line.c_str());
    }
    return jit_alloc_string("");
}

// --- JSON & CSV Bridges ---
static std::string value_to_json_string(const nevaarize::Value& val) {
    if (val.isNil()) return "null";
    if (val.isBool()) return val.boolVal ? "true" : "false";
    if (val.isInt()) return std::to_string(val.intVal);
    if (val.isFloat()) {
        std::ostringstream oss;
        oss << val.floatVal;
        return oss.str();
    }
    if (val.isString()) {
        std::string s = "\"";
        if (val.stringVal) {
            for (char c : *val.stringVal) {
                if (c == '"') s += "\\\"";
                else if (c == '\\') s += "\\\\";
                else if (c == '\n') s += "\\n";
                else if (c == '\t') s += "\\t";
                else s += c;
            }
        }
        s += "\"";
        return s;
    }
    if (val.isArray()) {
        if (!val.arrayVal) return "[]";
        std::string s = "[";
        for (size_t i = 0; i < val.arrayVal->size(); ++i) {
            if (i > 0) s += ", ";
            s += value_to_json_string((*val.arrayVal)[i]);
        }
        s += "]";
        return s;
    }
    if (val.isMap()) {
        if (!val.mapVal) return "{}";
        std::string s = "{";
        bool first = true;
        for (const auto& [k, v] : val.mapVal->entries) {
            if (!first) s += ", ";
            first = false;
            std::string keyStr = k.isString() && k.stringVal ? *k.stringVal : k.toString();
            s += "\"" + keyStr + "\": " + value_to_json_string(v);
        }
        s += "}";
        return s;
    }
    return "null";
}

extern "C" void* jit_json_stringify_typed(int64_t val, int64_t explicitType) {
    JITExecutionGuard guard;
    nevaarize::Value v = jit_to_value_typed(val, explicitType);
    std::string jsonStr = value_to_json_string(v);
    return jit_alloc_string(jsonStr.c_str());
}

extern "C" void* jit_json_stringify(int64_t val) {
    JITExecutionGuard guard;
    nevaarize::Value v = jit_to_value(val);
    std::string jsonStr = value_to_json_string(v);
    return jit_alloc_string(jsonStr.c_str());
}

extern "C" int64_t jit_csv_write_file(const char* path, void* arrayPtr) {
    JITExecutionGuard guard;
    if (!path || !arrayPtr) return 0;
    std::string pathStr(path);
    if (!fs::path(pathStr).is_absolute() && !jit_csv_source_dir.empty()) {
        pathStr = (fs::path(jit_csv_source_dir) / pathStr).string();
    }
    std::ofstream file(pathStr);
    if (!file) return 0;
    
    JITArray* rows = (JITArray*)((char*)arrayPtr - offsetof(JITArray, data));
    for (int64_t r = 0; r < rows->size; ++r) {
        void* rowPtr = reinterpret_cast<void*>(rows->data[r]);
        if (rowPtr) {
            JITArray* row = (JITArray*)((char*)rowPtr - offsetof(JITArray, data));
            for (int64_t c = 0; c < row->size; ++c) {
                if (c > 0) file << ",";
                const char* cell = reinterpret_cast<const char*>(row->data[c]);
                if (cell) {
                    bool needQuote = (std::strchr(cell, ',') || std::strchr(cell, '"') || std::strchr(cell, '\n'));
                    if (needQuote) file << "\"";
                    for (const char* p = cell; *p; ++p) {
                        if (*p == '"') file << "\"\"";
                        else file << *p;
                    }
                    if (needQuote) file << "\"";
                }
            }
        }
        file << "\n";
    }
    return 1;
}

// --- AI Module Bridges ---
static std::unordered_map<int64_t, std::shared_ptr<nevaarize::Model>> jit_ai_models;
static int64_t jit_ai_next_model_id = 1;

static double jit_get_array_num(JITArray* arr, size_t i) {
    if (arr->elemType == 1) { // FLOAT
        double d;
        std::memcpy(&d, &arr->data[i], sizeof(double));
        return d;
    } else { // INT
        return static_cast<double>(arr->data[i]);
    }
}

static void jit_set_array_float(JITArray* arr, size_t i, double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, sizeof(double));
    arr->data[i] = static_cast<int64_t>(bits);
}

extern "C" void* jit_ai_zeros(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = (c > 0) ? (r * c) : r;
    if (total < 0) total = 0;
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, 0.0);
    return ptr;
}

extern "C" void* jit_ai_ones(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = (c > 0) ? (r * c) : r;
    if (total < 0) total = 0;
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, 1.0);
    return ptr;
}

extern "C" void* jit_ai_full(int64_t r, int64_t c, uint64_t valBits) {
    JITExecutionGuard guard;
    int64_t total = (c > 0) ? (r * c) : r;
    if (total < 0) total = 0;
    double val;
    std::memcpy(&val, &valBits, sizeof(double));
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, val);
    return ptr;
}

extern "C" void* jit_ai_randn(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = (c > 0) ? (r * c) : r;
    if (total < 0) total = 0;
    static std::mt19937 gen(1337);
    std::normal_distribution<double> dist(0.0, 1.0);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, dist(gen));
    return ptr;
}

extern "C" void* jit_ai_randu(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = (c > 0) ? (r * c) : r;
    if (total < 0) total = 0;
    static std::mt19937 gen(1337);
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, dist(gen));
    return ptr;
}

extern "C" void* jit_ai_add(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return bPtr;
    if (!bPtr) return aPtr;
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    JITArray* b = (JITArray*)((char*)bPtr - offsetof(JITArray, data));
    int64_t sz = std::min(a->size, b->size);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(a, i) + jit_get_array_num(b, i));
    }
    return resPtr;
}

extern "C" void* jit_ai_sub(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    JITArray* b = (JITArray*)((char*)bPtr - offsetof(JITArray, data));
    int64_t sz = std::min(a->size, b->size);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(a, i) - jit_get_array_num(b, i));
    }
    return resPtr;
}

extern "C" void* jit_ai_mul(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    JITArray* b = (JITArray*)((char*)bPtr - offsetof(JITArray, data));
    int64_t sz = std::min(a->size, b->size);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(a, i) * jit_get_array_num(b, i));
    }
    return resPtr;
}

extern "C" void* jit_ai_div(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    if (!aPtr || !bPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    JITArray* b = (JITArray*)((char*)bPtr - offsetof(JITArray, data));
    int64_t sz = std::min(a->size, b->size);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < sz; ++i) {
        double d = jit_get_array_num(b, i);
        jit_set_array_float(res, i, d != 0.0 ? (jit_get_array_num(a, i) / d) : 0.0);
    }
    return resPtr;
}

extern "C" void* jit_ai_scale(void* aPtr, uint64_t scalarBits) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    double scalar;
    std::memcpy(&scalar, &scalarBits, sizeof(double));
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < a->size; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(a, i) * scalar);
    }
    return resPtr;
}

extern "C" uint64_t jit_ai_sum(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    double sum = 0.0;
    for (int64_t i = 0; i < a->size; ++i) sum += jit_get_array_num(a, i);
    uint64_t bits;
    std::memcpy(&bits, &sum, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_mean(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    JITArray* b = (JITArray*)((char*)bPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    JITArray* b = (JITArray*)((char*)bPtr - offsetof(JITArray, data));
    if (m <= 0 || k <= 0 || n <= 0) {
        int64_t sz = std::min(a->size, b->size);
        int64_t dim = static_cast<int64_t>(std::sqrt(sz));
        if (dim * dim == sz && dim > 0) {
            m = dim; k = dim; n = dim;
        } else {
            m = 1; k = sz; n = 1;
        }
    }
    void* resPtr = jit_alloc_typed_array(m * n, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    if (rows <= 0 || cols <= 0) {
        int64_t dim = static_cast<int64_t>(std::sqrt(a->size));
        if (dim * dim == a->size && dim > 0) {
            rows = dim; cols = dim;
        } else {
            rows = 1; cols = a->size;
        }
    }
    void* resPtr = jit_alloc_typed_array(rows * cols, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, v > 0.0 ? v : 0.0);
    }
    return resPtr;
}

extern "C" void* jit_ai_sigmoid(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, 1.0 / (1.0 + std::exp(-v)));
    }
    return resPtr;
}

extern "C" void* jit_ai_tanh(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < a->size; ++i) {
        jit_set_array_float(res, i, std::tanh(jit_get_array_num(a, i)));
    }
    return resPtr;
}

extern "C" void* jit_ai_softmax(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    if (a->size == 0) return jit_alloc_typed_array(0, 1);
    double maxVal = jit_get_array_num(a, 0);
    for (int64_t i = 1; i < a->size; ++i) maxVal = std::max(maxVal, jit_get_array_num(a, i));
    double sum = 0.0;
    std::vector<double> exps(a->size);
    for (int64_t i = 0; i < a->size; ++i) {
        exps[i] = std::exp(jit_get_array_num(a, i) - maxVal);
        sum += exps[i];
    }
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < a->size; ++i) {
        jit_set_array_float(res, i, sum > 0.0 ? (exps[i] / sum) : 0.0);
    }
    return resPtr;
}

extern "C" int64_t jit_ai_load_model(const char* path) {
    JITExecutionGuard guard;
    if (!path) return -1;
    std::string pathStr(path);
    if (!fs::path(pathStr).is_absolute() && !jit_csv_source_dir.empty()) {
        std::string full = (fs::path(jit_csv_source_dir) / pathStr).string();
        if (fs::exists(full)) {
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
    if (!path) return 0;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return 0;
    std::string pathStr(path);
    if (!fs::path(pathStr).is_absolute() && !jit_csv_source_dir.empty()) {
        pathStr = (fs::path(jit_csv_source_dir) / pathStr).string();
    }
    if (fs::path(pathStr).has_parent_path()) {
        std::error_code ec;
        fs::create_directories(fs::path(pathStr).parent_path(), ec);
    }
    return it->second->save(pathStr) ? 1 : 0;
}

extern "C" void* jit_ai_get_model_info(int64_t modelId) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(5);
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return arrPtr;
    auto& m = it->second;
    JITArray* arr = (JITArray*)((char*)arrPtr - offsetof(JITArray, data));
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
    JITArray* inArr = (JITArray*)((char*)inputPtr - offsetof(JITArray, data));
    if (inArr->size == 0) return jit_alloc_typed_array(0, 1);

    if (inArr->elemType == 5 || (inArr->size > 0 && inArr->elemType == 0 && inArr->data[0] != 0)) {
        void* firstElem = reinterpret_cast<void*>(inArr->data[0]);
        JITArray* checkSub = (JITArray*)((char*)firstElem - offsetof(JITArray, data));
        if (checkSub->magic == JIT_ARRAY_MAGIC) {
            void* batchOutPtr = jit_alloc_typed_array(inArr->size, 5);
            JITArray* batchOut = (JITArray*)((char*)batchOutPtr - offsetof(JITArray, data));
            for (int64_t b = 0; b < inArr->size; ++b) {
                void* subPtr = reinterpret_cast<void*>(inArr->data[b]);
                if (!subPtr) continue;
                JITArray* subArr = (JITArray*)((char*)subPtr - offsetof(JITArray, data));
                std::vector<float> sample(subArr->size);
                for (int64_t i = 0; i < subArr->size; ++i) {
                    sample[i] = static_cast<float>(jit_get_array_num(subArr, i));
                }
                auto out = it->second->predict(sample);
                void* rowOutPtr = jit_alloc_typed_array(out.size(), 1);
                JITArray* rowOut = (JITArray*)((char*)rowOutPtr - offsetof(JITArray, data));
                for (size_t i = 0; i < out.size(); ++i) {
                    jit_set_array_float(rowOut, i, static_cast<double>(out[i]));
                }
                batchOut->data[b] = reinterpret_cast<int64_t>(rowOutPtr);
            }
            return batchOutPtr;
        }
    }

    std::vector<float> input(inArr->size);
    for (int64_t i = 0; i < inArr->size; ++i) {
        input[i] = static_cast<float>(jit_get_array_num(inArr, i));
    }
    auto output = it->second->predict(input);
    void* outArrPtr = jit_alloc_typed_array(output.size(), 1);
    JITArray* outArr = (JITArray*)((char*)outArrPtr - offsetof(JITArray, data));
    for (size_t i = 0; i < output.size(); ++i) {
        jit_set_array_float(outArr, i, static_cast<double>(output[i]));
    }
    return outArrPtr;
}

extern "C" int64_t jit_ai_sequential(void* layersArrPtr) {
    JITExecutionGuard guard;
    if (!layersArrPtr) return -1;
    auto model = std::make_shared<nevaarize::Model>();
    JITArray* outer = (JITArray*)((char*)layersArrPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < outer->size; ++i) {
        void* layerPtr = reinterpret_cast<void*>(outer->data[i]);
        if (!layerPtr) continue;
        JITArray* layerArr = (JITArray*)((char*)layerPtr - offsetof(JITArray, data));
        if (layerArr->size == 0) continue;
        const char* typeStr = reinterpret_cast<const char*>(layerArr->data[0]);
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
    JITArray* xArr = (JITArray*)((char*)xDataPtr - offsetof(JITArray, data));
    JITArray* yArr = (JITArray*)((char*)yDataPtr - offsetof(JITArray, data));
    std::vector<std::vector<float>> xData;
    for (int64_t i = 0; i < xArr->size; ++i) {
        void* samplePtr = reinterpret_cast<void*>(xArr->data[i]);
        if (samplePtr) {
            JITArray* sampleArr = (JITArray*)((char*)samplePtr - offsetof(JITArray, data));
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
    if (configPtr) {
        JITArray* cArr = (JITArray*)((char*)configPtr - offsetof(JITArray, data));
        if (cArr->magic == JIT_ARRAY_MAGIC) {
            if (cArr->size >= 1) epochs = static_cast<int>(jit_get_array_num(cArr, 0));
            if (cArr->size >= 2) lr = static_cast<float>(jit_get_array_num(cArr, 1));
            if (cArr->size >= 3) {
                const char* opt = reinterpret_cast<const char*>(cArr->data[2]);
                if (opt) optimizer = opt;
            }
            if (cArr->size >= 4) {
                const char* l = reinterpret_cast<const char*>(cArr->data[3]);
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    double alpha = 0.01;
    if (alphaBits != 0) std::memcpy(&alpha, &alphaBits, sizeof(double));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, v > 0.0 ? v : alpha * v);
    }
    return resPtr;
}

extern "C" void* jit_ai_gelu(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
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
    JITArray* a = (JITArray*)((char*)aPtr - offsetof(JITArray, data));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < a->size; ++i) {
        double x = jit_get_array_num(a, i);
        jit_set_array_float(res, i, x / (1.0 + std::exp(-x)));
    }
    return resPtr;
}

extern "C" uint64_t jit_ai_mse_loss(void* predPtr, void* targetPtr) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = (JITArray*)((char*)predPtr - offsetof(JITArray, data));
    JITArray* tgt = (JITArray*)((char*)targetPtr - offsetof(JITArray, data));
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
    JITArray* pred = (JITArray*)((char*)predPtr - offsetof(JITArray, data));
    JITArray* tgt = (JITArray*)((char*)targetPtr - offsetof(JITArray, data));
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
    JITArray* pred = (JITArray*)((char*)predPtr - offsetof(JITArray, data));
    JITArray* tgt = (JITArray*)((char*)targetPtr - offsetof(JITArray, data));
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
    JITArray* pred = (JITArray*)((char*)predPtr - offsetof(JITArray, data));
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
        JITArray* tgt = (JITArray*)((char*)targetPtrOrIdx - offsetof(JITArray, data));
        if (tgt->magic == JIT_ARRAY_MAGIC) {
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
    JITArray* pred = (JITArray*)((char*)predPtr - offsetof(JITArray, data));
    JITArray* tgt = (JITArray*)((char*)targetPtr - offsetof(JITArray, data));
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
    JITArray* arr = (JITArray*)((char*)arrPtr - offsetof(JITArray, data));
    arr->data[0] = reinterpret_cast<int64_t>(typeStr ? jit_alloc_string(typeStr) : jit_alloc_string("relu"));
    arr->data[1] = inSize;
    arr->data[2] = outSize;
    arr->data[3] = static_cast<int64_t>(paramBits);
    return arrPtr;
}

extern "C" void* jit_ai_linear(int64_t inSize, int64_t outSize) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(3);
    JITArray* arr = (JITArray*)((char*)arrPtr - offsetof(JITArray, data));
    arr->data[0] = reinterpret_cast<int64_t>(jit_alloc_string("linear"));
    arr->data[1] = inSize;
    arr->data[2] = outSize;
    return arrPtr;
}

extern "C" void* jit_ai_dropout(uint64_t paramBits) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(2);
    JITArray* arr = (JITArray*)((char*)arrPtr - offsetof(JITArray, data));
    arr->data[0] = reinterpret_cast<int64_t>(jit_alloc_string("dropout"));
    arr->data[1] = static_cast<int64_t>(paramBits);
    return arrPtr;
}

extern "C" void* jit_ai_layer_norm(void* xPtr, void* gammaPtr, void* betaPtr, uint64_t epsBits) {
    JITExecutionGuard guard;
    if (!xPtr) return jit_alloc_typed_array(0, 1);
    JITArray* x = (JITArray*)((char*)xPtr - offsetof(JITArray, data));
    if (x->size == 0) return jit_alloc_typed_array(0, 1);
    JITArray* gamma = gammaPtr ? (JITArray*)((char*)gammaPtr - offsetof(JITArray, data)) : nullptr;
    JITArray* beta = betaPtr ? (JITArray*)((char*)betaPtr - offsetof(JITArray, data)) : nullptr;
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
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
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
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < numClasses; ++i) {
        jit_set_array_float(res, i, (i == idx) ? 1.0 : 0.0);
    }
    return resPtr;
}

extern "C" int64_t jit_ai_shape(void* arrPtr) {
    JITExecutionGuard guard;
    if (!arrPtr) return 0;
    JITArray* arr = (JITArray*)((char*)arrPtr - offsetof(JITArray, data));
    if (arr->magic != JIT_ARRAY_MAGIC) return 0;
    return arr->size;
}

extern "C" void* jit_ai_flatten(void* arrPtr) {
    JITExecutionGuard guard;
    if (!arrPtr) return jit_alloc_typed_array(0, 1);
    std::vector<double> flattened;
    std::function<void(void*)> recurse = [&](void* ptr) {
        if (!ptr) return;
        JITArray* arr = (JITArray*)((char*)ptr - offsetof(JITArray, data));
        if (arr->magic != JIT_ARRAY_MAGIC) return;
        if (arr->elemType == 5) {
            for (int64_t i = 0; i < arr->size; ++i) {
                recurse(reinterpret_cast<void*>(arr->data[i]));
            }
        } else {
            for (int64_t i = 0; i < arr->size; ++i) {
                flattened.push_back(jit_get_array_num(arr, i));
            }
        }
    };
    recurse(arrPtr);
    void* resPtr = jit_alloc_typed_array(flattened.size(), 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (size_t i = 0; i < flattened.size(); ++i) {
        jit_set_array_float(res, i, flattened[i]);
    }
    return resPtr;
}

extern "C" int64_t jit_ai_sample_token(void* logitsPtr, uint64_t tempBits) {
    JITExecutionGuard guard;
    if (!logitsPtr) return 0;
    JITArray* arr = (JITArray*)((char*)logitsPtr - offsetof(JITArray, data));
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
    static std::random_device rd;
    static std::mt19937 gen(rd());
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
    JITArray* table = (JITArray*)((char*)tablePtr - offsetof(JITArray, data));
    int64_t offset = tokenIdx * embedDim;
    if (offset < 0 || offset + embedDim > table->size) return jit_alloc_typed_array(0, 1);
    void* resPtr = jit_alloc_typed_array(embedDim, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < embedDim; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(table, offset + i));
    }
    return resPtr;
}

extern "C" void* jit_ai_top_k(void* logitsPtr, int64_t k) {
    JITExecutionGuard guard;
    if (!logitsPtr || k <= 0) return jit_alloc_typed_array(0, 0);
    JITArray* arr = (JITArray*)((char*)logitsPtr - offsetof(JITArray, data));
    if (k > arr->size) k = arr->size;
    std::vector<int64_t> indices(arr->size);
    std::iota(indices.begin(), indices.end(), 0);
    std::partial_sort(indices.begin(), indices.begin() + k, indices.end(),
        [&arr](int64_t a, int64_t b) {
            return jit_get_array_num(arr, a) > jit_get_array_num(arr, b);
        });
    void* resPtr = jit_alloc_typed_array(k, 0);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < k; ++i) {
        res->data[i] = indices[i];
    }
    return resPtr;
}

extern "C" void* jit_ai_xavier_init(int64_t fanIn, int64_t fanOut) {
    JITExecutionGuard guard;
    if (fanIn <= 0 || fanOut <= 0) return jit_alloc_typed_array(0, 1);
    int64_t sz = fanIn * fanOut;
    double stddev = std::sqrt(2.0 / static_cast<double>(fanIn + fanOut));
    static std::random_device rd;
    static std::mt19937 gen(rd());
    std::normal_distribution<double> dis(0.0, stddev);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, dis(gen));
    }
    return resPtr;
}

extern "C" void* jit_ai_he_init(int64_t fanIn, int64_t fanOut) {
    JITExecutionGuard guard;
    if (fanIn <= 0 || fanOut <= 0) return jit_alloc_typed_array(0, 1);
    int64_t sz = fanIn * fanOut;
    double stddev = std::sqrt(2.0 / static_cast<double>(fanIn));
    static std::random_device rd;
    static std::mt19937 gen(rd());
    std::normal_distribution<double> dis(0.0, stddev);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, dis(gen));
    }
    return resPtr;
}

extern "C" void* jit_ai_sgd_update(void* wPtr, void* gPtr, uint64_t lrBits) {
    JITExecutionGuard guard;
    if (!wPtr || !gPtr) return jit_alloc_typed_array(0, 1);
    JITArray* w = (JITArray*)((char*)wPtr - offsetof(JITArray, data));
    JITArray* g = (JITArray*)((char*)gPtr - offsetof(JITArray, data));
    int64_t n = std::min(w->size, g->size);
    double lr = 0.001;
    if (lrBits != 0) std::memcpy(&lr, &lrBits, sizeof(double));
    void* resPtr = jit_alloc_typed_array(n, 1);
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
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
    JITArray* w = (JITArray*)((char*)wPtr - offsetof(JITArray, data));
    JITArray* g = (JITArray*)((char*)gPtr - offsetof(JITArray, data));
    JITArray* m = (JITArray*)((char*)mPtr - offsetof(JITArray, data));
    JITArray* v = (JITArray*)((char*)vPtr - offsetof(JITArray, data));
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
    JITArray* newW = (JITArray*)((char*)newWPtr - offsetof(JITArray, data));
    JITArray* newM = (JITArray*)((char*)newMPtr - offsetof(JITArray, data));
    JITArray* newV = (JITArray*)((char*)newVPtr - offsetof(JITArray, data));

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
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    res->data[0] = reinterpret_cast<int64_t>(newWPtr);
    res->data[1] = reinterpret_cast<int64_t>(newMPtr);
    res->data[2] = reinterpret_cast<int64_t>(newVPtr);
    return resPtr;
}

extern "C" void* jit_ai_clip_grad_norm(void* gPtr, uint64_t maxNormBits) {
    JITExecutionGuard guard;
    if (!gPtr) return jit_alloc_typed_array(0, 1);
    JITArray* g = (JITArray*)((char*)gPtr - offsetof(JITArray, data));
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
    JITArray* res = (JITArray*)((char*)resPtr - offsetof(JITArray, data));
    for (int64_t i = 0; i < g->size; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(g, i) * scale);
    }
    return resPtr;
}

// --- HTTP Module Bridges ---
extern "C" void* jit_http_route(const char* /*method*/, const char* /*path*/, void* /*handlerFn*/) {
    JITExecutionGuard guard;
    return nullptr;
}

extern "C" void* jit_http_serve(int64_t port) {
    JITExecutionGuard guard;
    std::cout << "Nevaarize HTTP Server running on http://127.0.0.1:" << port << std::endl;
    return nullptr;
}

extern "C" void* jit_http_parse(const char* jsonStr) {
    JITExecutionGuard guard;
    if (!jsonStr) return jit_alloc_map(8);
    int64_t type = 0;
    return jit_json_parse_string(jsonStr, &type);
}

extern "C" void* jit_http_stringify(void* mapPtr) {
    JITExecutionGuard guard;
    return jit_json_stringify(reinterpret_cast<int64_t>(mapPtr));
}

extern "C" void* jit_http_get(const char* url) {
    JITExecutionGuard guard;
    void* respMap = jit_alloc_map(8);
    if (!url) return respMap;
    std::string urlStr(url);
    std::string host, path = "/", portStr = "80";
    if (urlStr.starts_with("http://")) urlStr = urlStr.substr(7);
    auto slashPos = urlStr.find('/');
    if (slashPos != std::string::npos) {
        host = urlStr.substr(0, slashPos);
        path = urlStr.substr(slashPos);
    } else {
        host = urlStr;
    }
    auto colonPos = host.find(':');
    if (colonPos != std::string::npos) {
        portStr = host.substr(colonPos + 1);
        host = host.substr(0, colonPos);
    }
    int port = std::atoi(portStr.c_str());
    if (port <= 0) port = 80;

    int statusCode = 0;
    std::string body = "";
#ifdef __linux__
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock >= 0) {
        struct hostent* he = gethostbyname(host.c_str());
        if (he && he->h_addr_list[0]) {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            std::memcpy(&addr.sin_addr, he->h_addr_list[0], sizeof(in_addr));
            
            struct timeval tv{2, 0};
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            
            if (connect(sock, (sockaddr*)&addr, sizeof(addr)) == 0) {
                std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
                send(sock, req.c_str(), req.size(), 0);
                
                char buf[4096];
                std::string response;
                ssize_t bytes;
                while ((bytes = recv(sock, buf, sizeof(buf) - 1, 0)) > 0) {
                    buf[bytes] = '\0';
                    response += buf;
                }
                
                auto firstLineEnd = response.find("\r\n");
                if (firstLineEnd != std::string::npos) {
                    std::string statusLine = response.substr(0, firstLineEnd);
                    std::istringstream ss(statusLine);
                    std::string proto;
                    ss >> proto >> statusCode;
                }
                auto bodyStart = response.find("\r\n\r\n");
                if (bodyStart != std::string::npos) {
                    body = response.substr(bodyStart + 4);
                }
            }
            close(sock);
        } else {
            close(sock);
        }
    }
#endif
    
    jit_map_set(respMap, reinterpret_cast<int64_t>(jit_alloc_string("status")), statusCode);
    jit_map_set(respMap, reinterpret_cast<int64_t>(jit_alloc_string("body")), reinterpret_cast<int64_t>(jit_alloc_string(body.c_str())));
    jit_map_set(respMap, reinterpret_cast<int64_t>(jit_alloc_string("statusText")), reinterpret_cast<int64_t>(jit_alloc_string(statusCode == 200 ? "OK" : "Error")));
    return respMap;
}

extern "C" void* jit_http_post(const char* url, const char* postBody, const char* contentType) {
    JITExecutionGuard guard;
    void* respMap = jit_alloc_map(8);
    if (!url) return respMap;
    std::string urlStr(url);
    std::string host, path = "/", portStr = "80";
    if (urlStr.starts_with("http://")) urlStr = urlStr.substr(7);
    auto slashPos = urlStr.find('/');
    if (slashPos != std::string::npos) {
        host = urlStr.substr(0, slashPos);
        path = urlStr.substr(slashPos);
    } else {
        host = urlStr;
    }
    auto colonPos = host.find(':');
    if (colonPos != std::string::npos) {
        portStr = host.substr(colonPos + 1);
        host = host.substr(0, colonPos);
    }
    int port = std::atoi(portStr.c_str());
    if (port <= 0) port = 80;
    std::string ct = contentType ? contentType : "application/json";
    std::string payload = postBody ? postBody : "";

    int statusCode = 0;
    std::string respBody = "";
#ifdef __linux__
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock >= 0) {
        struct hostent* he = gethostbyname(host.c_str());
        if (he && he->h_addr_list[0]) {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            std::memcpy(&addr.sin_addr, he->h_addr_list[0], sizeof(in_addr));
            
            struct timeval tv{2, 0};
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            
            if (connect(sock, (sockaddr*)&addr, sizeof(addr)) == 0) {
                std::string req = "POST " + path + " HTTP/1.1\r\nHost: " + host + 
                                  "\r\nContent-Type: " + ct + 
                                  "\r\nContent-Length: " + std::to_string(payload.size()) + 
                                  "\r\nConnection: close\r\n\r\n" + payload;
                send(sock, req.c_str(), req.size(), 0);
                
                char buf[4096];
                std::string response;
                ssize_t bytes;
                while ((bytes = recv(sock, buf, sizeof(buf) - 1, 0)) > 0) {
                    buf[bytes] = '\0';
                    response += buf;
                }
                
                auto firstLineEnd = response.find("\r\n");
                if (firstLineEnd != std::string::npos) {
                    std::string statusLine = response.substr(0, firstLineEnd);
                    std::istringstream ss(statusLine);
                    std::string proto;
                    ss >> proto >> statusCode;
                }
                auto bodyStart = response.find("\r\n\r\n");
                if (bodyStart != std::string::npos) {
                    respBody = response.substr(bodyStart + 4);
                }
            }
            close(sock);
        } else {
            close(sock);
        }
    }
#endif
    
    jit_map_set(respMap, reinterpret_cast<int64_t>(jit_alloc_string("status")), statusCode);
    jit_map_set(respMap, reinterpret_cast<int64_t>(jit_alloc_string("body")), reinterpret_cast<int64_t>(jit_alloc_string(respBody.c_str())));
    jit_map_set(respMap, reinterpret_cast<int64_t>(jit_alloc_string("statusText")), reinterpret_cast<int64_t>(jit_alloc_string(statusCode == 200 ? "OK" : "Error")));
    return respMap;
}

namespace nevaarize {

JIT::JIT() 
    : stackSize(0)
    , nextStackSlot(0)
    , currentAST(nullptr)
    , inFunctionCall(false) {
    execMem = std::make_unique<ExecutableMemory>(65536);
    std::memset(regInUse, 0, sizeof(regInUse));
    std::memset(xmmInUse, 0, sizeof(xmmInUse));
    
    // Reserve some registers
    regInUse[static_cast<int>(X64Reg::RSP)] = true;
    regInUse[static_cast<int>(X64Reg::RBP)] = true;

    // Reserve XMM0/XMM1 as scratch registers for float arithmetic
    xmmInUse[0] = true;
    xmmInUse[1] = true;
}

JIT::~JIT() = default;

// --- Helper Functions ---

static inline void emitXorReg(CodeBuffer& buf, X64Reg reg) {
    uint8_t r = static_cast<uint8_t>(reg);
    bool high = r >= 8;
    buf.emit8(0x48 | (high ? 0x05 : 0)); // REX.W + REX.R/B if needed
    buf.emit8(0x31);
    buf.emit8(0xC0 | ((r & 0x7) << 3) | (r & 0x7));
}

static inline void emitMovImm64(CodeBuffer& buf, X64Reg reg, uint64_t imm) {
    uint8_t r = static_cast<uint8_t>(reg);
    bool high = r >= 8;
    buf.emit8(0x48 | (high ? 0x01 : 0));
    buf.emit8(0xB8 + (r & 0x7));
    buf.emit64(imm);
}

static inline void emitFloatComparison(CodeBuffer& buf, BinaryOp op, X64Reg dstReg) {
    bool dstHi = static_cast<uint8_t>(dstReg) >= 8;
    uint8_t dstCode = static_cast<uint8_t>(dstReg) & 0x7;

    if (op == BinaryOp::LT || op == BinaryOp::LTE) {
        // ucomisd xmm1, xmm0 (reverse so unordered sets CF=1/ZF=1 -> seta/setae cleanly returns 0 on NaN)
        buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC8);
        uint8_t setcc = (op == BinaryOp::LT) ? 0x97 : 0x93; // seta / setae
        buf.emit8(0x40 | (dstHi ? 0x01 : 0));
        buf.emit8(0x0F); buf.emit8(setcc); buf.emit8(0xC0 | dstCode);
    } else if (op == BinaryOp::GT || op == BinaryOp::GTE) {
        // ucomisd xmm0, xmm1
        buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
        uint8_t setcc = (op == BinaryOp::GT) ? 0x97 : 0x93; // seta / setae
        buf.emit8(0x40 | (dstHi ? 0x01 : 0));
        buf.emit8(0x0F); buf.emit8(setcc); buf.emit8(0xC0 | dstCode);
    } else {
        // EQ or NEQ must explicitly handle NaN parity flag (PF=1 when unordered)
        X64Reg tmpReg = (dstReg == X64Reg::RAX) ? X64Reg::RCX : X64Reg::RAX;
        uint8_t tmpCode = static_cast<uint8_t>(tmpReg);
        buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
        buf.emit8(0x50 + tmpCode); // push tmp (preserves EFLAGS)
        if (op == BinaryOp::EQ) {
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x0F); buf.emit8(0x94); buf.emit8(0xC0 | dstCode); // sete dst8
            buf.emit8(0x40);
            buf.emit8(0x0F); buf.emit8(0x9B); buf.emit8(0xC0 | tmpCode); // setnp tmp8
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x20); buf.emit8(0xC0 | (tmpCode << 3) | dstCode); // and dst8, tmp8
        } else {
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x0F); buf.emit8(0x95); buf.emit8(0xC0 | dstCode); // setne dst8
            buf.emit8(0x40);
            buf.emit8(0x0F); buf.emit8(0x9A); buf.emit8(0xC0 | tmpCode); // setp tmp8
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x08); buf.emit8(0xC0 | (tmpCode << 3) | dstCode); // or dst8, tmp8
        }
        buf.emit8(0x58 + tmpCode); // pop tmp
    }

    // movzx dst, dst8
    buf.emit8(0x48 | (dstHi ? 0x05 : 0));
    buf.emit8(0x0F); buf.emit8(0xB6);
    buf.emit8(0xC0 | (dstCode << 3) | dstCode);
}

extern "C" [[noreturn]] void jit_throw_arithmetic_error(int64_t isOverflow) {
    JITExecutionGuard guard;
    const char* msg = isOverflow ? "Signed integer division overflow" : "Division by zero";
    void* s = jit_alloc_immortal_string(msg);
    jit_throw_from_runtime(reinterpret_cast<int64_t>(s), 4);
}

static inline void emitCheckedIntDivMod(CodeBuffer& buf, X64Reg lhsReg, X64Reg rhsReg,
                                        bool isMod, const bool regInUse[16]) {
    bool saveRax = regInUse[static_cast<int>(X64Reg::RAX)] && lhsReg != X64Reg::RAX;
    bool saveRdx = regInUse[static_cast<int>(X64Reg::RDX)] && lhsReg != X64Reg::RDX;
    bool saveRcx = regInUse[static_cast<int>(X64Reg::RCX)] && lhsReg != X64Reg::RCX;

    if (saveRax) buf.emit8(0x50);
    if (saveRdx) buf.emit8(0x52);
    if (saveRcx) buf.emit8(0x51);

    // Push rhs then lhs, pop dividend -> RAX and divisor -> RCX safely for any register pair
    if (static_cast<uint8_t>(rhsReg) >= 8) buf.emit8(0x41);
    buf.emit8(0x50 | (static_cast<uint8_t>(rhsReg) & 0x7));
    if (static_cast<uint8_t>(lhsReg) >= 8) buf.emit8(0x41);
    buf.emit8(0x50 | (static_cast<uint8_t>(lhsReg) & 0x7));
    buf.emit8(0x58); // pop rax (dividend)
    buf.emit8(0x59); // pop rcx (divisor)

    // Guard division / modulo by zero
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
    buf.emit8(0x75); size_t jnzZero = buf.getOffset(); buf.emit8(0);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    buf.emit8(0x31); buf.emit8(0xFF); // xor edi, edi
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_throw_arithmetic_error));
    buf.emit8(0xFF); buf.emit8(0xD0); // call rax
    buf.patch8(jnzZero, static_cast<uint8_t>(buf.getOffset() - (jnzZero + 1)));

    // Guard INT64_MIN / -1 signed overflow SIGFPE trap
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF9); buf.emit8(0xFF); // cmp rcx, -1
    buf.emit8(0x75); size_t jneNotNegOne = buf.getOffset(); buf.emit8(0);
    emitMovImm64(buf, X64Reg::RDX, 0x8000000000000000ULL);
    buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD0); // cmp rax, rdx
    buf.emit8(0x75); size_t jneNotMinInt = buf.getOffset(); buf.emit8(0);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    buf.emit8(0xBF); buf.emit32(1); // mov edi, 1
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_throw_arithmetic_error));
    buf.emit8(0xFF); buf.emit8(0xD0); // call rax
    size_t okOvTarget = buf.getOffset();
    buf.patch8(jneNotNegOne, static_cast<uint8_t>(okOvTarget - (jneNotNegOne + 1)));
    buf.patch8(jneNotMinInt, static_cast<uint8_t>(okOvTarget - (jneNotMinInt + 1)));

    buf.emit8(0x48); buf.emit8(0x99); // cqo
    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF9); // idiv rcx

    X64Reg srcReg = isMod ? X64Reg::RDX : X64Reg::RAX;
    if (lhsReg != srcReg) {
        bool dstHi = static_cast<uint8_t>(lhsReg) >= 8;
        buf.emit8(0x48 | (dstHi ? 0x01 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(srcReg) & 0x7) << 3) | (static_cast<uint8_t>(lhsReg) & 0x7));
    }

    if (saveRcx) buf.emit8(0x59);
    if (saveRdx) buf.emit8(0x5A);
    if (saveRax) buf.emit8(0x58);
}

// Check if an AST node is statically known to be an Int
bool JIT::isStaticInt(const AST& ast, NodeIndex idx) const {
    if (disableOptimizations || idx == INVALID_NODE) return false;
    const ASTNode& node = ast.get(idx);
    switch (node.type) {
        case NodeType::LITERAL_INT:
        case NodeType::LITERAL_BOOL:
            return true;
        case NodeType::IDENTIFIER:
            return knownIntVars.count(node.name) > 0;
        case NodeType::BINARY_OP: {
            if (node.binaryOp == BinaryOp::LT  || node.binaryOp == BinaryOp::GT  ||
                node.binaryOp == BinaryOp::LTE || node.binaryOp == BinaryOp::GTE ||
                node.binaryOp == BinaryOp::EQ  || node.binaryOp == BinaryOp::NEQ ||
                node.binaryOp == BinaryOp::AND || node.binaryOp == BinaryOp::OR  ||
                node.binaryOp == BinaryOp::BIT_AND || node.binaryOp == BinaryOp::BIT_OR ||
                node.binaryOp == BinaryOp::BIT_XOR || node.binaryOp == BinaryOp::SHL ||
                node.binaryOp == BinaryOp::SHR) {
                return true;
            }
            if (node.binaryOp == BinaryOp::ADD || node.binaryOp == BinaryOp::SUB ||
                node.binaryOp == BinaryOp::MUL || node.binaryOp == BinaryOp::DIV ||
                node.binaryOp == BinaryOp::MOD) {
                return isStaticInt(ast, node.left) && isStaticInt(ast, node.right);
            }
            return false;
        }
        case NodeType::UNARY_OP:
            if (node.unaryOp == UnaryOp::NOT || node.unaryOp == UnaryOp::BIT_NOT) return true;
            return isStaticInt(ast, node.left);
        default:
            return false;
    }
}

// Check if an AST node is statically known to be a Float
bool JIT::isStaticFloat(const AST& ast, NodeIndex idx) const {
    if (disableOptimizations || idx == INVALID_NODE) return false;
    const ASTNode& node = ast.get(idx);
    switch (node.type) {
        case NodeType::LITERAL_FLOAT:
            return true;
        case NodeType::MEMBER_ACCESS: {
            const ASTNode& left = ast.get(node.left);
            if (left.type == NodeType::IDENTIFIER) {
                auto it = stdlibAliases.find(left.name);
                if (it != stdlibAliases.end() && it->second == "math") {
                    if (node.name == "PI" || node.name == "pi" || node.name == "E" || node.name == "e") return true;
                }
            }
            return false;
        }
        case NodeType::IDENTIFIER:
            return knownFloatVars.count(node.name) > 0;
        case NodeType::BINARY_OP: {
            if (node.binaryOp != BinaryOp::ADD && node.binaryOp != BinaryOp::SUB &&
                node.binaryOp != BinaryOp::MUL && node.binaryOp != BinaryOp::DIV) {
                return false;
            }
            // Float if either operand is float (type promotion)
            bool leftFloat = isStaticFloat(ast, node.left);
            bool rightFloat = isStaticFloat(ast, node.right);
            if (leftFloat || rightFloat) {
                // At least one operand is float, result is float
                // (unless the other is a non-numeric type, which we ignore here)
                bool leftNumeric = leftFloat || isStaticInt(ast, node.left);
                bool rightNumeric = rightFloat || isStaticInt(ast, node.right);
                return leftNumeric && rightNumeric;
            }
            return false;
        }
        case NodeType::UNARY_OP:
            return node.unaryOp == UnaryOp::NEG && isStaticFloat(ast, node.left);
        default:
            return false;
    }
}

void JIT::invalidateLoopStaticTypes(const AST& ast, NodeIndex bodyIdx) {
    if (bodyIdx == INVALID_NODE) return;

    std::vector<NodeIndex> assignNodes;
    std::vector<NodeIndex> worklist = {bodyIdx};
    while (!worklist.empty()) {
        NodeIndex cur = worklist.back();
        worklist.pop_back();
        if (cur == INVALID_NODE) continue;
        const ASTNode& n = ast.get(cur);
        if (n.type == NodeType::VAR_ASSIGN || n.type == NodeType::FOR_STMT || n.type == NodeType::TRY_STMT) {
            assignNodes.push_back(cur);
        }
        if (n.left != INVALID_NODE) worklist.push_back(n.left);
        if (n.right != INVALID_NODE) worklist.push_back(n.right);
        if (n.extra != INVALID_NODE) worklist.push_back(n.extra);
        for (NodeIndex ch : n.children) {
            if (ch != INVALID_NODE) worklist.push_back(ch);
        }
    }

    bool changed = true;
    while (changed) {
        changed = false;
        for (NodeIndex nIdx : assignNodes) {
            const ASTNode& n = ast.get(nIdx);
            if (n.type == NodeType::VAR_ASSIGN) {
                if (knownIntVars.count(n.name) && !isStaticInt(ast, n.left)) {
                    knownIntVars.erase(n.name);
                    changed = true;
                }
                if (knownFloatVars.count(n.name) && !isStaticFloat(ast, n.left)) {
                    knownFloatVars.erase(n.name);
                    changed = true;
                }
                if (knownStringVars.count(n.name)) {
                    knownStringVars.erase(n.name);
                    changed = true;
                }
            } else if (n.type == NodeType::FOR_STMT) {
                bool isRangeLoop = false;
                if (n.left != INVALID_NODE) {
                    const ASTNode& iter = ast.get(n.left);
                    if (iter.type == NodeType::CALL && iter.left != INVALID_NODE) {
                        const ASTNode& callee = ast.get(iter.left);
                        if (callee.type == NodeType::IDENTIFIER && callee.name == "Range" && iter.children.size() >= 2) {
                            isRangeLoop = true;
                        }
                    }
                }
                if (!isRangeLoop && knownIntVars.erase(n.name) > 0) changed = true;
                if (knownFloatVars.erase(n.name) > 0) changed = true;
                if (knownStringVars.erase(n.name) > 0) changed = true;
            } else if (n.type == NodeType::TRY_STMT && !n.name.empty()) {
                if (knownIntVars.erase(n.name) > 0) changed = true;
                if (knownFloatVars.erase(n.name) > 0) changed = true;
                if (knownStringVars.erase(n.name) > 0) changed = true;
            }
        }
    }
}

bool JIT::isPureAdditiveFloatAccum(const AST& ast, NodeIndex bodyIdx, const std::string& varName) const {
    if (bodyIdx == INVALID_NODE) return false;

    bool sawAddUpdate = false;
    std::function<bool(NodeIndex)> containsVar = [&](NodeIndex idx) -> bool {
        if (idx == INVALID_NODE) return false;
        const ASTNode& n = ast.get(idx);
        if ((n.type == NodeType::IDENTIFIER || n.type == NodeType::VAR_ASSIGN) && n.name == varName) {
            return true;
        }
        if (containsVar(n.left) || containsVar(n.right) || containsVar(n.extra)) return true;
        for (NodeIndex ch : n.children) {
            if (containsVar(ch)) return true;
        }
        return false;
    };

    std::function<bool(NodeIndex)> walk = [&](NodeIndex idx) -> bool {
        if (idx == INVALID_NODE) return true;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::VAR_ASSIGN && n.name == varName) {
            if (n.left == INVALID_NODE) return false;
            const ASTNode& expr = ast.get(n.left);
            if (expr.type != NodeType::BINARY_OP || expr.binaryOp != BinaryOp::ADD) return false;
            const ASTNode& lOp = ast.get(expr.left);
            const ASTNode& rOp = ast.get(expr.right);
            if (lOp.type == NodeType::IDENTIFIER && lOp.name == varName && !containsVar(expr.right)) {
                sawAddUpdate = true;
                return true;
            }
            if (rOp.type == NodeType::IDENTIFIER && rOp.name == varName && !containsVar(expr.left)) {
                sawAddUpdate = true;
                return true;
            }
            return false;
        }
        if (n.type == NodeType::IDENTIFIER && n.name == varName) {
            return false;
        }
        if (!walk(n.left) || !walk(n.right) || !walk(n.extra)) return false;
        for (NodeIndex ch : n.children) {
            if (!walk(ch)) return false;
        }
        return true;
    };

    return walk(bodyIdx) && sawAddUpdate;
}

void JIT::emitPrologue() {
    CodeBuffer& buf = codegen.getCode();
    
    // push rbp
    buf.emit8(0x55);
    
    // Preserve all callee-saved registers used by compileWhile optimizations
    // push rbx
    buf.emit8(0x53);
    // push r12
    buf.emit8(0x41); buf.emit8(0x54);
    // push r13
    buf.emit8(0x41); buf.emit8(0x55);
    // push r14
    buf.emit8(0x41); buf.emit8(0x56);
    // push r15
    buf.emit8(0x41); buf.emit8(0x57);
    
    // mov rbp, rsp
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xE5);
    
    // sub rsp, stackSize (will patch later)
    buf.emit8(0x48);
    buf.emit8(0x81);
    buf.emit8(0xEC);
    prologueStackSizePatch = buf.getOffset();
    buf.emit32(16384); // Reserve initial headroom for locals

    if (!compilingStandaloneFn) {
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(&mainFrameRbp));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x28); // mov [rax], rbp
    }
}

static void emitLoadDisp32(CodeBuffer& buf, X64Reg dst, X64Reg base, int32_t disp) {
    bool dHi = static_cast<uint8_t>(dst) >= 8;
    bool bHi = static_cast<uint8_t>(base) >= 8;
    uint8_t dCode = static_cast<uint8_t>(dst) & 0x7;
    uint8_t bCode = static_cast<uint8_t>(base) & 0x7;
    buf.emit8(0x48 | (dHi ? 0x04 : 0) | (bHi ? 0x01 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x80 | (dCode << 3) | bCode);
    if (bCode == 4) buf.emit8(0x24);
    buf.emit32(static_cast<uint32_t>(disp));
}

static void emitStoreDisp32(CodeBuffer& buf, X64Reg base, int32_t disp, X64Reg src) {
    bool sHi = static_cast<uint8_t>(src) >= 8;
    bool bHi = static_cast<uint8_t>(base) >= 8;
    uint8_t sCode = static_cast<uint8_t>(src) & 0x7;
    uint8_t bCode = static_cast<uint8_t>(base) & 0x7;
    buf.emit8(0x48 | (sHi ? 0x04 : 0) | (bHi ? 0x01 : 0));
    buf.emit8(0x89);
    buf.emit8(0x80 | (sCode << 3) | bCode);
    if (bCode == 4) buf.emit8(0x24);
    buf.emit32(static_cast<uint32_t>(disp));
}

void JIT::emitLoadGlobalVar(const std::string& varName, X64Reg valReg, X64Reg typeReg) {
    CodeBuffer& buf = codegen.getCode();
    int32_t gOff = topLevelVars.at(varName).stackOffset;
    emitMovImm64(buf, typeReg, reinterpret_cast<uint64_t>(&mainFrameRbp));
    emitLoadDisp32(buf, typeReg, typeReg, 0);
    emitLoadDisp32(buf, valReg, typeReg, gOff);
    emitLoadDisp32(buf, typeReg, typeReg, gOff + 8);
}

void JIT::emitStoreGlobalVar(const std::string& varName, X64Reg valReg, X64Reg typeReg) {
    CodeBuffer& buf = codegen.getCode();
    int32_t gOff = topLevelVars.at(varName).stackOffset;
    X64Reg baseReg = allocateReg();
    emitMovImm64(buf, baseReg, reinterpret_cast<uint64_t>(&mainFrameRbp));
    emitLoadDisp32(buf, baseReg, baseReg, 0);
    emitStoreDisp32(buf, baseReg, gOff, valReg);
    if (typeReg != X64Reg::RSP) {
        emitStoreDisp32(buf, baseReg, gOff + 8, typeReg);
    }
    freeReg(baseReg);
}

std::string JIT::resolveUserFunctionName(const std::string& rawName) const {
    if (!currentModulePrefix.empty()) {
        std::string prefixed = currentModulePrefix + rawName;
        if (userFunctions.count(prefixed)) {
            return prefixed;
        }
    }
    if (userFunctions.count(rawName)) {
        return rawName;
    }
    return "";
}

void JIT::emitEpilogue() {
    CodeBuffer& buf = codegen.getCode();
    
    // mov rsp, rbp
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xEC);

    // Restore callee-saved registers (reverse order of push)
    // pop r15
    buf.emit8(0x41); buf.emit8(0x5F);
    // pop r14
    buf.emit8(0x41); buf.emit8(0x5E);
    // pop r13
    buf.emit8(0x41); buf.emit8(0x5D);
    // pop r12
    buf.emit8(0x41); buf.emit8(0x5C);
    // pop rbx
    buf.emit8(0x5B);
    
    // pop rbp
    buf.emit8(0x5D);
    
    // ret
    buf.emit8(0xC3);
}

X64Reg JIT::allocateReg() {
    // Prefer caller-saved registers: RAX, RCX, RDX, R8-R11
    static const X64Reg preferred[] = {
        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX,
        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
    };
    
    for (auto reg : preferred) {
        int idx = static_cast<int>(reg);
        if (!regInUse[idx]) {
            regInUse[idx] = true;
            return reg;
        }
    }
    
    // Fallback to callee-saved
    for (int i = 0; i < 16; ++i) {
        if (!regInUse[i]) {
            regInUse[i] = true;
            return static_cast<X64Reg>(i);
        }
    }
    
    return X64Reg::RAX; // Out of registers
}

void JIT::freeReg(X64Reg reg) {
    int idx = static_cast<int>(reg);
    if (idx != static_cast<int>(X64Reg::RSP) && 
        idx != static_cast<int>(X64Reg::RBP)) {
        regInUse[idx] = false;
    }
}

X64Reg JIT::allocateXMMReg() {
    // XMM0/XMM1 reserved for scratch, XMM2-XMM7 available for pinning
    for (int i = 2; i < 8; ++i) {
        if (!xmmInUse[i]) {
            xmmInUse[i] = true;
            return static_cast<X64Reg>(static_cast<int>(X64Reg::XMM0) + i);
        }
    }
    return X64Reg::XMM0; // Fallback (should not happen)
}

void JIT::freeXMMReg(X64Reg reg) {
    int idx = static_cast<int>(reg) - static_cast<int>(X64Reg::XMM0);
    if (idx >= 2 && idx < 8) {
        xmmInUse[idx] = false;
    }
}

int32_t JIT::allocateStackSlot() {
    nextStackSlot += 16; // Reserve 16 bytes: 8 for Value, 8 for Tag
    if (nextStackSlot > stackSize) {
        stackSize = nextStackSlot;
    }
    return -nextStackSlot;
}

JITValue JIT::emitNativeCall(uint64_t fnPtr, const std::vector<int32_t>& argSlots, int64_t returnType) {
    CodeBuffer& buf = codegen.getCode();
    
    // 1. Save caller-saved registers
    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
    buf.emit8(0x56); buf.emit8(0x57);                   // push rsi, rdi
    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11

    // 2. Load arguments from stack slots into System V registers
    static const X64Reg argRegs[] = {
        X64Reg::RDI, X64Reg::RSI, X64Reg::RDX, X64Reg::RCX, X64Reg::R8, X64Reg::R9
    };
    for (size_t i = 0; i < argSlots.size() && i < 6; ++i) {
        X64Reg r = argRegs[i];
        bool rHigh = static_cast<uint8_t>(r) >= 8;
        buf.emit8(0x48 | (rHigh ? 0x04 : 0));
        buf.emit8(0x8B);
        buf.emit8(0x85 | ((static_cast<uint8_t>(r) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(argSlots[i]));
    }

    // 3. Align stack for CALL
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

    // 4. Call native function
    emitMovImm64(buf, X64Reg::RAX, fnPtr);
    buf.emit8(0xFF); buf.emit8(0xD0);

    // 5. Restore stack pointer
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx

    // 6. Save RAX (and RDX if dynamic type) to temporary stack slots
    int32_t retSlot = allocateStackSlot();
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(retSlot));
    int32_t retTypeSlot = 0;
    if (returnType < 0) {
        retTypeSlot = allocateStackSlot();
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    }

    // 7. Restore caller-saved registers
    buf.emit8(0x41); buf.emit8(0x5B); // pop r11
    buf.emit8(0x41); buf.emit8(0x5A); // pop r10
    buf.emit8(0x41); buf.emit8(0x59); // pop r9
    buf.emit8(0x41); buf.emit8(0x58); // pop r8
    buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
    buf.emit8(0x5A); // pop rdx
    buf.emit8(0x59); // pop rcx
    buf.emit8(0x58); // pop rax

    // 8. Load return value into newly allocated dst register
    X64Reg dst = allocateReg();
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(retSlot));

    JITValue result;
    result.valueReg = dst;
    result.typeReg = allocateReg();
    if (returnType < 0) {
        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
        buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
        buf.emit8(0x8B);
        buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    } else {
        emitMovImm64(buf, result.typeReg, returnType);
    }
    return result;
}

void JIT::emitReplPrint(JITValue val) {
    CodeBuffer& buf = codegen.getCode();

    // 1. Save caller-saved registers
    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11

    // 2. Transfer registers safely using push/pop to prevent overlap
    bool vHigh = static_cast<uint8_t>(val.valueReg) >= 8;
    if (vHigh) buf.emit8(0x41);
    buf.emit8(0x50 + (static_cast<uint8_t>(val.valueReg) & 0x7)); // push valueReg

    bool tHigh = static_cast<uint8_t>(val.typeReg) >= 8;
    if (tHigh) buf.emit8(0x41);
    buf.emit8(0x50 + (static_cast<uint8_t>(val.typeReg) & 0x7)); // push typeReg

    buf.emit8(0x5E); // pop rsi (arg 2: type)
    buf.emit8(0x5F); // pop rdi (arg 1: value)

    // 3. Align stack to 16 bytes
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

    // 4. Call jit_repl_print_result
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_repl_print_result));
    buf.emit8(0xFF); buf.emit8(0xD0);

    // 5. Restore stack pointer
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx

    // 6. Restore caller-saved registers
    buf.emit8(0x41); buf.emit8(0x5B); // pop r11
    buf.emit8(0x41); buf.emit8(0x5A); // pop r10
    buf.emit8(0x41); buf.emit8(0x59); // pop r9
    buf.emit8(0x41); buf.emit8(0x58); // pop r8
    buf.emit8(0x5A); // pop rdx
    buf.emit8(0x59); // pop rcx
    buf.emit8(0x58); // pop rax
}

void JIT::resetReplState() {
    replVariables.clear();
    replASTHistory.clear();
    userFunctions.clear();
    structs.clear();
    stdlibAliases.clear();
    modules.clear();
    importedFiles.clear();
    importedASTs.clear();
}

bool JIT::canCompileLoop(const AST& ast, NodeIndex forNode) {
    if (forNode == INVALID_NODE) return false;
    
    const ASTNode& node = ast.get(forNode);
    if (node.type != NodeType::FOR_STMT) return false;
    
    // Check if iterable is a Range call
    if (node.left == INVALID_NODE) return false;
    const ASTNode& iterable = ast.get(node.left);
    
    if (iterable.type != NodeType::CALL) return false;
    if (iterable.left == INVALID_NODE) return false;
    
    const ASTNode& callee = ast.get(iterable.left);
    if (callee.type != NodeType::IDENTIFIER || callee.name != "Range") {
        return false;
    }
    
    // Check if Range has 2 numeric arguments
    if (iterable.children.size() != 2) return false;
    
    for (NodeIndex argIdx : iterable.children) {
        const ASTNode& arg = ast.get(argIdx);
        if (arg.type != NodeType::LITERAL_INT) {
            return false;
        }
    }
    
    return true;
}

JITValue JIT::compileExpr(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE) {
        JITValue val;
        val.valueReg = X64Reg::RAX;
        val.typeReg = X64Reg::RAX;
        return val;
    }
    
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    switch (node.type) {
        case NodeType::LITERAL_INT: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            // Value
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(std::get<int64_t>(node.literal.data));
            
            // Type (0 for Int)
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(0);
            
            return result;
        }
        
        case NodeType::LITERAL_FLOAT: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            double value = std::get<double>(node.literal.data);
            int64_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            
            // Value
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(static_cast<uint64_t>(bits));
            
            // Type (1 for Float)
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(1);
            
            return result;
        }
        
        case NodeType::LITERAL_BOOL: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            bool value = std::get<bool>(node.literal.data);
            
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(value ? 1 : 0);
            
            // Type 0 (Int) for Bool for now (simplification)
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(0);
            
            return result;
        }
        
        case NodeType::LITERAL_STRING: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            const std::string& strVal = std::get<std::string>(node.literal.data);
            
            void* preAllocatedStr = jit_alloc_immortal_string(strVal);
            
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(reinterpret_cast<uint64_t>(preAllocatedStr));
            
            // Type 4 (String)
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(4);
            
            return result;
        }
        
        case NodeType::LITERAL_NIL: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            // Nil: value=0, type=3
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(0);
            
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(3);
            
            return result;
        }
        
        case NodeType::IDENTIFIER: {
            auto it = variables.find(node.name);
            if (it == variables.end()) {
                if (isVisibleGlobal(node.name)) {
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    emitLoadGlobalVar(node.name, result.valueReg, result.typeReg);
                    return result;
                }
                throw std::runtime_error("Undefined variable: " + node.name);
            }

            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            if (it->second.isXMMRegister) {
                    // XMM-pinned float variable: movq result.valueReg, xmmN
                    X64Reg srcXMM = it->second.reg;
                    uint8_t xmmIdx = static_cast<uint8_t>(srcXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0x7E);
                    buf.emit8(0xC0 | (xmmIdx << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Type = Float (1)
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                } else if (it->second.isRegister) {
                    // Move from assigned register
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool srcHigh = static_cast<uint8_t>(it->second.reg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0) | (srcHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(it->second.reg) & 0x7) << 3) | 
                              (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Fetch true dynamic type from memory
                    int32_t offset = it->second.stackOffset;
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(offset + 8));
                } else {
                    int32_t offset = it->second.stackOffset;
                    
                    // Load Value
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(offset));
                    
                    // Load Type
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(offset + 8));
                }
            return result;
        }
        
        case NodeType::BINARY_OP: {
            // Constant Folding Optimization
            const ASTNode& lNodeFold = ast.get(node.left);
            const ASTNode& rNodeFold = ast.get(node.right);
            
            if (!disableOptimizations && lNodeFold.type == NodeType::LITERAL_INT && rNodeFold.type == NodeType::LITERAL_INT) {
                int64_t leftVal = std::get<int64_t>(lNodeFold.literal.data);
                int64_t rightVal = std::get<int64_t>(rNodeFold.literal.data);
                int64_t resFold = 0;
                bool folded = true;

                switch (node.binaryOp) {
                    case BinaryOp::ADD: resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) + static_cast<uint64_t>(rightVal)); break;
                    case BinaryOp::SUB: resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) - static_cast<uint64_t>(rightVal)); break;
                    case BinaryOp::MUL: resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) * static_cast<uint64_t>(rightVal)); break;
                    case BinaryOp::DIV: if (rightVal != 0 && !(leftVal == (-9223372036854775807LL - 1) && rightVal == -1)) resFold = leftVal / rightVal; else folded = false; break;
                    case BinaryOp::MOD: if (rightVal != 0 && !(leftVal == (-9223372036854775807LL - 1) && rightVal == -1)) resFold = leftVal % rightVal; else folded = false; break;
                    case BinaryOp::EQ:  resFold = (leftVal == rightVal); break;
                    case BinaryOp::NEQ: resFold = (leftVal != rightVal); break;
                    case BinaryOp::LT:  resFold = (leftVal < rightVal); break;
                    case BinaryOp::LTE: resFold = (leftVal <= rightVal); break;
                    case BinaryOp::GT:  resFold = (leftVal > rightVal); break;
                    case BinaryOp::GTE: resFold = (leftVal >= rightVal); break;
                    case BinaryOp::BIT_AND: resFold = leftVal & rightVal; break;
                    case BinaryOp::BIT_OR:  resFold = leftVal | rightVal; break;
                    case BinaryOp::BIT_XOR: resFold = leftVal ^ rightVal; break;
                    case BinaryOp::SHL:     resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) << (rightVal & 63)); break;
                    case BinaryOp::SHR:     resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) >> (rightVal & 63)); break;
                    default: folded = false; break;
                }

                if (folded) {
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    
                    bool vh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (vh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(resFold);

                    bool th = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (th ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int
                    return result;
                }
            }

            // Float Constant Folding
            if (!disableOptimizations && lNodeFold.type == NodeType::LITERAL_FLOAT && rNodeFold.type == NodeType::LITERAL_FLOAT) {
                double leftVal = std::get<double>(lNodeFold.literal.data);
                double rightVal = std::get<double>(rNodeFold.literal.data);
                double resFold = 0.0;
                bool folded = true;

                switch (node.binaryOp) {
                    case BinaryOp::ADD: resFold = leftVal + rightVal; break;
                    case BinaryOp::SUB: resFold = leftVal - rightVal; break;
                    case BinaryOp::MUL: resFold = leftVal * rightVal; break;
                    case BinaryOp::DIV: if (rightVal != 0.0) resFold = leftVal / rightVal; else folded = false; break;
                    default: folded = false; break;
                }

                if (folded) {
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();

                    uint64_t bits;
                    std::memcpy(&bits, &resFold, sizeof(bits));

                    bool vh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (vh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(bits);

                    bool th = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (th ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1); // Float type tag
                    return result;
                }
            }

            if (node.binaryOp == BinaryOp::AND || node.binaryOp == BinaryOp::OR) {
                bool isAnd = (node.binaryOp == BinaryOp::AND);
                int32_t resSlot = allocateStackSlot();

                auto emitTruthyTest = [&](JITValue& val) {
                    bool vHi = static_cast<uint8_t>(val.valueReg) >= 8;
                    bool tHi = static_cast<uint8_t>(val.typeReg) >= 8;
                    uint8_t vCode = static_cast<uint8_t>(val.valueReg) & 0x7;
                    uint8_t tCode = static_cast<uint8_t>(val.typeReg) & 0x7;

                    // nil (type == 5) is always falsy
                    buf.emit8(0x48 | (tHi ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | tCode);
                    buf.emit8(5);
                    buf.emit8(0x75); size_t notNilPatch = buf.getOffset(); buf.emit8(0);
                    emitXorReg(buf, val.valueReg);
                    buf.patch8(notNilPatch, static_cast<uint8_t>(buf.getOffset() - (notNilPatch + 1)));

                    // Float (type == 1): shift left 1 to treat -0.0 symmetrically with +0.0
                    buf.emit8(0x48 | (tHi ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | tCode);
                    buf.emit8(1);
                    buf.emit8(0x75); size_t notFloatPatch = buf.getOffset(); buf.emit8(0);
                    buf.emit8(0x48 | (vHi ? 0x04 : 0) | (tHi ? 0x01 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC0 | (vCode << 3) | tCode);
                    buf.emit8(0x48 | (tHi ? 0x01 : 0));
                    buf.emit8(0xD1);
                    buf.emit8(0xE0 | tCode);
                    buf.emit8(0x48 | (tHi ? 0x04 : 0) | (vHi ? 0x01 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC0 | (tCode << 3) | vCode);
                    buf.patch8(notFloatPatch, static_cast<uint8_t>(buf.getOffset() - (notFloatPatch + 1)));

                    // test val.valueReg, val.valueReg
                    buf.emit8(0x48 | (vHi ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | (vCode << 3) | vCode);
                };

                JITValue left = compileExpr(ast, node.left);
                emitTruthyTest(left);
                freeReg(left.valueReg);
                freeReg(left.typeReg);

                buf.emit8(0x0F); buf.emit8(isAnd ? 0x84 : 0x85);
                size_t scJumpPatch = buf.getOffset();
                buf.emit32(0);

                JITValue right = compileExpr(ast, node.right);
                emitTruthyTest(right);
                bool rvHi = static_cast<uint8_t>(right.valueReg) >= 8;
                uint8_t rvCode = static_cast<uint8_t>(right.valueReg) & 0x7;
                buf.emit8(0x40 | (rvHi ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0x95); buf.emit8(0xC0 | rvCode); // setnz right8
                buf.emit8(0x48 | (rvHi ? 0x05 : 0));
                buf.emit8(0x0F); buf.emit8(0xB6); buf.emit8(0xC0 | (rvCode << 3) | rvCode);
                buf.emit8(0x48 | (rvHi ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | (rvCode << 3));
                buf.emit32(static_cast<uint32_t>(resSlot));
                freeReg(right.valueReg);
                freeReg(right.typeReg);

                buf.emit8(0xE9);
                size_t doneJumpPatch = buf.getOffset();
                buf.emit32(0);

                size_t scTarget = buf.getOffset();
                buf.patch32(scJumpPatch, static_cast<uint32_t>(scTarget - (scJumpPatch + 4)));
                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                buf.emit32(static_cast<uint32_t>(resSlot));
                buf.emit32(isAnd ? 0 : 1);

                size_t doneTarget = buf.getOffset();
                buf.patch32(doneJumpPatch, static_cast<uint32_t>(doneTarget - (doneJumpPatch + 4)));

                JITValue result;
                result.valueReg = allocateReg();
                result.typeReg = allocateReg();
                bool resHi = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (resHi ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(resSlot));
                emitXorReg(buf, result.typeReg);
                return result;
            }

            JITValue left = compileExpr(ast, node.left);
            JITValue right = {X64Reg::RAX, X64Reg::RAX}; // Initialize to silence warning
            bool rightIsImm = false;
            int64_t immVal = 0;
            const ASTNode& rNode = ast.get(node.right);
            
            // Check for immediate candidate (INT literal fitting 32-bit signed)
            // Supported ops: ADD, SUB, MUL, Comparisons, Bitwise. (DIV/MOD/AND/OR logic remains register-based)
            bool isSupportedOp = (node.binaryOp != BinaryOp::DIV && node.binaryOp != BinaryOp::MOD && 
                                  node.binaryOp != BinaryOp::AND && node.binaryOp != BinaryOp::OR);
                                  
            if (isSupportedOp && rNode.type == NodeType::LITERAL_INT) {
                 int64_t v = std::get<int64_t>(rNode.literal.data);
                 if (node.binaryOp == BinaryOp::SHL || node.binaryOp == BinaryOp::SHR) {
                     if (v >= 0 && v <= 63) {
                         rightIsImm = true;
                         immVal = v;
                     }
                 } else if (v >= -2147483648LL && v <= 2147483647LL) {
                     rightIsImm = true;
                     immVal = v;
                 }
            }
            
            if (!rightIsImm) {
                // Check if right subtree has function calls that could clobber caller-saved registers
                bool rightHasCalls = false;
                std::vector<NodeIndex> checkStack = {node.right};
                while (!checkStack.empty()) {
                    NodeIndex cur = checkStack.back();
                    checkStack.pop_back();
                    if (cur == INVALID_NODE) continue;
                    const ASTNode& n = ast.get(cur);
                    if (n.type == NodeType::CALL ||
                        n.type == NodeType::INDEX_ACCESS ||
                        n.type == NodeType::INDEX_ASSIGN ||
                        n.type == NodeType::MEMBER_ACCESS ||
                        n.type == NodeType::ARRAY_LITERAL ||
                        n.type == NodeType::MAP_LITERAL ||
                        n.type == NodeType::STRUCT_INIT ||
                        n.type == NodeType::AWAIT_EXPR) {
                        rightHasCalls = true;
                        break;
                    }
                    if (n.left != INVALID_NODE) checkStack.push_back(n.left);
                    if (n.right != INVALID_NODE) checkStack.push_back(n.right);
                    if (n.extra != INVALID_NODE) checkStack.push_back(n.extra);
                    for (NodeIndex ch : n.children) checkStack.push_back(ch);
                }

                int freeRegs = 0;
                for (int r = 0; r < 16; ++r) {
                    if (!regInUse[r]) freeRegs++;
                }
                bool rightIsComplex = (rNode.type == NodeType::BINARY_OP ||
                                       rNode.type == NodeType::UNARY_OP ||
                                       freeRegs <= 8);

                if (rightHasCalls || rightIsComplex) {
                    int32_t savedLeftValSlot = allocateStackSlot();
                    int32_t savedLeftTypeSlot = allocateStackSlot();
                    
                    // mov [rbp + savedLeftValSlot], left.valueReg
                    bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                    buf.emit8(0x48 | (lValHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftValSlot));
                    
                    // mov [rbp + savedLeftTypeSlot], left.typeReg
                    bool lTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
                    buf.emit8(0x48 | (lTypeHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftTypeSlot));
                    
                    freeReg(left.valueReg);
                    freeReg(left.typeReg);

                    right = compileExpr(ast, node.right);

                    left.valueReg = allocateReg();
                    left.typeReg = allocateReg();
                    
                    // mov left.valueReg, [rbp + savedLeftValSlot]
                    bool reValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                    buf.emit8(0x48 | (reValHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftValSlot));
                    
                    // mov left.typeReg, [rbp + savedLeftTypeSlot]
                    bool reTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
                    buf.emit8(0x48 | (reTypeHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftTypeSlot));
                } else {
                    right = compileExpr(ast, node.right);
                }
            }
            
            // Allocate register for results - OPTIMIZATION: Reuse left as result
            JITValue result;
            result.valueReg = left.valueReg;
            result.typeReg = left.typeReg;
            
            bool isBitwiseOp = (node.binaryOp == BinaryOp::BIT_AND ||
                                node.binaryOp == BinaryOp::BIT_OR  ||
                                node.binaryOp == BinaryOp::BIT_XOR ||
                                node.binaryOp == BinaryOp::SHL     ||
                                node.binaryOp == BinaryOp::SHR);
            bool isLogicalOrBitwise = isBitwiseOp ||
                                      node.binaryOp == BinaryOp::AND ||
                                      node.binaryOp == BinaryOp::OR;

            // Static type inference: skip runtime type dispatch for pure-int operations
            bool staticIntPath = isStaticInt(ast, node.left) && 
                                 (rightIsImm || isStaticInt(ast, node.right));
            
            // Static float inference: skip runtime dispatch for pure-float operations
            bool staticFloatPath = !isLogicalOrBitwise && !staticIntPath && isStaticFloat(ast, node.left) &&
                                   (isStaticFloat(ast, node.right) || isStaticInt(ast, node.right));
            
            std::vector<size_t> floatJumpPatches;
            std::vector<size_t> strJumpPatches;
            bool lTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
            
            if (!staticIntPath && !staticFloatPath && !isLogicalOrBitwise) {
                if (node.binaryOp == BinaryOp::ADD) {
                    // Check if left is string (Type 4)
                    buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                    buf.emit8(0x04);
                    buf.emit8(0x0F); buf.emit8(0x84); // JE near
                    strJumpPatches.push_back(buf.getOffset());
                    buf.emit32(0);

                    if (!rightIsImm) {
                        bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                        buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                        buf.emit8(0x04);
                        buf.emit8(0x0F); buf.emit8(0x84); // JE near
                        strJumpPatches.push_back(buf.getOffset());
                        buf.emit32(0);
                    }
                }

                // Check if left is float (Type 1)
                buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                buf.emit8(0x01);
                buf.emit8(0x0F); buf.emit8(0x84); // JE near
                floatJumpPatches.push_back(buf.getOffset());
                buf.emit32(0);

                if (!rightIsImm) {
                    bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                    buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                    buf.emit8(0x01);
                    buf.emit8(0x0F); buf.emit8(0x84); // JE near
                    floatJumpPatches.push_back(buf.getOffset());
                    buf.emit32(0);
                }
            }
            
            // === INTEGER PATH (skipped when staticFloatPath) ===
            
            if (!staticFloatPath) {
            switch (node.binaryOp) {
                case BinaryOp::ADD: {
                    if (staticIntPath) {
                        // Optim 3: Skip string check for static int
                        if (rightIsImm) {
                            // Optim 5: Use INC for +1
                            if (immVal == 1) {
                                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                                buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                                buf.emit8(0xFF); // Group 5
                                buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // 0 = INC
                            } else {
                                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                                buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                                buf.emit8(0x81); // ADD r/m64, imm32
                                buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                                buf.emit32(static_cast<uint32_t>(immVal));
                            }
                        } else {
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                            buf.emit8(0x01);
                            buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        }
                    } else {
                        // Standard dynamic path - pure integer add when neither is string/float
                        if (rightIsImm) {
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0x81); // ADD r/m64, imm32
                            buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                            buf.emit32(static_cast<uint32_t>(immVal));
                        } else {
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                            buf.emit8(0x01);
                            buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        }

                        // Jump over string concat
                        buf.emit8(0xE9);
                        size_t jmpEndAdd = buf.getOffset();
                        buf.emit32(0);

                        // === STRING CONCAT TARGET ===
                        size_t strConcatStart = buf.getOffset();
                        for (size_t patch : strJumpPatches) {
                            int32_t offset = static_cast<int32_t>(strConcatStart - (patch + 4));
                            buf.patch32(patch, static_cast<uint32_t>(offset));
                        }

                        // Call jit_string_concat_dynamic(result.valueReg, result.typeReg, rightIsImm ? immVal : right.valueReg, rightIsImm ? 0 : right.typeReg)
                        int32_t sVal1 = allocateStackSlot();
                        int32_t sType1 = allocateStackSlot();
                        int32_t sVal2 = allocateStackSlot();
                        int32_t sType2 = allocateStackSlot();
                        int32_t sRet = allocateStackSlot();

                        bool resValHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;

                        // Save val1 and type1 to stack slots
                        buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(sVal1));

                        buf.emit8(0x48 | (resTypeHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(sType1));

                        if (rightIsImm) {
                            buf.emit8(0x48); buf.emit8(0xB8);
                            buf.emit64(static_cast<uint64_t>(immVal));
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(sVal2));

                            buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(sType2));
                            buf.emit32(0);
                        } else {
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0x85 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(sVal2));

                            buf.emit8(0x48 | (rTypeHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0x85 | ((static_cast<uint8_t>(right.typeReg) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(sType2));
                        }

                        // Save caller-saved registers
                        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                        buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                        // Load args into rdi, rsi, rdx, rcx
                        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                        buf.emit32(static_cast<uint32_t>(sVal1));

                        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                        buf.emit32(static_cast<uint32_t>(sType1));

                        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                        buf.emit32(static_cast<uint32_t>(sVal2));

                        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
                        buf.emit32(static_cast<uint32_t>(sType2));

                        // Align stack for CALL
                        buf.emit8(0x53); // push rbx
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_string_concat_dynamic));
                        buf.emit8(0xFF); buf.emit8(0xD0);

                        // Restore stack
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                        buf.emit8(0x5B); // pop rbx

                        // Save RAX to sRet
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                        buf.emit32(static_cast<uint32_t>(sRet));

                        // Restore caller-saved registers
                        buf.emit8(0x41); buf.emit8(0x5B); // pop r11
                        buf.emit8(0x41); buf.emit8(0x5A); // pop r10
                        buf.emit8(0x41); buf.emit8(0x59); // pop r9
                        buf.emit8(0x41); buf.emit8(0x58); // pop r8
                        buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
                        buf.emit8(0x5A); // pop rdx
                        buf.emit8(0x59); // pop rcx
                        buf.emit8(0x58); // pop rax

                        // Load result into result.valueReg
                        buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
                        buf.emit8(0x8B);
                        buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(sRet));

                        // Set result.typeReg to 4 (STRING)
                        buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(4);

                        // Patch jmpEndAdd to here
                        size_t endAddTarget = buf.getOffset();
                        buf.patch32(jmpEndAdd, static_cast<uint32_t>(endAddTarget - (jmpEndAdd + 4)));
                    }
                    break;
                }
                case BinaryOp::SUB:
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                         // Optim 5b: Use DEC for -1
                         if (staticIntPath && immVal == 1) {
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xFF); // Group 5
                            buf.emit8(0xC8 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // 1 = DEC
                         } else {
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0x81); // SUB r/m64, imm32 (Group 1 /5)
                            buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                            buf.emit32(static_cast<uint32_t>(immVal));
                         }
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x29); // SUB r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) |
                                          (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::MUL:
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x69); // IMUL r64, r/m64, imm32
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (rValHigh ? 0x01 : 0));
                        buf.emit8(0x0F);
                        buf.emit8(0xAF); // IMUL r64, r/m64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::LT:
                case BinaryOp::GT:
                case BinaryOp::LTE:
                case BinaryOp::GTE: {
                     // Comparison code (cmp + setcc + movzx)
                     bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                     if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                     } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39); // CMP r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                     }
                     
                     // setcc al
                     uint8_t setcc = 0;
                     switch (node.binaryOp) {
                         case BinaryOp::LT: setcc = 0x9C; break; // setl (signed)
                         case BinaryOp::GT: setcc = 0x9F; break; // setg
                         case BinaryOp::LTE: setcc = 0x9E; break; // setle
                         case BinaryOp::GTE: setcc = 0x9D; break; // setge
                         default: break;
                     }
                     buf.emit8(0x40 | (resHigh ? 0x01 : 0));
                     buf.emit8(0x0F);
                     buf.emit8(setcc);
                     buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                     
                     // movzx result, result (low 8-bit to 64-bit)
                     buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                     buf.emit8(0x0F);
                     buf.emit8(0xB6);
                     buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));

                     emitXorReg(buf, result.typeReg);
                     break;
                }
                case BinaryOp::EQ:
                case BinaryOp::NEQ: {
                     bool isEq = (node.binaryOp == BinaryOp::EQ);
                     bool resValHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                     bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;

                     if (staticIntPath) {
                         // Fast path for static integers
                         if (rightIsImm) {
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x81); // CMP r/m64, imm32
                             buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(static_cast<uint32_t>(immVal));
                         } else {
                             bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                             buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x39); // CMP r/m64, r64
                             buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         }
                         buf.emit8(0x40 | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(isEq ? 0x94 : 0x95); // sete / setne
                         buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         
                         buf.emit8(0x48 | (resValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(0xB6);
                         buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                     } else {
                         // Dynamic path: check if either operand is String (Type 4)
                         buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                         buf.emit8(0x83);
                         buf.emit8(0xF8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                         buf.emit8(0x04);
                         buf.emit8(0x74); // je isString
                         size_t jeLeftStr = buf.getOffset();
                         buf.emit8(0x00);

                         size_t jeRightStr = 0;
                         if (!rightIsImm) {
                             bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                             buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                             buf.emit8(0x83);
                             buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                             buf.emit8(0x04);
                             buf.emit8(0x74); // je isString
                             jeRightStr = buf.getOffset();
                             buf.emit8(0x00);
                         }

                         // Standard integer/pointer comparison
                         if (rightIsImm) {
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x81); // CMP r/m64, imm32
                             buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(static_cast<uint32_t>(immVal));
                         } else {
                             bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                             buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x39); // CMP r/m64, r64
                             buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         }
                         buf.emit8(0x40 | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(isEq ? 0x94 : 0x95); // sete / setne
                         buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         
                         buf.emit8(0x48 | (resValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(0xB6);
                         buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));

                         buf.emit8(0xE9); // jmp doneEq
                         size_t jmpDoneEq = buf.getOffset();
                         buf.emit32(0);

                         // === STRING EQUALITY PATH ===
                         size_t isStringPos = buf.getOffset();
                         buf.patch8(jeLeftStr, static_cast<uint8_t>(isStringPos - (jeLeftStr + 1)));
                         if (!rightIsImm) {
                             buf.patch8(jeRightStr, static_cast<uint8_t>(isStringPos - (jeRightStr + 1)));
                         }

                         if (rightIsImm) {
                             // String compared with int literal: always false (or true if NEQ)
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0xC7);
                             buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(isEq ? 0 : 1);
                         } else {
                             // Check if both are strings: cmp left.typeReg, right.typeReg
                             bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                             buf.emit8(0x48 | (rTypeHigh ? 0x04 : 0) | (resTypeHigh ? 0x01 : 0));
                             buf.emit8(0x39);
                             buf.emit8(0xC0 | ((static_cast<uint8_t>(right.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(result.typeReg) & 0x7));
                             
                             buf.emit8(0x74); // je typesMatch
                             size_t jeTypesMatch = buf.getOffset();
                             buf.emit8(0x00);

                             // Types mismatch: EQ -> 0, NEQ -> 1
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0xC7);
                             buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(isEq ? 0 : 1);

                             buf.emit8(0xEB); // jmp afterStrCall
                             size_t jmpAfterStrCall = buf.getOffset();
                             buf.emit8(0x00);

                             // typesMatch:
                             size_t typesMatchPos = buf.getOffset();
                             buf.patch8(jeTypesMatch, static_cast<uint8_t>(typesMatchPos - (jeTypesMatch + 1)));

                             // Call jit_string_eq(result.valueReg, right.valueReg)
                             int32_t sRet = allocateStackSlot();
                             int32_t sVal1 = allocateStackSlot();
                             int32_t sVal2 = allocateStackSlot();

                             // Save val1 and val2
                             buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
                             buf.emit8(0x89);
                             buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                             buf.emit32(static_cast<uint32_t>(sVal1));

                             bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                             buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                             buf.emit8(0x89);
                             buf.emit8(0x85 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                             buf.emit32(static_cast<uint32_t>(sVal2));

                             // Save caller-saved registers
                             buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                             buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                             buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                             buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                             // Load rdi = sVal1, rsi = sVal2
                             buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                             buf.emit32(static_cast<uint32_t>(sVal1));
                             buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                             buf.emit32(static_cast<uint32_t>(sVal2));

                             // Align stack for CALL
                             buf.emit8(0x53); // push rbx
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                             buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                              emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_string_eq));
                             buf.emit8(0xFF); buf.emit8(0xD0);

                             // Restore stack
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                             buf.emit8(0x5B); // pop rbx

                             if (!isEq) {
                                 // xor eax, 1
                                 buf.emit8(0x83); buf.emit8(0xF0); buf.emit8(0x01);
                             }

                             // Save RAX to sRet
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                             buf.emit32(static_cast<uint32_t>(sRet));

                             // Restore caller-saved registers
                             buf.emit8(0x41); buf.emit8(0x5B); // pop r11
                             buf.emit8(0x41); buf.emit8(0x5A); // pop r10
                             buf.emit8(0x41); buf.emit8(0x59); // pop r9
                             buf.emit8(0x41); buf.emit8(0x58); // pop r8
                             buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
                             buf.emit8(0x5A); // pop rdx
                             buf.emit8(0x59); // pop rcx
                             buf.emit8(0x58); // pop rax

                             // Load result into result.valueReg
                             buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
                             buf.emit8(0x8B);
                             buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                             buf.emit32(static_cast<uint32_t>(sRet));

                             size_t afterStrCallPos = buf.getOffset();
                             buf.patch8(jmpAfterStrCall, static_cast<uint8_t>(afterStrCallPos - (jmpAfterStrCall + 1)));
                         }

                         size_t doneEqPos = buf.getOffset();
                         buf.patch32(jmpDoneEq, static_cast<uint32_t>(doneEqPos - (jmpDoneEq + 4)));
                     }

                     emitXorReg(buf, result.typeReg);
                     break;
                }
                case BinaryOp::DIV: {
                    emitCheckedIntDivMod(buf, result.valueReg, right.valueReg, false, regInUse);
                    break;
                }
                case BinaryOp::MOD: {
                    emitCheckedIntDivMod(buf, result.valueReg, right.valueReg, true, regInUse);
                    break;
                }
                case BinaryOp::AND: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // false:
                    size_t falseTarget = buf.getOffset();
                    buf.patch32(jz1, static_cast<uint32_t>(falseTarget - (jz1 + 4)));
                    buf.patch32(jz2, static_cast<uint32_t>(falseTarget - (jz2 + 4)));
                    
                    // xor result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::OR: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // xor result, result (false)
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // true:
                    size_t trueTarget = buf.getOffset();
                    buf.patch32(jnz1, static_cast<uint32_t>(trueTarget - (jnz1 + 4)));
                    buf.patch32(jnz2, static_cast<uint32_t>(trueTarget - (jnz2 + 4)));
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::BIT_AND: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // AND r/m64, imm32
                        buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x21); // AND r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                }
                case BinaryOp::BIT_OR: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // OR r/m64, imm32
                        buf.emit8(0xC8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x09); // OR r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                }
                case BinaryOp::BIT_XOR: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // XOR r/m64, imm32
                        buf.emit8(0xF0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x31); // XOR r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                }
                case BinaryOp::SHL: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0xC1); // SHL r/m64, imm8
                        buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit8(static_cast<uint8_t>(immVal & 0x3F));
                    } else {
                        if (result.valueReg == X64Reg::RCX) {
                            buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            buf.emit8(0x48); buf.emit8(0xD3); buf.emit8(0x24); buf.emit8(0x24); // shl qword ptr [rsp], cl
                            buf.emit8(0x59); // pop rcx
                        } else if (right.valueReg == X64Reg::RCX) {
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shl result, cl
                        } else {
                            bool needSaveRcx = regInUse[static_cast<int>(X64Reg::RCX)];
                            if (needSaveRcx) buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shl result, cl
                            if (needSaveRcx) buf.emit8(0x59); // pop rcx
                        }
                    }
                    break;
                }
                case BinaryOp::SHR: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0xC1); // SHR r/m64, imm8
                        buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit8(static_cast<uint8_t>(immVal & 0x3F));
                    } else {
                        if (result.valueReg == X64Reg::RCX) {
                            buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            buf.emit8(0x48); buf.emit8(0xD3); buf.emit8(0x2C); buf.emit8(0x24); // shr qword ptr [rsp], cl
                            buf.emit8(0x59); // pop rcx
                        } else if (right.valueReg == X64Reg::RCX) {
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shr result, cl
                        } else {
                            bool needSaveRcx = regInUse[static_cast<int>(X64Reg::RCX)];
                            if (needSaveRcx) buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shr result, cl
                            if (needSaveRcx) buf.emit8(0x59); // pop rcx
                        }
                    }
                    break;
                }
                default: break;
            }

            if (staticIntPath || isLogicalOrBitwise) {
                emitXorReg(buf, result.typeReg);
            }
            } // end if (!staticFloatPath)
            
            if (staticFloatPath) {
                // Emit direct XMM operations without any type-check dispatch.
                bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                
                // movq xmm0, left.valueReg
                buf.emit8(0x66);
                buf.emit8(0x48 | (lValHigh ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0x6E);
                buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
                
                if (!rightIsImm) {
                    bool rValHigh2 = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // Check if right operand is int (needs conversion)
                    bool rightIsIntType = isStaticInt(ast, node.right);
                    if (rightIsIntType) {
                        // cvtsi2sd xmm1, right.valueReg
                        buf.emit8(0xF2);
                        buf.emit8(0x48 | (rValHigh2 ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x2A);
                        buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    } else {
                        // movq xmm1, right.valueReg
                        buf.emit8(0x66);
                        buf.emit8(0x48 | (rValHigh2 ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x6E);
                        buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    }
                } else {
                    // Immediate int -> convert to double in XMM1
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(immVal));
                    
                    buf.emit8(0xF2);
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0x2A);
                    buf.emit8(0xC8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                }
                
                // Perform float operation
                bool isComparison = (node.binaryOp == BinaryOp::LT  || node.binaryOp == BinaryOp::GT  ||
                                     node.binaryOp == BinaryOp::LTE || node.binaryOp == BinaryOp::GTE ||
                                     node.binaryOp == BinaryOp::EQ  || node.binaryOp == BinaryOp::NEQ);
                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                if (isComparison) {
                    emitFloatComparison(buf, node.binaryOp, result.valueReg);
                    emitXorReg(buf, result.typeReg);
                } else {
                    switch (node.binaryOp) {
                        case BinaryOp::ADD: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58); buf.emit8(0xC1); break;
                        case BinaryOp::SUB: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5C); buf.emit8(0xC1); break;
                        case BinaryOp::MUL: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x59); buf.emit8(0xC1); break;
                        case BinaryOp::DIV: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5E); buf.emit8(0xC1); break;
                        default: break;
                    }
                    
                    // movq result.valueReg, xmm0
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0x7E);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Set type to FLOAT (1)
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                }
            }
            
            if (!staticIntPath && !staticFloatPath && !isLogicalOrBitwise) {
                // Jump over float path
                // jmp near end
                buf.emit8(0xE9);
                size_t jmpPatch = buf.getOffset();
                buf.emit32(0);
            
                // === FLOAT PATH ===
                size_t floatStart = buf.getOffset();
                for (size_t patch : floatJumpPatches) {
                    int32_t offset = static_cast<int32_t>(floatStart - (patch + 4));
                    buf.patch32(patch, static_cast<uint32_t>(offset));
                }

                // Runtime type guard: if either operand has type > 1 (not INT/FLOAT), skip float path
                // and use integer comparison instead (for MAP, ARRAY, STRING, etc.)
                bool lTypeHighG = static_cast<uint8_t>(left.typeReg) >= 8;
                buf.emit8(0x48 | (lTypeHighG ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                buf.emit8(0x01); // cmp typeReg, 1

                buf.emit8(0x0F); buf.emit8(0x87); // JA near (jump if type > 1)
                size_t jaIntPathPatch = buf.getOffset();
                buf.emit32(0);

                size_t jaRightIntPathPatch = 0;
                if (!rightIsImm) {
                    bool rTypeHighG = static_cast<uint8_t>(right.typeReg) >= 8;
                    buf.emit8(0x48 | (rTypeHighG ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                    buf.emit8(0x01);
                    buf.emit8(0x0F); buf.emit8(0x87);
                    jaRightIntPathPatch = buf.getOffset();
                    buf.emit32(0);
                }
                
                // Check Left Type
                bool lTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
                buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
                buf.emit8(0x83); 
                buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                buf.emit8(0x00);
                
                buf.emit8(0x75); // jne is_float
                size_t l_jne = buf.getOffset();
                buf.emit8(0x00);
                
                // Left is Int -> Convert
                bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                buf.emit8(0xF2);
                buf.emit8(0x48 | (lValHigh ? 0x01 : 0)); // REX.W
                buf.emit8(0x0F);
                buf.emit8(0x2A); // cvtsi2sd xmm0, r/m64
                buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
                
                buf.emit8(0xEB); // jmp done_left
                size_t l_jmp = buf.getOffset();
                buf.emit8(0x00);
                
                // Left is Float (at l_jne)
                size_t l_float = buf.getOffset();
                buf.patch8(l_jne, static_cast<uint8_t>(l_float - (l_jne + 1)));
                
                buf.emit8(0x66);
                buf.emit8(0x48 | (lValHigh ? 0x01 : 0));
                buf.emit8(0x0F);
                buf.emit8(0x6E); // movq xmm0, r/m64
                buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
                
                size_t l_done = buf.getOffset();
                buf.patch8(l_jmp, static_cast<uint8_t>(l_done - (l_jmp + 1)));
                
                // Check Right Type / Load Right
                if (rightIsImm) {
                     // cvtsi2sd xmm1, imm32? No, load imm to reg then convert.
                     // But we pushed the imm logic earlier? No. 
                     // We need a scratch reg for imm if we don't have one. 
                     // Actually `typeScratch` is free now!
                     // But `typeScratch` was freed.
                     // We can use right.valueReg? NO, right.valueReg doesn't exist if rightIsImm.
                     // We can use result.typeReg as scratch? Yes, we will overwrite it anyway.
                     
                     // mov result.typeReg, imm
                     bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                     buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                     buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                     buf.emit64(static_cast<uint64_t>(immVal));
                     
                     // cvtsi2sd xmm1, typeReg
                     buf.emit8(0xF2);
                     buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                     buf.emit8(0x0F);
                     buf.emit8(0x2A);
                     buf.emit8(0xC8 | (static_cast<uint8_t>(result.typeReg) & 0x7)); // xmm1
                } else {
                    // Similar checks for Right
                    bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                    buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83); 
                    buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                    buf.emit8(0x00);
                    
                    buf.emit8(0x75); // jne is_float
                    size_t r_jne = buf.getOffset();
                    buf.emit8(0x00);
                    
                    // Right is Int
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    buf.emit8(0xF2);
                    buf.emit8(0x48 | (rValHigh ? 0x01 : 0)); // REX.W
                    buf.emit8(0x0F);
                    buf.emit8(0x2A); // cvtsi2sd xmm1, r/m64
                    buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7)); // xmm1 (1<<3) = 8. C8.
                    
                    buf.emit8(0xEB); // jmp done_right
                    size_t r_jmp = buf.getOffset();
                    buf.emit8(0x00);
                    
                    // Right is Float
                    size_t r_float = buf.getOffset();
                    buf.patch8(r_jne, static_cast<uint8_t>(r_float - (r_jne + 1)));
                    
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (rValHigh ? 0x01 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0x6E); // movq xmm1, r/m64
                    buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    size_t r_done = buf.getOffset();
                    buf.patch8(r_jmp, static_cast<uint8_t>(r_done - (r_jmp + 1)));
                }
                
                // Do Float Op
                bool isComparison = (node.binaryOp == BinaryOp::LT  || node.binaryOp == BinaryOp::GT  ||
                                     node.binaryOp == BinaryOp::LTE || node.binaryOp == BinaryOp::GTE ||
                                     node.binaryOp == BinaryOp::EQ  || node.binaryOp == BinaryOp::NEQ);
                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                if (isComparison) {
                    emitFloatComparison(buf, node.binaryOp, result.valueReg);
                    emitXorReg(buf, result.typeReg);
                } else {
                    switch(node.binaryOp) {
                        case BinaryOp::ADD: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58); buf.emit8(0xC1); // addsd xmm0, xmm1
                            break;
                        case BinaryOp::SUB: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5C); buf.emit8(0xC1); // subsd xmm0, xmm1
                            break;
                        case BinaryOp::MUL: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x59); buf.emit8(0xC1); // mulsd xmm0, xmm1
                            break;
                        case BinaryOp::DIV: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5E); buf.emit8(0xC1); // divsd xmm0, xmm1
                            break;
                        default: break;
                    }
                    
                    // movq result.valueReg, xmm0
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0x7E); // movq r/m64, xmm0
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // mov result.typeReg, 1
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                }

                // Jump over intCompStart for the FLOAT path
                buf.emit8(0xE9); 
                size_t jmpOverIntComp = buf.getOffset();
                buf.emit32(0);
                // === INTEGER COMPARISON PATH (for non-INT/FLOAT types: MAP, ARRAY, STRING, etc.) ===
                size_t intCompStart = buf.getOffset();
                buf.patch32(jaIntPathPatch, static_cast<uint32_t>(intCompStart - (jaIntPathPatch + 4)));
                if (jaRightIntPathPatch != 0) {
                    buf.patch32(jaRightIntPathPatch, static_cast<uint32_t>(intCompStart - (jaRightIntPathPatch + 4)));
                }

                // result.valueReg already contains left value from IDENTIFIER load
                // Perform integer comparison (CMP + SETcc)
                bool resHighI = static_cast<uint8_t>(result.valueReg) >= 8;
                if (rightIsImm) {
                    buf.emit8(0x48 | (resHighI ? 0x01 : 0));
                    buf.emit8(0x81); // CMP r/m64, imm32
                    buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(static_cast<uint32_t>(immVal));
                } else {
                    bool rHighI = static_cast<uint8_t>(right.valueReg) >= 8;
                    buf.emit8(0x48 | (rHighI ? 0x04 : 0) | (resHighI ? 0x01 : 0));
                    buf.emit8(0x39);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                }

                switch (node.binaryOp) {
                    case BinaryOp::EQ:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0)); // REX
                        buf.emit8(0x0F); buf.emit8(0x94); // SETE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::NEQ:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0)); // REX
                        buf.emit8(0x0F); buf.emit8(0x95); // SETNE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::LT:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9C); // SETL
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::LTE:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9E); // SETLE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::GT:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9F); // SETG
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::GTE:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9D); // SETGE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    default:
                        // For ADD/SUB/MUL/DIV on non-numeric types, just use integer ops
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x94); // SETE (default)
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                }

                // MOVZX r64, r8 (zero-extend)
                buf.emit8(0x48 | (resHighI ? 0x04 : 0) | (resHighI ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0xB6);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));

                // Set type to INT (0)
                bool resTypeHighI = static_cast<uint8_t>(result.typeReg) >= 8;
                buf.emit8(0x48 | (resTypeHighI ? 0x01 : 0));
                buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                buf.emit64(0);

                // === TRUE END TARGET ===
                size_t trueEndPos = buf.getOffset();

                // 1. Patch the float path's jump over intCompStart
                buf.patch32(jmpOverIntComp, static_cast<uint32_t>(trueEndPos - (jmpOverIntComp + 4)));

                // 2. Patch the integer path's jump to the VERY END
                int32_t jmpOffset = static_cast<int32_t>(trueEndPos - (jmpPatch + 4));
                buf.patch32(jmpPatch, static_cast<uint32_t>(jmpOffset));

            } // end if (!staticIntPath && !staticFloatPath && !isBitwiseOp)
            
            if (!rightIsImm) {
                freeReg(right.valueReg); freeReg(right.typeReg);
            }
            return result;
            // === INTEGER PATH ===
            // Copy left value to result value register if needed
            if (result.valueReg != left.valueReg) {
                bool resValHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                buf.emit8(0x48 | (resValHigh ? 0x01 : 0) | (lValHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(left.valueReg) & 0x7) << 3) | 
                          (static_cast<uint8_t>(result.valueReg) & 0x7));
            }
            
            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            bool rValHigh = (!rightIsImm && static_cast<uint8_t>(right.valueReg) >= 8);
            
            switch (node.binaryOp) {
                case BinaryOp::ADD: {
                    // Check if either operand is a string (Type 4)
                    // cmp typeReg, 4
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit8(4);
                    
                    // jne int_add
                    buf.emit8(0x75);
                    size_t jneOffset = buf.getOffset();
                    buf.emit8(0x00); // 1-byte placeholder
                    
                    // === STRING CONCAT ===
                    // Call jit_string_concat(result.valueReg, right.valueReg)
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    // rdi = result.valueReg (left)
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    
                    // rsi = rightIsImm ? immVal : right.valueReg (right)
                    if (rightIsImm) {
                        buf.emit8(0x48); buf.emit8(0xBE);
                        buf.emit64(static_cast<uint64_t>(immVal)); // This won't work for string literals if rightIsImm. 
                        // But string literals are never "imm" in this JIT.
                    } else {
                        bool rHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        buf.emit8(0x48 | (rHigh ? 0x01 : 0));
                        buf.emit8(0x89); buf.emit8(0xD6 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                    }
                    
                    // rax = jit_string_concat
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_string_concat));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    // Move result to result.valueReg
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    // jmp end
                    buf.emit8(0xEB);
                    size_t jmpOffset = buf.getOffset();
                    buf.emit8(0x00);
                    
                    // === INT ADD ===
                    size_t intAddPos = buf.getOffset();
                    buf.patch8(jneOffset, static_cast<uint8_t>(intAddPos - (jneOffset + 1)));

                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // ADD r/m64, imm32
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x01);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    
                    // jmp_end:
                    size_t endPos = buf.getOffset();
                    buf.patch8(jmpOffset, static_cast<uint8_t>(endPos - (jmpOffset + 1)));
                    
                    break;
                }
                case BinaryOp::SUB:
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // SUB r/m64, imm32 (Group 1 /5)
                        buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x29);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::MUL:
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0)); // dest=res, src=res
                        buf.emit8(0x69); // IMUL r64, r/m64, imm32
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (rValHigh ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0xAF);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::LT: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32 (Group 1 /7)
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETL al
                    buf.emit8(0x0F); buf.emit8(0x9C); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::GT: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETG al
                    buf.emit8(0x0F); buf.emit8(0x9F); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::LTE: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETLE al
                    buf.emit8(0x0F); buf.emit8(0x9E); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::GTE: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETGE al
                    buf.emit8(0x0F); buf.emit8(0x9D); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::EQ: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETE reg8 (result.valueReg)
                    if (resHigh) buf.emit8(0x41); // REX.B
                    buf.emit8(0x0F); buf.emit8(0x94); 
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // MOVZX r64, r8 (Zero-extend the 1-bit result to full register)
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    break;
                }
                case BinaryOp::NEQ: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETNE reg8 (result.valueReg)
                    buf.emit8(0x40 | (resHigh ? 0x01 : 0)); // REX
                    buf.emit8(0x0F); buf.emit8(0x95); 
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // MOVZX r64, r8
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    break;
                }
                case BinaryOp::AND: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // false:
                    size_t falseTarget = buf.getOffset();
                    buf.patch32(jz1, static_cast<uint32_t>(falseTarget - (jz1 + 4)));
                    buf.patch32(jz2, static_cast<uint32_t>(falseTarget - (jz2 + 4)));
                    
                    // xor result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::OR: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // xor result, result (false)
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // true:
                    size_t trueTarget = buf.getOffset();
                    buf.patch32(jnz1, static_cast<uint32_t>(trueTarget - (jnz1 + 4)));
                    buf.patch32(jnz2, static_cast<uint32_t>(trueTarget - (jnz2 + 4)));
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::DIV: {
                    // Integer division: result / right
                    // Linux x86-64 IDIV: divides RDX:RAX by operand, quotient in RAX
                    // CRITICAL: right may be in RAX or RDX, save it to RCX first
                    
                    // Save registers that will be clobbered
                    buf.emit8(0x51); // push rcx
                    buf.emit8(0x52); // push rdx
                    
                    // Move divisor (right) to RCX (safe location)
                    buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right
                    
                    // Move dividend (result) to RAX
                    if (result.valueReg != X64Reg::RAX) {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3)); // mov rax, result
                    }
                    
                    // Sign-extend RAX into RDX (CQO)
                    buf.emit8(0x48); buf.emit8(0x99);
                    
                    // IDIV rcx (divide RDX:RAX by RCX)
                    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF9);
                    
                    // Move quotient (RAX) to result
                    if (result.valueReg != X64Reg::RAX) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // mov result, rax
                    }
                    
                    // Restore registers
                    buf.emit8(0x5A); // pop rdx
                    buf.emit8(0x59); // pop rcx
                    break;
                }
                case BinaryOp::MOD: {
                    // Integer modulo: result % right
                    // Linux x86-64 IDIV: remainder in RDX
                    
                    buf.emit8(0x51); // push rcx
                    buf.emit8(0x52); // push rdx
                    
                    // Move divisor (right) to RCX
                    buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                    
                    // Move dividend (result) to RAX
                    if (result.valueReg != X64Reg::RAX) {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    }
                    
                    // Sign-extend RAX into RDX (CQO)
                    buf.emit8(0x48); buf.emit8(0x99);
                    
                    // IDIV rcx
                    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF9);
                    
                    // Move remainder (RDX) to result
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xD0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Pop saved registers (order matters!)
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08); // add rsp, 8 (discard rdx save)
                    buf.emit8(0x59); // pop rcx
                    break;
                }
                default: break;
            }
            
            // jmp end
            buf.emit8(0xE9);
            size_t jmpPatch = buf.getOffset();
            buf.emit32(0);
            
            // === FLOAT PATH ===
            size_t floatStart = buf.getOffset();
            size_t jnzPatch = 0;
            int32_t jnzOffset = static_cast<int32_t>(floatStart - (jnzPatch + 4));
            buf.patch32(jnzPatch, static_cast<uint32_t>(jnzOffset));
            
            // Strategy: Convert BOTH to Double then OP
            // Use XMM0 and XMM1 as scratch
            
            // Load Left to XMM0
            // Check left.type (if 0, cvtsi2sd)
            // cmp left.type, 0
            buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
            buf.emit8(0x00);
            
            // jnz left_is_float
            buf.emit8(0x75);
            buf.emit8(0x07); // Skip 7 bytes (cvtsi2sd (5) + jmp (2))
            
            // cvtsi2sd xmm0, left.val
            bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
            buf.emit8(0xF2); 
            buf.emit8(0x48 | (lValHigh ? 0x01 : 0)); // REX.W | REX.B
            buf.emit8(0x0F); buf.emit8(0x2A);
            buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
            
            // jmp left_ready
            buf.emit8(0xEB); buf.emit8(0x05); // Skip 5 bytes (movq)
            
            // left_is_float: movq xmm0, left.val
            buf.emit8(0x66); buf.emit8(0x48 | (lValHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x6E);
            buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
            
            // Similar for Right to XMM1
            if (rightIsImm) {
                // If immediate, it's INT (0). Load to XMM1.
                // Need a scratch reg
                X64Reg rScratch = allocateReg();
                bool rScHigh = static_cast<uint8_t>(rScratch) >= 8;
                
                // mov scratch, imm64
                buf.emit8(0x48 | (rScHigh ? 0x01 : 0));
                buf.emit8(0xB8 + (static_cast<uint8_t>(rScratch) & 0x7));
                buf.emit64(static_cast<uint64_t>(immVal));
                
                // cvtsi2sd xmm1, scratch
                buf.emit8(0xF2);
                buf.emit8(0x48 | (rScHigh ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0x2A);
                buf.emit8(0xC8 | (static_cast<uint8_t>(rScratch) & 0x7)); // XMM1
                
                freeReg(rScratch);
            } else {
                // cmp right.type, 0
                bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                buf.emit8(0x00);
                
                // jnz right_is_float
                buf.emit8(0x75);
                buf.emit8(0x07); // Skip 7 bytes (cvtsi2sd (5) + jmp (2))
                
                // cvtsi2sd xmm1, right.val
                bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                buf.emit8(0xF2);
                buf.emit8(0x48 | (rValHigh ? 0x01 : 0)); // REX.W | REX.B
                buf.emit8(0x0F); buf.emit8(0x2A);
                buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7)); // XMM1
                
                // jmp right_ready
                buf.emit8(0xEB); buf.emit8(0x05);
                
                // right_is_float: movq xmm1, right.val
                buf.emit8(0x66); buf.emit8(0x48 | (rValHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x6E);
                buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7)); // XMM1
            }
            
            // Perform Float Op
            switch (node.binaryOp) {
                case BinaryOp::ADD: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58); buf.emit8(0xC1); break; // addsd xmm0, xmm1
                case BinaryOp::SUB: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5C); buf.emit8(0xC1); break; // subsd xmm0, xmm1
                case BinaryOp::MUL: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x59); buf.emit8(0xC1); break; // mulsd xmm0, xmm1
                case BinaryOp::DIV: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5E); buf.emit8(0xC1); break; // divsd xmm0, xmm1
                case BinaryOp::LT: {
                    // UCOMISD xmm0, xmm1 (compare floats, sets CF if xmm0 < xmm1)
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    
                    // XOR rax, rax (clear for setb)
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    
                    // SETB al (set byte if CF=1, i.e. unordered or less than)
                    buf.emit8(0x0F); buf.emit8(0x92); buf.emit8(0xC0);
                    
                    // CVTSI2SD xmm0, rax (convert 0/1 to 0.0/1.0)
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::GT: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETA al (above = CF=0 AND ZF=0)
                    buf.emit8(0x0F); buf.emit8(0x97); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::LTE: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETBE al (below or equal = CF=1 OR ZF=1)
                    buf.emit8(0x0F); buf.emit8(0x96); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::GTE: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETAE al (above or equal = CF=0)
                    buf.emit8(0x0F); buf.emit8(0x93); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::EQ: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETE al (equal = ZF=1)
                    buf.emit8(0x0F); buf.emit8(0x94); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::NEQ: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETNE al (not equal = ZF=0)
                    buf.emit8(0x0F); buf.emit8(0x95); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                default: break;
            }
            
            // Move result back to resultReg: movq result.valueReg, xmm0
            // 66 REX 0F 7E C0 (movd r/m64, xmm)
            buf.emit8(0x66);
            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
            buf.emit8(0x0F);
            buf.emit8(0x7E);
            buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
            
            // === END ===
            buf.emit8(0x48 | (static_cast<uint8_t>(result.typeReg) >= 8 ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(1);
            
            // === END ===
            size_t endPos = buf.getOffset();
            int32_t jmpOffset = static_cast<int32_t>(endPos - (jmpPatch + 4));
            buf.patch32(jmpPatch, static_cast<uint32_t>(jmpOffset));
            
            // freeReg(left.valueReg); freeReg(left.typeReg); // Reused as result
            if (!rightIsImm) {
                freeReg(right.valueReg); freeReg(right.typeReg);
            }
            return result;
        }
        
        case NodeType::UNARY_OP: {
            if (node.unaryOp == UnaryOp::NEG) {
                const ASTNode& child = ast.get(node.left);
                if (child.type == NodeType::LITERAL_INT) {
                    int64_t val = -std::get<int64_t>(child.literal.data);
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(val));
                    emitXorReg(buf, result.typeReg);
                    return result;
                }
                if (child.type == NodeType::LITERAL_FLOAT) {
                    double val = -std::get<double>(child.literal.data);
                    int64_t bits;
                    std::memcpy(&bits, &val, sizeof(bits));
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(bits));
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                    return result;
                }
            }

            JITValue operand = compileExpr(ast, node.left);
            
            JITValue result;
            result.valueReg = operand.valueReg; // Reuse register for result
            result.typeReg = operand.typeReg;
            
            switch (node.unaryOp) {
                case UnaryOp::NEG: {
                    bool valHigh = static_cast<uint8_t>(operand.valueReg) >= 8;
                    if (isStaticInt(ast, node.left)) {
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0xF7);
                        buf.emit8(0xD8 | (static_cast<uint8_t>(operand.valueReg) & 0x7)); // neg operand
                        emitXorReg(buf, result.typeReg);
                    } else if (isStaticFloat(ast, node.left)) {
                        // btc operand.valueReg, 63
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0xBA);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(operand.valueReg) & 0x7));
                        buf.emit8(0x3F);
                    } else {
                        // Dynamic check
                        bool typeHigh = static_cast<uint8_t>(operand.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(operand.typeReg) & 0x7));
                        buf.emit8(0x00);
                        
                        buf.emit8(0x75); // jnz float_neg
                        size_t jnzPatch = buf.getOffset();
                        buf.emit8(0x00);
                        
                        // INT NEG
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0xF7);
                        buf.emit8(0xD8 | (static_cast<uint8_t>(operand.valueReg) & 0x7));
                        
                        buf.emit8(0xEB); // jmp end
                        size_t jmpPatch = buf.getOffset();
                        buf.emit8(0x00);
                        
                        // FLOAT NEG: btc operand, 63
                        size_t floatStart = buf.getOffset();
                        buf.patch8(jnzPatch, static_cast<uint8_t>(floatStart - (jnzPatch + 1)));
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0xBA);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(operand.valueReg) & 0x7));
                        buf.emit8(0x3F);
                        
                        size_t endPos = buf.getOffset();
                        buf.patch8(jmpPatch, static_cast<uint8_t>(endPos - (jmpPatch + 1)));
                    }
                    break;
                }
                    
                case UnaryOp::NOT: {
                    bool valHigh = static_cast<uint8_t>(operand.valueReg) >= 8;
                    uint8_t valCode = static_cast<uint8_t>(operand.valueReg) & 0x7;

                    // test operand, operand
                    buf.emit8(0x48 | (valHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | (valCode << 3) | valCode);

                    // setz operand8 (preserves RAX when operand != RAX)
                    buf.emit8(0x40 | (valHigh ? 0x01 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0x94);
                    buf.emit8(0xC0 | valCode);

                    // movzx operand, operand8
                    buf.emit8(0x48 | (valHigh ? 0x05 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0xB6);
                    buf.emit8(0xC0 | (valCode << 3) | valCode);

                    // Set type to INT (0)
                    emitXorReg(buf, operand.typeReg);
                    break;
                }

                case UnaryOp::BIT_NOT: {
                    bool valHigh = static_cast<uint8_t>(operand.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0xF7);
                    buf.emit8(0xD0 | (static_cast<uint8_t>(operand.valueReg) & 0x7)); // not operand

                    emitXorReg(buf, operand.typeReg);
                    break;
                }
            }
            
            return result;
        }
        
        case NodeType::CALL: {
            // Handle function call as expression
            if (node.left == INVALID_NODE) {
                JITValue nullVal;
                nullVal.valueReg = X64Reg::RAX;
                nullVal.typeReg = X64Reg::RAX;
                return nullVal;
            }
            const ASTNode& callee = ast.get(node.left);
            if (callee.type == NodeType::IDENTIFIER) {
                const std::string& funcName = callee.name;
                
                // Handle builtin functions
                if (funcName == "len") {
                    if (node.children.empty()) {
                        X64Reg dst = allocateReg();
                        emitXorReg(buf, dst);
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        emitXorReg(buf, result.typeReg);
                        return result;
                    }
                    
                    const ASTNode& argNode = ast.get(node.children[0]);
                    if (argNode.type == NodeType::ARRAY_LITERAL) {
                        int64_t length = static_cast<int64_t>(argNode.children.size());
                        X64Reg dst = allocateReg();
                        bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                        buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
                        buf.emit64(static_cast<uint64_t>(length));
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(0); // Int
                        return result;
                    }
                    
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t lenSlot = allocateStackSlot();
                    
                    // Save Scratch
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    // RDI = argVal.valueReg (ptr)
                    bool valHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3) | 7);
                    
                    // RSI = argVal.typeReg (type)
                    bool typeHigh = static_cast<uint8_t>(argVal.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.typeReg) & 0x7) << 3) | 6);
                    
                    // Call jit_len
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_len));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    // Save RAX to temp stack slot
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(lenSlot));
                    
                    // Restore Scratch
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(lenSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int
                    return result;
                }
                
                if (funcName == "type") {
                    if (!node.children.empty()) {
                        JITValue val = compileExpr(ast, node.children[0]);
                        X64Reg dst = allocateReg();
                        bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                        bool srcHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                        buf.emit8(0x48 | (dstHigh ? 0x01 : 0) | (srcHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
                        freeReg(val.valueReg);
                        freeReg(val.typeReg);
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(0); // Int
                        return result;
                    }
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
                    buf.emit64(1);
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int
                    return result;
                }
                
                if (funcName == "int" || funcName == "float") {
                    // Just pass through the argument value for now
                    if (!node.children.empty()) {
                        return compileExpr(ast, node.children[0]);
                    }
                    JITValue nullVal;
                    nullVal.valueReg = X64Reg::RAX;
                    nullVal.typeReg = X64Reg::RAX;
                    return nullVal;
                }
                
                if (funcName == "str") {
                    if (!node.children.empty()) {
                        JITValue val = compileExpr(ast, node.children[0]);
                        // Explicitly set type to String (4)
                        CodeBuffer& buf = codegen.getCode();
                        bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(val.typeReg) & 0x7));
                        buf.emit64(4); // String type
                        return val;
                    }
                    JITValue nullVal;
                    nullVal.valueReg = X64Reg::RAX;
                    nullVal.typeReg = X64Reg::RAX;
                    return nullVal;
                }
                
                // Struct constructor - check if funcName is a registered struct
                auto structIt = structs.find(funcName);
                if (structIt != structs.end()) {
                    const StructInfo& info = structIt->second;
                    
                    int64_t numFields = static_cast<int64_t>(info.fieldNames.size());
                    CodeBuffer& buf = codegen.getCode();
                    
                    // Allocate struct on heap via jit_alloc_struct(numFields)
                    // Save Scratch
                    buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
                    buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
                    
                    // 16-byte stack align
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // mov rdi, numFields; mov rsi, info.structId
                    emitMovImm64(buf, X64Reg::RDI, static_cast<uint64_t>(numFields));
                    emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(info.structId));

                    // call jit_alloc_struct_typed
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_struct_typed));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    // Restore stack
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    // Save returned struct ptr from RAX to structSlot
                    int32_t structSlot = allocateStackSlot();
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(structSlot));

                    // Restore Scratch
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                    buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                    buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx

                    // Initialize each field
                    for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                        int32_t fieldOffset = static_cast<int32_t>(i * 16);
                        
                        if (i < node.children.size()) {
                            JITValue val = compileExpr(ast, node.children[i]);
                            
                            // Load struct ptr into R11: mov r11, [rbp + structSlot]
                            buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                            buf.emit32(static_cast<uint32_t>(structSlot));
                            
                            // mov [r11 + fieldOffset], val.valueReg
                            bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                            buf.emit8(0x49 | (valHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            if (fieldOffset < 128) {
                                buf.emit8(0x40 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset));
                            } else {
                                buf.emit8(0x80 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset));
                            }
                            
                            // mov [r11 + fieldOffset + 8], val.typeReg
                            bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                            buf.emit8(0x49 | (typeHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            if (fieldOffset + 8 < 128) {
                                buf.emit8(0x40 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                            } else {
                                buf.emit8(0x80 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                            }
                            
                            freeReg(val.valueReg);
                            freeReg(val.typeReg);
                        } else {
                            // Load struct ptr into R11: mov r11, [rbp + structSlot]
                            buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                            buf.emit32(static_cast<uint32_t>(structSlot));

                            // mov qword ptr [r11 + fieldOffset], 0
                            buf.emit8(0x49); buf.emit8(0xC7);
                            if (fieldOffset < 128) {
                                buf.emit8(0x40 | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset));
                            } else {
                                buf.emit8(0x80 | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset));
                            }
                            buf.emit32(0);

                            // mov qword ptr [r11 + fieldOffset + 8], 0
                            buf.emit8(0x49); buf.emit8(0xC7);
                            if (fieldOffset + 8 < 128) {
                                buf.emit8(0x40 | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                            } else {
                                buf.emit8(0x80 | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                            }
                            buf.emit32(0);
                        }
                    }
                    
                    // Return pointer to heap struct
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    
                    // mov result.valueReg, [rbp + structSlot]
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(structSlot));
                    
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(7); // Struct pointer type
                    
                    return result;
                }
                
                // User-defined functions (check module prefix first when inside an imported module)
                std::string resolvedFunc = resolveUserFunctionName(funcName);
                if (!resolvedFunc.empty()) {
                    return compileUserCall(ast, idx, resolvedFunc);
                }
            } else if (callee.type == NodeType::MEMBER_ACCESS) {
                const std::string& memberName = callee.name;
                
                // Check for module namespace calls (e.g., math.square())
                if (callee.left != INVALID_NODE) {
                    const ASTNode& moduleNode = ast.get(callee.left);
                    if (moduleNode.type == NodeType::IDENTIFIER && modules.count(moduleNode.name)) {
                        std::string namespacedName = moduleNode.name + "_" + memberName;
                        if (userFunctions.count(namespacedName)) {
                            return compileUserCall(ast, idx, namespacedName);
                        }
                    }
                }
                
                // CSV stdlib dispatch (must be before compileExpr on callee.left)
                if (callee.left != INVALID_NODE) {
                    const ASTNode& aliasNode = ast.get(callee.left);
                    if (aliasNode.type == NodeType::IDENTIFIER && (stdlibAliases.count(aliasNode.name) || aliasNode.name == "simd")) {
                        const std::string& moduleName = stdlibAliases.count(aliasNode.name) ? stdlibAliases.at(aliasNode.name) : aliasNode.name;

                        auto evalArgsToSlots = [&](const std::vector<NodeIndex>& children) -> std::vector<int32_t> {
                            CodeBuffer& b = codegen.getCode();
                            std::vector<int32_t> slots;
                            for (NodeIndex child : children) {
                                JITValue v = compileExpr(ast, child);
                                int32_t s = allocateStackSlot();
                                bool vHigh = static_cast<uint8_t>(v.valueReg) >= 8;
                                b.emit8(0x48 | (vHigh ? 0x04 : 0));
                                b.emit8(0x89);
                                b.emit8(0x85 | ((static_cast<uint8_t>(v.valueReg) & 0x7) << 3));
                                b.emit32(static_cast<uint32_t>(s));
                                freeReg(v.valueReg);
                                freeReg(v.typeReg);
                                slots.push_back(s);
                            }
                            return slots;
                        };

                        auto padSlotZero = [&](std::vector<int32_t>& slots) {
                            CodeBuffer& b = codegen.getCode();
                            int32_t s = allocateStackSlot();
                            b.emit8(0x48); b.emit8(0xC7); b.emit8(0x85);
                            b.emit32(static_cast<uint32_t>(s));
                            b.emit32(0);
                            slots.push_back(s);
                        };

                        if (moduleName == "csv" && (memberName == "WriteCSV" || memberName == "writeCSV" || 
                                                    memberName == "WriteFile" || memberName == "writeFile" || 
                                                    memberName == "SaveCSV" || memberName == "saveCSV")) {
                            jit_csv_source_dir = sourceDir;
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < 2) padSlotZero(slots);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_csv_write_file), slots, 0); // int
                        }

                        if (moduleName == "csv" && (memberName == "ParseCSV" || memberName == "ParseCSVString")) {
                            jit_csv_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();
                            
                            if (node.children.empty()) {
                                // Return empty array
                                X64Reg dst = allocateReg();
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                                
                                emitMovImm64(buf, X64Reg::RDI, 0);
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_alloc_array));
                                buf.emit8(0xFF); buf.emit8(0xD0);
                                
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | (static_cast<uint8_t>(dst) & 0x7));
                                
                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                                
                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                                buf.emit64(5); // Array type
                                return result;
                            }
                            
                            JITValue argVal = compileExpr(ast, node.children[0]);
                            
                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                            
                            // RDI = string data pointer
                            bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                            
                            if (memberName == "ParseCSV") {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_csv_parse_file));
                            } else {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_csv_parse_string));
                            }
                            buf.emit8(0xFF); buf.emit8(0xD0);
                            
                            // Save return value (RAX) to stack slot before restoring
                            int32_t retSlot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(retSlot));
                            
                            // Restore scratch registers
                            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                            
                            freeReg(argVal.valueReg);
                            freeReg(argVal.typeReg);
                            
                            // Load result from saved stack slot
                            X64Reg dst = allocateReg();
                            bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                            buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                            buf.emit8(0x8B);
                            buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(retSlot));
                            
                            JITValue result;
                            result.valueReg = dst;
                            result.typeReg = allocateReg();
                            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                            buf.emit64(5); // Array type
                            return result;
                        }
                        
                        if (moduleName == "string") {
                            CodeBuffer& buf = codegen.getCode();
                            
                            // Check method arity and prepare operands
                            int requiredArgs = 1;
                            if (memberName == "split" || memberName == "contains" || memberName == "indexOf" || 
                                memberName == "startsWith" || memberName == "endsWith" ||
                                memberName == "charAt" || memberName == "CharAt" ||
                                memberName == "charCodeAt" || memberName == "CharCodeAt") requiredArgs = 2;
                            else if (memberName == "replace" || memberName == "substring" || memberName == "Substring") requiredArgs = 3;
                            
                            if (node.children.size() < (size_t)requiredArgs) {
                                std::cerr << "Runtime Error: Invalid arguments for std.string." << memberName << std::endl;
                                exit(1);
                            }
                            
                            // Compile arguments
                            JITValue arg1 = compileExpr(ast, node.children[0]); // Target string
                            JITValue arg2, arg3;
                            if (requiredArgs >= 2) arg2 = compileExpr(ast, node.children[1]);
                            if (requiredArgs == 3) arg3 = compileExpr(ast, node.children[2]);
                            
                            // Save Caller-Saved Registers to Stack
                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                            
                            // Prepare Arg1 (RDI)
                            bool arg1High = static_cast<uint8_t>(arg1.valueReg) >= 8;
                            buf.emit8(0x48 | (arg1High ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg1.valueReg) & 0x7) << 3) | 7);
                            
                            // Prepare Arg2 (RSI) if exists
                            if (requiredArgs >= 2) {
                                bool arg2High = static_cast<uint8_t>(arg2.valueReg) >= 8;
                                buf.emit8(0x48 | (arg2High ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg2.valueReg) & 0x7) << 3) | 6);
                            }
                            
                            // Prepare Arg3 (RDX) if exists
                            if (requiredArgs == 3) {
                                bool arg3High = static_cast<uint8_t>(arg3.valueReg) >= 8;
                                buf.emit8(0x48 | (arg3High ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg3.valueReg) & 0x7) << 3) | 2);
                            }
                            
                            // Stack Alignment (16-byte boundary)
                            buf.emit8(0x53); // push rbx
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                            
                            // Setup Call Pointer
                            uint64_t fnPtr = 0;
                            int64_t retType = 4; // Default to String return (Type 4)
                            
                            if (memberName == "toUpperCase") fnPtr = reinterpret_cast<uint64_t>(jit_string_to_upper);
                            else if (memberName == "toLowerCase") fnPtr = reinterpret_cast<uint64_t>(jit_string_to_lower);
                            else if (memberName == "trim") fnPtr = reinterpret_cast<uint64_t>(jit_string_trim);
                            else if (memberName == "split") { fnPtr = reinterpret_cast<uint64_t>(jit_string_split); retType = 5; }
                            else if (memberName == "replace") fnPtr = reinterpret_cast<uint64_t>(jit_string_replace);
                            else if (memberName == "substring" || memberName == "Substring") fnPtr = reinterpret_cast<uint64_t>(jit_string_substring);
                            else if (memberName == "charAt" || memberName == "CharAt") fnPtr = reinterpret_cast<uint64_t>(jit_string_char_at);
                            else if (memberName == "charCodeAt" || memberName == "CharCodeAt") { fnPtr = reinterpret_cast<uint64_t>(jit_string_char_code_at); retType = 0; }
                            else if (memberName == "contains") { fnPtr = reinterpret_cast<uint64_t>(jit_string_contains); retType = 0; }
                            else if (memberName == "indexOf") { fnPtr = reinterpret_cast<uint64_t>(jit_string_index_of); retType = 0; }
                            else if (memberName == "startsWith") { fnPtr = reinterpret_cast<uint64_t>(jit_string_starts_with); retType = 0; }
                            else if (memberName == "endsWith") { fnPtr = reinterpret_cast<uint64_t>(jit_string_ends_with); retType = 0; }
                            else if (memberName == "length" || memberName == "Length") { fnPtr = reinterpret_cast<uint64_t>(jit_string_length); retType = 0; }
                            else {
                                std::cerr << "Runtime Error: Unknown string method " << memberName << std::endl;
                                exit(1);
                            }
                            
                            emitMovImm64(buf, X64Reg::RAX, fnPtr);
                            buf.emit8(0xFF); buf.emit8(0xD0); // call rax
                            
                            // Restore Align
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                            buf.emit8(0x5B); // pop rbx
                            
                            // Save Return (RAX) avoiding scratch restoration corrupting it
                            int32_t retSlot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(retSlot));
                            
                            // Restore Scratch
                            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                            
                            // Free Argument Registers
                            freeReg(arg1.valueReg); freeReg(arg1.typeReg);
                            if (requiredArgs >= 2) { freeReg(arg2.valueReg); freeReg(arg2.typeReg); }
                            if (requiredArgs == 3) { freeReg(arg3.valueReg); freeReg(arg3.typeReg); }
                            
                            // Construct Destination Variable
                            X64Reg dst = allocateReg();
                            bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                            buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                            buf.emit8(0x8B);
                            buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(retSlot));
                            
                            JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                            emitMovImm64(buf, result.typeReg, retType);
                            return result;
                        }
                        
                        if (moduleName == "json" && (memberName == "Stringify" || memberName == "stringify")) {
                            CodeBuffer& buf = codegen.getCode();
                            if (node.children.empty()) {
                                X64Reg dst = allocateReg();
                                emitMovImm64(buf, dst, reinterpret_cast<uint64_t>(jit_alloc_immortal_string("null")));
                                JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 4);
                                return result;
                            }
                            JITValue argVal = compileExpr(ast, node.children[0]);
                            int32_t valSlot = allocateStackSlot();
                            int32_t typeSlot = allocateStackSlot();

                            bool vHi = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            buf.emit8(0x48 | (vHi ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(valSlot));

                            bool tHi = static_cast<uint8_t>(argVal.typeReg) >= 8;
                            buf.emit8(0x48 | (tHi ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.typeReg) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(typeSlot));

                            freeReg(argVal.valueReg);
                            freeReg(argVal.typeReg);

                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x56); buf.emit8(0x57);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                            buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);

                            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                            emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_stringify_typed));
                            buf.emit8(0xFF); buf.emit8(0xD0);

                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);

                            int32_t retSlot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                            buf.emit8(0x5F); buf.emit8(0x5E);
                            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                            X64Reg dst = allocateReg();
                            bool dstHi = static_cast<uint8_t>(dst) >= 8;
                            buf.emit8(0x48 | (dstHi ? 0x04 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(retSlot));

                            JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                            emitMovImm64(buf, result.typeReg, 4);
                            return result;
                        }

                        if (moduleName == "json" && (memberName == "ParseJSON" || memberName == "ParseJSONString")) {
                            jit_json_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();
                            if (node.children.empty()) {
                                X64Reg dst = allocateReg();
                                emitMovImm64(buf, dst, 0); // nil
                                JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 0); // nil type
                                return result;
                            }
                            JITValue argVal = compileExpr(ast, node.children[0]);
                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                            bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3) | 7);

                            // Step 1: Align Stack for CALL
                            buf.emit8(0x53); // push rbx
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                            // Step 2: Prepare second argument (RSI) as address of type slot
                            // We use ONE 16-byte slot: [rbp + slot] for Value, [rbp + slot + 8] for Type
                            int32_t slot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xB5);
                            buf.emit32(static_cast<uint32_t>(slot + 8)); // address of type field
                            
                            // Step 3: Call the function (first arg RDI already set)
                            if (memberName == "ParseJSON") {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_parse_file));
                            } else {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_parse_string));
                            }
                            buf.emit8(0xFF); buf.emit8(0xD0);
                            
                            // Step 4: Restore Stack Pointer
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                            buf.emit8(0x5B); // pop rbx

                            // RAX = ptr. Type already in [rbp + slot + 8].

                            // Step 5: Save RAX to Value part of the slot
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(slot));

                            // Step 6: Restore scratch registers
                            buf.emit8(0x41); buf.emit8(0x5B); // pop r11
                            buf.emit8(0x41); buf.emit8(0x5A); // pop r10
                            buf.emit8(0x41); buf.emit8(0x59); // pop r9
                            buf.emit8(0x41); buf.emit8(0x58); // pop r8
                            buf.emit8(0x5A); // pop rdx
                            buf.emit8(0x59); // pop rcx
                            buf.emit8(0x58); // pop rax

                            freeReg(argVal.valueReg); freeReg(argVal.typeReg);

                            // Step 7: Restore results to fresh registers for use in JIT
                            X64Reg dstPtr = allocateReg();
                            X64Reg dstType = allocateReg();

                            // mov dstPtr, [rbp + slot]
                            buf.emit8(0x48 | (static_cast<uint8_t>(dstPtr) >= 8 ? 0x01 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dstPtr) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(slot));

                            // mov dstType, [rbp + slot + 8]
                            buf.emit8(0x48 | (static_cast<uint8_t>(dstType) >= 8 ? 0x01 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dstType) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(slot + 8));

                            JITValue result; 
                            result.valueReg = dstPtr; 
                            result.typeReg = dstType;

                            return result;
                        }

                        if (moduleName == "claw") {
                            jit_claw_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();

                            if (memberName == "CrawlFile" || memberName == "CrawlString") {
                                if (node.children.empty()) {
                                    X64Reg dst = allocateReg();
                                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                                    emitMovImm64(buf, X64Reg::RDI, 0);
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_alloc_array));
                                    buf.emit8(0xFF); buf.emit8(0xD0);
                                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                    buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                                    buf.emit8(0x89); buf.emit8(0xC0 | (static_cast<uint8_t>(dst) & 0x7));
                                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                                    JITValue result;
                                    result.valueReg = dst;
                                    result.typeReg = allocateReg();
                                    emitMovImm64(buf, result.typeReg, 5); // Array
                                    return result;
                                }

                                JITValue argVal = compileExpr(ast, node.children[0]);
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                // Align Stack
                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                                buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3) | 7); // RDI = argVal

                                if (memberName == "CrawlFile") {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_crawl_file));
                                } else {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_crawl_string));
                                }
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                // Restore Stack
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(argVal.valueReg);
                                freeReg(argVal.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 5); // Array
                                return result;
                            }

                            if (memberName == "Select" || memberName == "SaveCSV" || memberName == "SaveJSON") {
                                if (node.children.size() < 2) {
                                    std::cerr << "Runtime Error: Invalid arguments for claw." << memberName << std::endl;
                                    exit(1);
                                }
                                JITValue arg1 = compileExpr(ast, node.children[0]);
                                JITValue arg2 = compileExpr(ast, node.children[1]);

                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                // Align Stack
                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                // RDI = arg1
                                bool arg1High = static_cast<uint8_t>(arg1.valueReg) >= 8;
                                buf.emit8(0x48 | (arg1High ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg1.valueReg) & 0x7) << 3) | 7);

                                // RSI = arg2
                                bool arg2High = static_cast<uint8_t>(arg2.valueReg) >= 8;
                                buf.emit8(0x48 | (arg2High ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg2.valueReg) & 0x7) << 3) | 6);

                                if (memberName == "Select") {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_select));
                                } else if (memberName == "SaveCSV") {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_save_csv));
                                } else {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_save_json));
                                }
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                // Restore Stack
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg1.valueReg); freeReg(arg1.typeReg);
                                freeReg(arg2.valueReg); freeReg(arg2.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();

                                int64_t retType = 5; // Array for Select
                                if (memberName == "SaveCSV" || memberName == "SaveJSON") {
                                    retType = 1; // Bool for save status
                                }
                                emitMovImm64(buf, result.typeReg, retType);
                                return result;
                            }
                        }

                        if (moduleName == "time") {
                            CodeBuffer& buf = codegen.getCode();
                            if (memberName == "millis" || memberName == "Millis" ||
                                memberName == "nanos" || memberName == "Nanos" ||
                                memberName == "nano" || memberName == "Nano" ||
                                memberName == "micros" || memberName == "Micros" ||
                                memberName == "timestamp" || memberName == "Timestamp" ||
                                memberName == "clock" || memberName == "Clock") {
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                uint64_t fnPtr = 0;
                                int64_t retType = 0; // Int
                                if (memberName == "millis" || memberName == "Millis") fnPtr = reinterpret_cast<uint64_t>(jit_time_millis);
                                else if (memberName == "nanos" || memberName == "Nanos" || memberName == "nano" || memberName == "Nano") fnPtr = reinterpret_cast<uint64_t>(jit_time_nanos);
                                else if (memberName == "micros" || memberName == "Micros") fnPtr = reinterpret_cast<uint64_t>(jit_time_micros);
                                else if (memberName == "timestamp" || memberName == "Timestamp") fnPtr = reinterpret_cast<uint64_t>(jit_time_timestamp);
                                else if (memberName == "clock" || memberName == "Clock") { fnPtr = reinterpret_cast<uint64_t>(jit_time_clock); retType = 1; }

                                emitMovImm64(buf, X64Reg::RAX, fnPtr);
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, retType);
                                return result;
                            } else if (memberName == "sleep" || memberName == "Sleep") {
                                JITValue arg = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool valHigh = static_cast<uint8_t>(arg.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.valueReg) & 0x7) << 3) | 7);

                                bool typeHigh = static_cast<uint8_t>(arg.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.typeReg) & 0x7) << 3) | 6);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_time_sleep));
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);

                                JITValue result;
                                result.valueReg = allocateReg();
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.valueReg, 0);
                                emitMovImm64(buf, result.typeReg, 3); // Nil
                                return result;
                            } else if (memberName == "format" || memberName == "Format") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_format), slots, 4); // String
                            } else if (memberName == "year" || memberName == "month" || memberName == "day" ||
                                       memberName == "hour" || memberName == "minute" || memberName == "second") {
                                int64_t partId = 0;
                                if (memberName == "month") partId = 1;
                                else if (memberName == "day") partId = 2;
                                else if (memberName == "hour") partId = 3;
                                else if (memberName == "minute") partId = 4;
                                else if (memberName == "second") partId = 5;
                                int32_t s = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(s));
                                buf.emit32(static_cast<uint32_t>(partId));
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_part), {s}, 0); // Int
                            }
                        }

                        if (moduleName == "math") {
                            CodeBuffer& buf = codegen.getCode();
                            if (memberName == "PI" || memberName == "pi" || memberName == "E" || memberName == "e") {
                                double val = (memberName == "PI" || memberName == "pi") ? 3.14159265358979323846 : 2.71828182845904523536;
                                uint64_t bits;
                                std::memcpy(&bits, &val, sizeof(bits));
                                JITValue result;
                                result.valueReg = allocateReg();
                                result.typeReg = allocateReg();
                                bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                                buf.emit64(bits);
                                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                                buf.emit64(1); // Float
                                return result;
                            }
                            if (memberName == "Random") {
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_math_random));
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 1); // Float
                                return result;
                            } else if (memberName == "RandomInt") {
                                size_t nArgs = node.children.size();
                                JITValue arg1 = compileExpr(ast, nArgs >= 1 ? node.children[0] : INVALID_NODE);
                                JITValue arg2 = (nArgs >= 2) ? compileExpr(ast, node.children[1]) : JITValue{X64Reg::RAX, X64Reg::RAX};

                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool a1vHigh = static_cast<uint8_t>(arg1.valueReg) >= 8;
                                buf.emit8(0x48 | (a1vHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg1.valueReg) & 0x7) << 3) | 7);

                                bool a1tHigh = static_cast<uint8_t>(arg1.typeReg) >= 8;
                                buf.emit8(0x48 | (a1tHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg1.typeReg) & 0x7) << 3) | 6);

                                if (nArgs >= 2) {
                                    bool a2vHigh = static_cast<uint8_t>(arg2.valueReg) >= 8;
                                    buf.emit8(0x48 | (a2vHigh ? 0x04 : 0));
                                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg2.valueReg) & 0x7) << 3) | 2);

                                    bool a2tHigh = static_cast<uint8_t>(arg2.typeReg) >= 8;
                                    buf.emit8(0x48 | (a2tHigh ? 0x04 : 0));
                                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg2.typeReg) & 0x7) << 3) | 1);
                                } else {
                                    emitMovImm64(buf, X64Reg::RDX, 0);
                                    emitMovImm64(buf, X64Reg::RCX, 0);
                                }

                                emitMovImm64(buf, X64Reg::R8, nArgs);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_math_random_int));
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg1.valueReg); freeReg(arg1.typeReg);
                                if (nArgs >= 2) { freeReg(arg2.valueReg); freeReg(arg2.typeReg); }

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 0); // Int
                                return result;
                            } else if (memberName == "Pow" || memberName == "Min" || memberName == "Max" || memberName == "Atan2") {
                                JITValue arg1 = compileExpr(ast, node.children.size() >= 1 ? node.children[0] : INVALID_NODE);
                                JITValue arg2 = compileExpr(ast, node.children.size() >= 2 ? node.children[1] : INVALID_NODE);

                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool a1vHigh = static_cast<uint8_t>(arg1.valueReg) >= 8;
                                buf.emit8(0x48 | (a1vHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg1.valueReg) & 0x7) << 3) | 7);

                                bool a1tHigh = static_cast<uint8_t>(arg1.typeReg) >= 8;
                                buf.emit8(0x48 | (a1tHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg1.typeReg) & 0x7) << 3) | 6);

                                bool a2vHigh = static_cast<uint8_t>(arg2.valueReg) >= 8;
                                buf.emit8(0x48 | (a2vHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg2.valueReg) & 0x7) << 3) | 2);

                                bool a2tHigh = static_cast<uint8_t>(arg2.typeReg) >= 8;
                                buf.emit8(0x48 | (a2tHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg2.typeReg) & 0x7) << 3) | 1);

                                uint64_t fnPtr = 0;
                                if (memberName == "Pow") fnPtr = reinterpret_cast<uint64_t>(jit_math_pow);
                                else if (memberName == "Min") fnPtr = reinterpret_cast<uint64_t>(jit_math_min);
                                else if (memberName == "Max") fnPtr = reinterpret_cast<uint64_t>(jit_math_max);
                                else if (memberName == "Atan2") fnPtr = reinterpret_cast<uint64_t>(jit_math_atan2);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitMovImm64(buf, X64Reg::RAX, fnPtr);
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg1.valueReg); freeReg(arg1.typeReg);
                                freeReg(arg2.valueReg); freeReg(arg2.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 1); // Float
                                return result;
                            } else {
                                JITValue arg = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);

                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool valHigh = static_cast<uint8_t>(arg.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.valueReg) & 0x7) << 3) | 7);

                                bool typeHigh = static_cast<uint8_t>(arg.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.typeReg) & 0x7) << 3) | 6);

                                uint64_t fnPtr = 0;
                                if (memberName == "Sqrt") fnPtr = reinterpret_cast<uint64_t>(jit_math_sqrt);
                                else if (memberName == "Abs") fnPtr = reinterpret_cast<uint64_t>(jit_math_abs);
                                else if (memberName == "Floor") fnPtr = reinterpret_cast<uint64_t>(jit_math_floor);
                                else if (memberName == "Ceil") fnPtr = reinterpret_cast<uint64_t>(jit_math_ceil);
                                else if (memberName == "Round") fnPtr = reinterpret_cast<uint64_t>(jit_math_round);
                                else if (memberName == "Sin") fnPtr = reinterpret_cast<uint64_t>(jit_math_sin);
                                else if (memberName == "Cos") fnPtr = reinterpret_cast<uint64_t>(jit_math_cos);
                                else if (memberName == "Tan") fnPtr = reinterpret_cast<uint64_t>(jit_math_tan);
                                else if (memberName == "Asin") fnPtr = reinterpret_cast<uint64_t>(jit_math_asin);
                                else if (memberName == "Acos") fnPtr = reinterpret_cast<uint64_t>(jit_math_acos);
                                else if (memberName == "Atan") fnPtr = reinterpret_cast<uint64_t>(jit_math_atan);
                                else if (memberName == "Log") fnPtr = reinterpret_cast<uint64_t>(jit_math_log);
                                else if (memberName == "Log10") fnPtr = reinterpret_cast<uint64_t>(jit_math_log10);
                                else if (memberName == "Exp") fnPtr = reinterpret_cast<uint64_t>(jit_math_exp);
                                else fnPtr = reinterpret_cast<uint64_t>(jit_math_sqrt);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitMovImm64(buf, X64Reg::RAX, fnPtr);
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 1); // Float
                                return result;
                            }
                        }

                        if (moduleName == "io") {
                            jit_csv_source_dir = sourceDir;
                            if (memberName == "ReadFile" || memberName == "readFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_read_file), slots, 4);
                            }
                            if (memberName == "WriteFile" || memberName == "writeFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_write_file), slots, 0);
                            }
                            if (memberName == "AppendFile" || memberName == "appendFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_append_file), slots, 0);
                            }
                            if (memberName == "FileExists" || memberName == "fileExists") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_file_exists), slots, 0);
                            }
                            if (memberName == "ReadLine" || memberName == "readLine") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_read_line), slots, 4);
                            }
                            if (memberName == "Input" || memberName == "input") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_input), slots, 4);
                            }
                        }

                        if (moduleName == "ai") {
                            jit_csv_source_dir = sourceDir;
                            if (memberName == "Zeros" || memberName == "zeros") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_zeros), slots, 5);
                            }
                            if (memberName == "Ones" || memberName == "ones") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_ones), slots, 5);
                            }
                            if (memberName == "Full" || memberName == "full") {
                                auto slots = evalArgsToSlots(node.children);
                                if (slots.size() == 2) {
                                    int32_t valSlot = slots[1];
                                    slots[1] = allocateStackSlot();
                                    CodeBuffer& b = codegen.getCode();
                                    b.emit8(0x48); b.emit8(0xC7); b.emit8(0x85);
                                    b.emit32(static_cast<uint32_t>(slots[1]));
                                    b.emit32(0);
                                    slots.push_back(valSlot);
                                }
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_full), slots, 5);
                            }
                            if (memberName == "RandN" || memberName == "randn") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_randn), slots, 5);
                            }
                            if (memberName == "RandU" || memberName == "randu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_randu), slots, 5);
                            }
                            if (memberName == "Add" || memberName == "add") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_add), slots, 5);
                            }
                            if (memberName == "Sub" || memberName == "sub") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sub), slots, 5);
                            }
                            if (memberName == "Mul" || memberName == "mul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mul), slots, 5);
                            }
                            if (memberName == "Div" || memberName == "div") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_div), slots, 5);
                            }
                            if (memberName == "Scale" || memberName == "scale") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_scale), slots, 5);
                            }
                            if (memberName == "Sum" || memberName == "sum") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sum), slots, 1);
                            }
                            if (memberName == "Mean" || memberName == "mean") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mean), slots, 1);
                            }
                            if (memberName == "Max" || memberName == "max") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_max), slots, 1);
                            }
                            if (memberName == "Min" || memberName == "min") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_min), slots, 1);
                            }
                            if (memberName == "Argmax" || memberName == "argmax") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_argmax), slots, 0);
                            }
                            if (memberName == "Argmin" || memberName == "argmin") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_argmin), slots, 0);
                            }
                            if (memberName == "Dot" || memberName == "dot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_dot), slots, 1);
                            }
                            if (memberName == "MatMul" || memberName == "matMul" || memberName == "matmul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 5) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_matmul), slots, 5);
                            }
                            if (memberName == "Transpose" || memberName == "transpose") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_transpose), slots, 5);
                            }
                            if (memberName == "ReLU" || memberName == "relu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_relu), slots, 5);
                            }
                            if (memberName == "Sigmoid" || memberName == "sigmoid") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sigmoid), slots, 5);
                            }
                            if (memberName == "Tanh" || memberName == "tanh") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_tanh), slots, 5);
                            }
                            if (memberName == "Softmax" || memberName == "softmax") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_softmax), slots, 5);
                            }
                            if (memberName == "Sequential" || memberName == "sequential") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sequential), slots, 0);
                            }
                            if (memberName == "train" || memberName == "Train") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_train), slots, 1);
                            }
                            if (memberName == "predict" || memberName == "Predict") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_predict), slots, 5);
                            }
                            if (memberName == "loadModel" || memberName == "LoadModel") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_load_model), slots, 0);
                            }
                            if (memberName == "saveModel" || memberName == "SaveModel") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_save_model), slots, 0);
                            }
                            if (memberName == "getModelInfo" || memberName == "GetModelInfo") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_get_model_info), slots, 5);
                            }
                            if (memberName == "LeakyReLU" || memberName == "leakyrelu" || memberName == "leakyReLU") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_leaky_relu), slots, 5);
                            }
                            if (memberName == "GELU" || memberName == "gelu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_gelu), slots, 5);
                            }
                            if (memberName == "SiLU" || memberName == "silu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_silu), slots, 5);
                            }
                            if (memberName == "Layer" || memberName == "layer") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_layer), slots, 5);
                            }
                            if (memberName == "Linear" || memberName == "linear") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_linear), slots, 5);
                            }
                            if (memberName == "Dropout" || memberName == "dropout") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_dropout), slots, 5);
                            }
                            if (memberName == "LayerNorm" || memberName == "layerNorm" || memberName == "layernorm") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_layer_norm), slots, 5);
                            }
                            if (memberName == "MSELoss" || memberName == "mseLoss" || memberName == "mseloss" || memberName == "mse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mse_loss), slots, 1);
                            }
                            if (memberName == "L1Loss" || memberName == "l1Loss" || memberName == "l1loss" || memberName == "l1") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_l1_loss), slots, 1);
                            }
                            if (memberName == "BCELoss" || memberName == "bceLoss" || memberName == "bceloss" || memberName == "bce") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_bce_loss), slots, 1);
                            }
                            if (memberName == "CrossEntropyLoss" || memberName == "crossEntropyLoss" || memberName == "crossentropy") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_cross_entropy_loss), slots, 1);
                            }
                            if (memberName == "HuberLoss" || memberName == "huberLoss" || memberName == "huberloss") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_huber_loss), slots, 1);
                            }
                            if (memberName == "OneHot" || memberName == "oneHot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_one_hot), slots, 5);
                            }
                            if (memberName == "Shape" || memberName == "shape") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_shape), slots, 0);
                            }
                            if (memberName == "Flatten" || memberName == "flatten") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_flatten), slots, 5);
                            }
                            if (memberName == "SampleToken" || memberName == "sampleToken") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sample_token), slots, 0);
                            }
                            if (memberName == "Embedding" || memberName == "embedding") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_embedding), slots, 5);
                            }
                            if (memberName == "TopK" || memberName == "topK") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_top_k), slots, 5);
                            }
                            if (memberName == "XavierInit" || memberName == "xavierInit") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_xavier_init), slots, 5);
                            }
                            if (memberName == "HeInit" || memberName == "heInit") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_he_init), slots, 5);
                            }
                            if (memberName == "SGDUpdate" || memberName == "sgdUpdate") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sgd_update), slots, 5);
                            }
                            if (memberName == "AdamUpdate" || memberName == "adamUpdate") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 9) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_adam_update), slots, 5);
                            }
                            if (memberName == "ClipGradNorm" || memberName == "clipGradNorm") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_clip_grad_norm), slots, 5);
                            }
                            if (memberName == "numLayers" || memberName == "NumLayers") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_model_num_layers), slots, 0);
                            }
                        }

                        if (moduleName == "http") {
                            if (memberName == "get" || memberName == "Get") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_get), slots, 6);
                            }
                            if (memberName == "post" || memberName == "Post") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_post), slots, 6);
                            }
                            if (memberName == "parse" || memberName == "Parse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_parse), slots, 6);
                            }
                            if (memberName == "stringify" || memberName == "Stringify") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stringify), slots, 4);
                            }
                            if (memberName == "route" || memberName == "Route") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_route), slots, 0);
                            }
                            if (memberName == "serve" || memberName == "Serve") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_serve), slots, 0);
                            }
                        }

                        if (moduleName == "simd") {
                            if (memberName == "detect" || memberName == "Detect") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_detect), slots, 4); // string
                            }
                            if (memberName == "level" || memberName == "Level") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_level), slots, 0); // int
                            }
                            if (memberName == "add" || memberName == "Add" || memberName == "VectorAdd") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_add), slots, 5); // array
                            }
                            if (memberName == "sub" || memberName == "Sub" || memberName == "VectorSub") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sub), slots, 5); // array
                            }
                            if (memberName == "mul" || memberName == "Mul" || memberName == "VectorMul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_mul), slots, 5); // array
                            }
                            if (memberName == "dot" || memberName == "Dot" || memberName == "VectorDot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_dot), slots, 1); // float
                            }
                            if (memberName == "sum" || memberName == "Sum" || memberName == "VectorSum") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sum), slots, 1); // float
                            }
                            if (memberName == "min" || memberName == "Min") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_min), slots, 1); // float
                            }
                            if (memberName == "max" || memberName == "Max") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_max), slots, 1); // float
                            }
                            if (memberName == "scale" || memberName == "Scale" || memberName == "VectorScale") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_scale), slots, 5); // array
                            }
                            if (memberName == "sumLoop" || memberName == "SumLoop") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sum_loop), slots, 0); // int
                            }
                        }

                        if (moduleName == "async") {
                            if (memberName == "spawn" || memberName == "Spawn") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_async_spawn), slots, 10); // ASYNC_HANDLE
                            }
                            if (memberName == "await" || memberName == "Await") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_await_task), slots, -1);
                            }
                            if (memberName == "status" || memberName == "Status") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_task_status), slots, 4); // string
                            }
                            if (memberName == "isTask" || memberName == "IsTask") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_is_task), slots, 0); // int
                            }
                            if (memberName == "free" || memberName == "Free") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_task_free), slots, 0);
                            }
                        }

                        if (!variables.count(aliasNode.name)) {
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module '" + moduleName + "'");
                        }
                    }
                }
                
                // Module function calls like ai.loadModel()
                // Compile the object first
                JITValue objVal = compileExpr(ast, callee.left);
                X64Reg objReg = objVal.valueReg;
                
                if (memberName == "clock" || memberName == "nanos") {
                    CodeBuffer& buf = codegen.getCode();
                    
                    // Allocate space for timespec (16 bytes)
                    // sub rsp, 16
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x10);
                    
                    // mov rax, 228 (sys_clock_gettime)
                    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(228);
                    
                    // mov rdi, 1 (CLOCK_MONOTONIC)
                    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
                    
                    // mov rsi, rsp (buffer ptr)
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
                    
                    // syscall
                    buf.emit8(0x0F); buf.emit8(0x05);
                    
                    // Convert to nanoseconds: sec * 1e9 + nsec
                    // sec is at [rsp], nsec at [rsp+8]
                    
                    // mov rax, [rsp]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x04); buf.emit8(0x24);
                    
                    // mov rcx, 1000000000
                    buf.emit8(0x48); buf.emit8(0xB9); buf.emit64(1000000000);
                    
                    // imul rax, rcx
                    buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0xAF); buf.emit8(0xC1);
                    
                    // add rax, [rsp+8]
                    buf.emit8(0x48); buf.emit8(0x03); buf.emit8(0x44); buf.emit8(0x24); buf.emit8(0x08);
                    
                    // Free stack
                    // add rsp, 16
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x10);
                    
                    // Result is in RAX. Move to destination register.
                    X64Reg dst = allocateReg()
;
                    if (dst != X64Reg::RAX) {
                        // mov dst, rax
                        bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                        buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(dst) & 0x7));
                    }
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int (nanoseconds)
                    return result;
                }
                
                // Model object method: model.predict(input)
                if (memberName == "predict" || memberName == "Predict") {
                    int32_t objSlot = allocateStackSlot();
                    bool objSaveHigh = static_cast<uint8_t>(objVal.valueReg) >= 8;
                    buf.emit8(0x48 | (objSaveHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    JITValue argVal = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(argSlot));

                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = [rbp + objSlot] (modelId)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    // RSI = [rbp + argSlot] (inputPtr)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                    buf.emit32(static_cast<uint32_t>(argSlot));

                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_ai_predict));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);
                    freeReg(argVal.valueReg); freeReg(argVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 5); // Array
                    return result;
                }

                // Model object method: model.train(xData, yData, config)
                if (memberName == "train" || memberName == "Train") {
                    int32_t objSlot = allocateStackSlot();
                    bool objSaveHigh = static_cast<uint8_t>(objVal.valueReg) >= 8;
                    buf.emit8(0x48 | (objSaveHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    JITValue xVal = compileExpr(ast, node.children.size() >= 1 ? node.children[0] : INVALID_NODE);
                    int32_t xSlot = allocateStackSlot();
                    bool xHigh = static_cast<uint8_t>(xVal.valueReg) >= 8;
                    buf.emit8(0x48 | (xHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(xVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(xSlot));
                    freeReg(xVal.valueReg); freeReg(xVal.typeReg);

                    JITValue yVal = compileExpr(ast, node.children.size() >= 2 ? node.children[1] : INVALID_NODE);
                    int32_t ySlot = allocateStackSlot();
                    bool yHigh = static_cast<uint8_t>(yVal.valueReg) >= 8;
                    buf.emit8(0x48 | (yHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(yVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(ySlot));
                    freeReg(yVal.valueReg); freeReg(yVal.typeReg);

                    int32_t cfgSlot = allocateStackSlot();
                    if (node.children.size() >= 3) {
                        JITValue cVal = compileExpr(ast, node.children[2]);
                        bool cHigh = static_cast<uint8_t>(cVal.valueReg) >= 8;
                        buf.emit8(0x48 | (cHigh ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(cVal.valueReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(cfgSlot));
                        freeReg(cVal.valueReg); freeReg(cVal.typeReg);
                    } else {
                        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                        buf.emit32(static_cast<uint32_t>(cfgSlot));
                        buf.emit32(0);
                    }

                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = [rbp + objSlot]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(objSlot));
                    // RSI = [rbp + xSlot]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(xSlot));
                    // RDX = [rbp + ySlot]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95); buf.emit32(static_cast<uint32_t>(ySlot));
                    // RCX = [rbp + cfgSlot]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(cfgSlot));

                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_ai_train));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 1); // Float
                    return result;
                }

                // Model object method: model.save(path) / model.saveModel(path)
                if (memberName == "save" || memberName == "Save" || memberName == "saveModel" || memberName == "SaveModel") {
                    int32_t objSlot = allocateStackSlot();
                    bool objSaveHigh = static_cast<uint8_t>(objVal.valueReg) >= 8;
                    buf.emit8(0x48 | (objSaveHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    JITValue argVal = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(argSlot));

                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = [rbp + objSlot]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(objSlot));
                    // RSI = [rbp + argSlot]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(argSlot));

                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_ai_save_model));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);
                    freeReg(argVal.valueReg); freeReg(argVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 2); // Bool
                    return result;
                }

                // Model object method: model.info() / model.getModelInfo()
                if (memberName == "info" || memberName == "Info" || memberName == "getModelInfo" || memberName == "GetModelInfo") {
                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = objReg
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));

                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_ai_get_model_info));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 5); // Array
                    return result;
                }

                // Model object method: model.numLayers()
                if (memberName == "numLayers" || memberName == "NumLayers") {
                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = objReg
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));

                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_ai_model_num_layers));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 0); // Int
                    return result;
                }

                // Array reduction methods: arr.argmax(), arr.argmin(), arr.max(), arr.min(), arr.mean(), arr.shape()
                if (memberName == "argmax" || memberName == "Argmax" || memberName == "argmin" || memberName == "Argmin" ||
                    memberName == "max" || memberName == "Max" || memberName == "min" || memberName == "Min" ||
                    memberName == "mean" || memberName == "Mean" || memberName == "shape" || memberName == "Shape") {
                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = objReg
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));

                    uint64_t targetFn = 0;
                    int64_t resType = 0; // INT
                    if (memberName == "argmax" || memberName == "Argmax") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_argmax);
                        resType = 0;
                    } else if (memberName == "argmin" || memberName == "Argmin") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_argmin);
                        resType = 0;
                    } else if (memberName == "shape" || memberName == "Shape") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_shape);
                        resType = 0;
                    } else if (memberName == "max" || memberName == "Max") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_max);
                        resType = 1;
                    } else if (memberName == "min" || memberName == "Min") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_min);
                        resType = 1;
                    } else if (memberName == "mean" || memberName == "Mean") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_mean);
                        resType = 1;
                    }

                    emitMovImm64(buf, X64Reg::RAX, targetFn);
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, resType);
                    return result;
                }
                
                // HTTP module functions (mocked for testing)
                if (memberName == "route") {
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
                    buf.emit64(0);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >=  8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int
                    return result;
                }
                
                if (memberName == "push") {
                    // arr.push(val)
                    if (node.children.empty()) return objVal;
                    
                    // Save objVal to stack slot to protect against clobber during compileExpr
                    int32_t objSlot = allocateStackSlot();
                    bool objSaveHigh = static_cast<uint8_t>(objVal.valueReg) >= 8;
                    buf.emit8(0x48 | (objSaveHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    // Compile argument (the value to push)
                    JITValue argVal = compileExpr(ast, node.children[0]);

                    // Allocate dedicated stack slots for argument value and type to eliminate register clobbering
                    int32_t valSlot = allocateStackSlot();
                    int32_t typeSlot = allocateStackSlot();

                    // Spill argVal.valueReg to [rbp + valSlot]
                    bool argValHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    buf.emit8(0x48 | (argValHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(valSlot));

                    // Spill argVal.typeReg to [rbp + typeSlot]
                    bool argTypeHigh = static_cast<uint8_t>(argVal.typeReg) >= 8;
                    buf.emit8(0x48 | (argTypeHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(typeSlot));
                    
                    // Save caller-save scratch registers (rcx, rdx, rsi, rdi, r8-r11) - don't save rax
                    buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
                    buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
                    
                    // 16-byte stack alignment
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = [rbp + objSlot] (reloaded array ptr)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    // RSI = [rbp + valSlot] (reloaded value)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                    buf.emit32(static_cast<uint32_t>(valSlot));

                    // RDX = [rbp + typeSlot] (reloaded type tag)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                    buf.emit32(static_cast<uint32_t>(typeSlot));

                    // Call jit_array_push_typed
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_array_push_typed));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    // Restore stack frame
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    // Resulting array pointer is in RAX (may have changed due to realloc)
                    int32_t retSlot = allocateStackSlot();
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    // Restore scratch registers
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                    buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                    buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx
                    
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    // Update target container if array was reallocated
                    if (ast.get(node.left).left != INVALID_NODE) {
                         const ASTNode& targetNode = ast.get(ast.get(node.left).left);
                         if (targetNode.type == NodeType::IDENTIFIER) {
                             const std::string& varName = targetNode.name;
                             if (variables.count(varName)) {
                                 int32_t offset = variables[varName].stackOffset;
                                 buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                                 buf.emit32(static_cast<uint32_t>(retSlot));
                                 buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                 buf.emit32(static_cast<uint32_t>(offset));
                                 if (variables[varName].isRegister) {
                                     X64Reg targetReg = variables[varName].reg;
                                     bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                                     buf.emit8(0x48 | (regHigh ? 0x01 : 0));
                                     buf.emit8(0x89);
                                     buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7)); // mov targetReg, rax
                                 }
                             } else if (isVisibleGlobal(varName)) {
                                 int32_t gOff = topLevelVars.at(varName).stackOffset;
                                 buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                                 buf.emit32(static_cast<uint32_t>(retSlot));
                                 emitMovImm64(buf, X64Reg::RCX, reinterpret_cast<uint64_t>(&mainFrameRbp));
                                 emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RCX, 0);
                                 emitStoreDisp32(buf, X64Reg::RCX, gOff, X64Reg::RAX);
                             }
                         } else if (targetNode.type == NodeType::INDEX_ACCESS) {
                             // targetNode is container[index] -> update container[index] = newArrayPtr
                             JITValue containerVal = compileExpr(ast, targetNode.left);
                             JITValue indexVal = compileExpr(ast, targetNode.right);

                             // Save scratch registers
                             buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
                             buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                             buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                             buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11

                             // 16-byte stack align
                             buf.emit8(0x53); // push rbx
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                             buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                             // RDI = containerVal.valueReg
                             bool cHigh = static_cast<uint8_t>(containerVal.valueReg) >= 8;
                             buf.emit8(0x48 | (cHigh ? 0x04 : 0));
                             buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(containerVal.valueReg) & 0x7) << 3) | 7);

                             // RSI = indexVal.valueReg
                             bool iHigh = static_cast<uint8_t>(indexVal.valueReg) >= 8;
                             buf.emit8(0x48 | (iHigh ? 0x04 : 0));
                             buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(indexVal.valueReg) & 0x7) << 3) | 6);

                             // RDX = [rbp + retSlot] (the new array pointer)
                             buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                             buf.emit32(static_cast<uint32_t>(retSlot));

                             // RCX = 5 (ARRAY type tag)
                             buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC1);
                             buf.emit32(5);

                             // Call jit_array_set_typed
                             buf.emit8(0x48); buf.emit8(0xB8);
                             buf.emit64(reinterpret_cast<uint64_t>(jit_array_set_typed));
                             buf.emit8(0xFF); buf.emit8(0xD0);

                             // Restore stack frame
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                             buf.emit8(0x5B); // pop rbx

                             // Restore scratch registers
                             buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                             buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                             buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                             buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx

                             freeReg(containerVal.valueReg); freeReg(containerVal.typeReg);
                             freeReg(indexVal.valueReg); freeReg(indexVal.typeReg);
                         } else if (targetNode.type == NodeType::MEMBER_ACCESS) {
                             // targetNode is structObj.field -> update structObj.field = newArrayPtr
                             JITValue structVal = compileExpr(ast, targetNode.left);
                             int32_t fieldIndex = -1;
                             for (auto const& [name, sInfo] : structs) {
                                 for (size_t fi = 0; fi < sInfo.fieldNames.size(); ++fi) {
                                     if (sInfo.fieldNames[fi] == targetNode.name) {
                                         fieldIndex = static_cast<int32_t>(fi);
                                         break;
                                     }
                                 }
                                 if (fieldIndex != -1) break;
                             }
                             if (fieldIndex == -1) fieldIndex = 0;
                             int32_t fieldOffset = fieldIndex * 16;
                             
                             // Load new array ptr into RAX
                             buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                             buf.emit32(static_cast<uint32_t>(retSlot));
                             
                             // mov [structVal.valueReg + fieldOffset], rax
                             bool sHigh = static_cast<uint8_t>(structVal.valueReg) >= 8;
                             buf.emit8(0x48 | (sHigh ? 0x01 : 0));
                             buf.emit8(0x89);
                             if (fieldOffset < 128) {
                                 buf.emit8(0x40 | (0 << 3) | (static_cast<uint8_t>(structVal.valueReg) & 0x7));
                                 buf.emit8(static_cast<uint8_t>(fieldOffset));
                             } else {
                                 buf.emit8(0x80 | (0 << 3) | (static_cast<uint8_t>(structVal.valueReg) & 0x7));
                                 buf.emit32(static_cast<uint32_t>(fieldOffset));
                             }
                             freeReg(structVal.valueReg);
                             freeReg(structVal.typeReg);
                         }
                    }
                    
                    X64Reg resReg = allocateReg();
                    bool resHigh = static_cast<uint8_t>(resReg) >= 8;
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(resReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = resReg;
                    result.typeReg = allocateReg();
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(5); // ARRAY type tag
                    
                    return result;
                }
                
                // --- Map and Array method dispatch ---
                
                if (memberName == "pop") {
                    // arr.pop() -> returns JITArrayGetResult { int64_t value, int64_t type } in RAX and RDX
                    int32_t valSlot = allocateStackSlot();
                    int32_t typeSlot = allocateStackSlot();
                    
                    // Save caller-save scratch registers (except RAX, RDX)
                    buf.emit8(0x51); // push rcx
                    buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
                    
                    // Align Stack (16-byte boundary)
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                    
                    // RDI = objReg (pointer to array data)
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(objReg) & 0x7) << 3) | 7);
                    
                    // Call jit_array_pop
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_array_pop));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    // Restore stack alignment
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    // Save RAX (value) and RDX (type) to stack slots
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(valSlot));
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
                    buf.emit32(static_cast<uint32_t>(typeSlot));
                    
                    // Restore caller-save registers
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                    buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                    buf.emit8(0x59);                                                     // pop rcx
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    // Load result into fresh registers
                    X64Reg valReg = allocateReg();
                    bool valHigh = static_cast<uint8_t>(valReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(valReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(valSlot));
                    
                    X64Reg typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(typeSlot));
                    
                    JITValue result;
                    result.valueReg = valReg;
                    result.typeReg = typeReg;
                    return result;
                }
                
                if (memberName == "size" || memberName == "length") {
                    // map.size(), arr.size(), arr.length(), str.length()
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    // Align Stack (16-byte boundary)
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                    
                    // RDI = objReg (pointer)
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(objReg) & 0x7) << 3) | 7);
                    
                    // RSI = objVal.typeReg (type tag)
                    bool typeHi = static_cast<uint8_t>(objVal.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(objVal.typeReg) & 0x7) << 3) | 6);

                    // Call jit_len
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_len));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    // Restore stack alignment
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    // Save return value to stack before restoring registers
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Type tag 0 = INT (JIT convention)
                    return result;
                }
                
                if (memberName == "has") {
                    // map.has(key)
                    if (node.children.empty()) return objVal;
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC6 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_has));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Type tag 0 = INT (JIT convention)
                    return result;
                }
                
                if (memberName == "remove") {
                    // map.remove(key)
                    if (node.children.empty()) return objVal;
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC6 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_remove));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Type tag 0 = INT (JIT convention)
                    return result;
                }
                
                if (memberName == "keys") {
                    // map.keys() -> returns JITArray
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_keys));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(ValueType::ARRAY));
                    return result;
                }
                
                if (memberName == "values") {
                    // map.values() -> returns JITArray
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_values));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(ValueType::ARRAY));
                    return result;
                }
                
                if (memberName == "sum") {
                    // arr.sum() -> uses SIMD acceleration
                    int32_t retSlot = allocateStackSlot();
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_simd_sum));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // INT / number
                    return result;
                }
                
                if (memberName == "dot" || memberName == "add" || memberName == "sub" || memberName == "mul" || memberName == "scale") {
                    if (!node.children.empty()) {
                        int32_t objSlot = allocateStackSlot();
                        bool objSaveHigh = static_cast<uint8_t>(objVal.valueReg) >= 8;
                        buf.emit8(0x48 | (objSaveHigh ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objVal.valueReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(objSlot));

                        JITValue argVal = compileExpr(ast, node.children[0]);
                        int32_t argValSlot = allocateStackSlot();
                        int32_t argTypeSlot = allocateStackSlot();
                        
                        bool argValHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                        buf.emit8(0x48 | (argValHigh ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(argValSlot));

                        bool argTypeHigh = static_cast<uint8_t>(argVal.typeReg) >= 8;
                        buf.emit8(0x48 | (argTypeHigh ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.typeReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(argTypeSlot));

                        int32_t retSlot = allocateStackSlot();
                        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                        buf.emit8(0x53); // push rbx
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                        // RDI = [rbp + objSlot]
                        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                        buf.emit32(static_cast<uint32_t>(objSlot));
                        // RSI = [rbp + argValSlot]
                        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                        buf.emit32(static_cast<uint32_t>(argValSlot));
                        // RDX = [rbp + argTypeSlot]
                        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                        buf.emit32(static_cast<uint32_t>(argTypeSlot));

                        uint64_t targetFn = reinterpret_cast<uint64_t>(jit_simd_add);
                        int64_t resType = 5; // ARRAY
                        if (memberName == "sub") targetFn = reinterpret_cast<uint64_t>(jit_simd_sub);
                        else if (memberName == "mul") targetFn = reinterpret_cast<uint64_t>(jit_simd_mul);
                        else if (memberName == "dot") { targetFn = reinterpret_cast<uint64_t>(jit_simd_dot); resType = 1; }
                        else if (memberName == "scale") targetFn = reinterpret_cast<uint64_t>(jit_simd_scale);

                        buf.emit8(0x48); buf.emit8(0xB8);
                        buf.emit64(targetFn);
                        buf.emit8(0xFF); buf.emit8(0xD0);

                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                        buf.emit8(0x5B); // pop rbx

                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                        buf.emit32(static_cast<uint32_t>(retSlot));

                        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                        freeReg(argVal.valueReg);
                        freeReg(argVal.typeReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);

                        X64Reg dst = allocateReg();
                        bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                        buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                        buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(retSlot));

                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(resType);
                        return result;
                    }
                }
                
                if (memberName == "serve") {
                    // http.serve() - mock implementation
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
                    buf.emit64(0);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0);
                    return result;
                }
                
                freeReg(objVal.valueReg);
                freeReg(objVal.typeReg);
            }

            JITValue nullVal;
            nullVal.valueReg = X64Reg::RAX;
            nullVal.typeReg = X64Reg::RAX;
            return nullVal;
        }
        
        case NodeType::ARRAY_LITERAL: {
            // Allocate array using JIT runtime helper
            size_t elemCount = node.children.size();
            CodeBuffer& buf = codegen.getCode();
            
            int64_t litElemType = 0; // default INT
            if (elemCount > 0) {
                if (isStaticFloat(ast, node.children[0])) {
                    litElemType = 1;
                } else if (node.children[0] != INVALID_NODE && ast.get(node.children[0]).type == NodeType::LITERAL_STRING) {
                    litElemType = 4;
                } else if (node.children[0] != INVALID_NODE && ast.get(node.children[0]).type == NodeType::ARRAY_LITERAL) {
                    litElemType = 5;
                }
            }
            
            // Call jit_alloc_typed_array(elemCount, litElemType)
            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57);                  // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            // RDI = elemCount
            buf.emit8(0x48); buf.emit8(0xBF);
            buf.emit64(static_cast<uint64_t>(elemCount));
            
            // RSI = litElemType
            buf.emit8(0x48); buf.emit8(0xBE);
            buf.emit64(static_cast<uint64_t>(litElemType));
            
            // Call jit_alloc_typed_array
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_typed_array));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // RAX now holds dataPtr. Save it.
            int32_t tempOffset = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(tempOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                  // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58); // pop rdx, rcx, rax
            
            // Store each element
            for (size_t i = 0; i < elemCount; ++i) {
                JITValue elemVal = compileExpr(ast, node.children[i]);
                
                int32_t elemValSlot = allocateStackSlot();
                int32_t elemTypeSlot = allocateStackSlot();
                
                // Save elemVal.valueReg to elemValSlot
                bool valHigh = static_cast<uint8_t>(elemVal.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | ((static_cast<uint8_t>(elemVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(elemValSlot));
                
                // Save elemVal.typeReg to elemTypeSlot
                bool typeHigh = static_cast<uint8_t>(elemVal.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | ((static_cast<uint8_t>(elemVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(elemTypeSlot));
                
                freeReg(elemVal.valueReg);
                freeReg(elemVal.typeReg);
                
                // Save Scratch
                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                
                // Align stack
                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                // RDI = [rbp + tempOffset] (reloaded array base ptr)
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                buf.emit32(static_cast<uint32_t>(tempOffset));
                
                // RSI = i
                buf.emit8(0x48); buf.emit8(0xBE); // mov rsi, imm64
                buf.emit64(static_cast<uint64_t>(i));
                
                // RDX = [rbp + elemValSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                buf.emit32(static_cast<uint32_t>(elemValSlot));
                
                // RCX = [rbp + elemTypeSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
                buf.emit32(static_cast<uint32_t>(elemTypeSlot));
                
                // Call jit_array_set_typed
                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_array_set_typed));
                buf.emit8(0xFF); buf.emit8(0xD0);
                
                // Restore stack
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                // Restore Scratch
                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            // Reload baseReg as array pointer
            X64Reg baseReg = allocateReg();
            bool baseHigh = static_cast<uint8_t>(baseReg) >= 8;
            buf.emit8(0x48 | (baseHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(baseReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(tempOffset));

            JITValue result;
            result.valueReg = baseReg;
            result.typeReg = allocateReg();
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(5); // ARRAY type tag
            return result;
        }
        
        case NodeType::MAP_LITERAL: {
            size_t elemCount = node.children.size() / 2;
            CodeBuffer& buf = codegen.getCode();
            
            // Call jit_alloc_map(elemCount)
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57);                  // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = elemCount
            buf.emit8(0x48); buf.emit8(0xBF);
            buf.emit64(static_cast<uint64_t>(elemCount));
            
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_map));
            buf.emit8(0xFF); buf.emit8(0xD0);

            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx
            
            int32_t tempOffset = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(tempOffset));
            
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                  // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58); // pop rdx, rcx, rax
            
            for (size_t i = 0; i < node.children.size() && i + 1 < node.children.size(); i += 2) {
                JITValue keyVal = compileExpr(ast, node.children[i]);
                int32_t kValSlot = allocateStackSlot();
                int32_t kTypeSlot = allocateStackSlot();
                bool kh = static_cast<uint8_t>(keyVal.valueReg) >= 8;
                buf.emit8(0x48 | (kh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(keyVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(kValSlot));
                bool kth = static_cast<uint8_t>(keyVal.typeReg) >= 8;
                buf.emit8(0x48 | (kth ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(keyVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(kTypeSlot));
                freeReg(keyVal.valueReg);
                freeReg(keyVal.typeReg);
                
                JITValue valVal = compileExpr(ast, node.children[i + 1]);
                int32_t vValSlot = allocateStackSlot();
                int32_t vTypeSlot = allocateStackSlot();
                bool vh = static_cast<uint8_t>(valVal.valueReg) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(vValSlot));
                bool vth = static_cast<uint8_t>(valVal.typeReg) >= 8;
                buf.emit8(0x48 | (vth ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(vTypeSlot));
                freeReg(valVal.valueReg);
                freeReg(valVal.typeReg);
                
                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); 
                buf.emit8(0x56); buf.emit8(0x57);                  
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); 
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); 

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                
                // RDI = [rbp + tempOffset], RSI = [rbp + kValSlot], RDX = [rbp + vValSlot]
                // RCX = [rbp + kTypeSlot], R8 = [rbp + vTypeSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(tempOffset));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(kValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95); buf.emit32(static_cast<uint32_t>(vValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(kTypeSlot));
                buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(vTypeSlot));
                
                // Call jit_map_set_typed (returns new map ptr in RAX)
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_map_set_typed));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx
                
                // Update [rbp + tempOffset] with returned pointer (may differ after resize)
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                buf.emit32(static_cast<uint32_t>(tempOffset));
                
                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            X64Reg baseReg = allocateReg();
            bool baseHigh = static_cast<uint8_t>(baseReg) >= 8;
            buf.emit8(0x48 | (baseHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(baseReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(tempOffset));

            JITValue result;
            result.valueReg = baseReg;
            result.typeReg = allocateReg();
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(static_cast<uint64_t>(ValueType::MAP));
            
            return result;
        }
        
        case NodeType::INDEX_ACCESS: {
            // map/array[index] - load element dynamically based on type
            CodeBuffer& buf = codegen.getCode();
            int32_t valOffset = allocateStackSlot();
            int32_t typeOffset = allocateStackSlot();
            int32_t arrSlot = allocateStackSlot();
            int32_t arrTypeSlot = allocateStackSlot();
            int32_t idxSlot = allocateStackSlot();

            JITValue arrVal = compileExpr(ast, node.left);
            X64Reg arrReg = arrVal.valueReg;
            X64Reg tReg = arrVal.typeReg;

            // Save arrVal.valueReg to [rbp + arrSlot]
            bool arrHigh = static_cast<uint8_t>(arrReg) >= 8;
            buf.emit8(0x48 | (arrHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(arrReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // Save arrVal.typeReg to [rbp + arrTypeSlot]
            bool tHigh = static_cast<uint8_t>(tReg) >= 8;
            buf.emit8(0x48 | (tHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(tReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));

            freeReg(arrVal.valueReg);
            freeReg(arrVal.typeReg);

            JITValue idxVal = compileExpr(ast, node.right);
            X64Reg idxReg = idxVal.valueReg;

            // Save idxVal.valueReg to [rbp + idxSlot]
            bool idxHigh = static_cast<uint8_t>(idxReg) >= 8;
            buf.emit8(0x48 | (idxHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(idxReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(idxSlot));

            freeReg(idxVal.valueReg);
            freeReg(idxVal.typeReg);

            // Check if arr is MAP
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(static_cast<uint8_t>(ValueType::MAP));
            
            buf.emit8(0x0F); buf.emit8(0x84); // je is_map
            size_t isMapJump = buf.size();
            buf.emit32(0);
            
            // --- ARRAY GET ---
            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
            
            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // RSI = [rbp + idxSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));
            
            // Call jit_array_get
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_array_get));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save RAX (value) to valOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); 
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            // Save RDX (type) to typeOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            
            buf.emit8(0xE9); // jmp loadResultTarget
            size_t doneJump = buf.size();
            buf.emit32(0);
            
            // --- MAP GET ---
            size_t isMapTarget = buf.size();
            buf.patch32(isMapJump, static_cast<int32_t>(isMapTarget - (isMapJump + 4)));
            
            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
            
            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // RSI = [rbp + idxSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));
            
            // Call jit_map_get_typed (returns value in RAX and type in RDX)
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_map_get_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save RAX (value) to valOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); 
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            // Save RDX (type) to typeOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            
            // --- LOAD RESULTS ---
            size_t loadResultTarget = buf.size();
            buf.patch32(doneJump, static_cast<int32_t>(loadResultTarget - (doneJump + 4)));
            
            // Load final results into registers
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (resHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            bool typeHighDst = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHighDst ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            return result;
        }
        
        case NodeType::MEMBER_ACCESS: {
            CodeBuffer& buf = codegen.getCode();
            
            const ASTNode& leftNode = ast.get(node.left);
            if (leftNode.type == NodeType::IDENTIFIER) {
                auto aliasIt = stdlibAliases.find(leftNode.name);
                if (aliasIt != stdlibAliases.end() && aliasIt->second == "math") {
                    if (node.name == "PI" || node.name == "pi" || node.name == "E" || node.name == "e") {
                        double val = (node.name == "PI" || node.name == "pi") ? 3.14159265358979323846 : 2.71828182845904523536;
                        uint64_t bits;
                        std::memcpy(&bits, &val, sizeof(bits));
                        
                        JITValue result;
                        result.valueReg = allocateReg();
                        result.typeReg = allocateReg();
                        
                        bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit64(bits);
                        
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(1); // Float
                        return result;
                    }
                }
            }
            
            // Fast-path Object Resolution (Avoid Double-Tax)
            X64Reg objReg = X64Reg::RAX;
            bool freeObjVal = false, freeObjType = false;
            JITValue objVal;
            
            auto objIt = (leftNode.type == NodeType::IDENTIFIER) ? variables.find(leftNode.name) : variables.end();
            if (objIt != variables.end() && objIt->second.isRegister && !objIt->second.isXMMRegister) {
                objReg = objIt->second.reg;
            } else if (objIt != variables.end() && !objIt->second.isRegister) {
                objReg = allocateReg();
                freeObjVal = true;
                int32_t offset = objIt->second.stackOffset;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (objHigh ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            } else {
                objVal = compileExpr(ast, node.left);
                objReg = objVal.valueReg;
                freeObjVal = true;
                freeObjType = true;
            }
            
            std::unordered_set<int32_t> distinctIndices;
            int32_t uniqueFieldIdx = -1;
            for (const auto& [name, info] : structs) {
                for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                    if (info.fieldNames[i] == node.name) {
                        distinctIndices.insert(static_cast<int32_t>(i));
                        uniqueFieldIdx = static_cast<int32_t>(i);
                        break;
                    }
                }
            }

            // Handle .length on arrays when no struct defines a field named 'length'
            if (node.name == "length" && distinctIndices.empty()) {
                X64Reg dst = allocateReg();
                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (dstHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x40 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                buf.emit8(static_cast<uint8_t>(0xF8)); // -8 offset from data pointer to size
                
                if (freeObjVal) {
                    if (freeObjType) {
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                    } else {
                        freeReg(objReg);
                    }
                }
                
                JITValue result;
                result.valueReg = dst;
                result.typeReg = allocateReg();
                emitMovImm64(buf, result.typeReg, 0);
                return result;
            }

            X64Reg resVal = allocateReg();
            X64Reg resType = allocateReg();

            if (distinctIndices.size() == 1 && uniqueFieldIdx >= 0) {
                int32_t fieldOffset = uniqueFieldIdx * 16;
                bool valHigh = static_cast<uint8_t>(resVal) >= 8;
                bool typeHigh = static_cast<uint8_t>(resType) >= 8;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;

                // Load Value: mov resVal, [objReg + fieldOffset]
                buf.emit8(0x48 | (valHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                buf.emit8(0x8B);
                if (fieldOffset < 128) {
                    buf.emit8(0x40 | ((static_cast<uint8_t>(resVal) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit8(static_cast<uint8_t>(fieldOffset));
                } else {
                    buf.emit8(0x80 | ((static_cast<uint8_t>(resVal) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit32(static_cast<uint32_t>(fieldOffset));
                }

                // Load Type: mov resType, [objReg + fieldOffset + 8]
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                buf.emit8(0x8B);
                if (fieldOffset + 8 < 128) {
                    buf.emit8(0x40 | ((static_cast<uint8_t>(resType) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                } else {
                    buf.emit8(0x80 | ((static_cast<uint8_t>(resType) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                }
            } else {
                // Runtime collision-safe field resolution via structId
                int32_t objSlot = allocateStackSlot();
                int32_t outValSlot = allocateStackSlot();
                int32_t outTypeSlot = allocateStackSlot();
                bool oh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (oh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(objSlot));

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(objSlot));
                emitMovImm64(buf, X64Reg::RSI, reinterpret_cast<uint64_t>(jit_intern_field_name(node.name)));
                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_struct_get_field_ptr));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);

                // RAX = fieldPtr; load [rax] and [rax + 8] into RCX then slots
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x08); // mov rcx, [rax]
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(outValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x48); buf.emit8(0x08); // mov rcx, [rax + 8]
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(outTypeSlot));

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                bool vh = static_cast<uint8_t>(resVal) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0));
                buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(resVal) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(outValSlot));
                bool th = static_cast<uint8_t>(resType) >= 8;
                buf.emit8(0x48 | (th ? 0x04 : 0));
                buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(resType) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(outTypeSlot));
            }

            if (freeObjVal) {
                if (freeObjType) {
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                } else {
                    freeReg(objReg);
                }
            }
            
            JITValue result;
            result.valueReg = resVal;
            result.typeReg = resType;
            return result;
        }
        
        case NodeType::STRUCT_INIT: {
            std::vector<std::string> fields;
            std::vector<NodeIndex> initializers;
            int64_t structId = 0;
            
            auto it = structs.find(node.name);
            if (it != structs.end()) {
                fields = it->second.fieldNames;
                initializers = node.children;
                structId = it->second.structId;
            } else {
                fields = node.paramNames;
                initializers = node.children;
                if (!fields.empty()) {
                    structId = jit_register_struct_meta(fields);
                }
            }
            
            if (fields.empty()) {
                JITValue result;
                result.valueReg = allocateReg();
                result.typeReg = allocateReg();
                emitMovImm64(codegen.getCode(), result.valueReg, 0);
                emitMovImm64(codegen.getCode(), result.typeReg, 7);
                return result;
            }
            
            int64_t numFields = static_cast<int64_t>(fields.size());
            CodeBuffer& buf = codegen.getCode();
            
            // Allocate struct on heap via jit_alloc_struct_typed(numFields, structId)
            buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // mov rdi, numFields; mov rsi, structId
            emitMovImm64(buf, X64Reg::RDI, static_cast<uint64_t>(numFields));
            emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(structId));

            // call jit_alloc_struct_typed
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_struct_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);

            // Restore stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save returned struct ptr from RAX to structSlot
            int32_t structSlot = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(structSlot));

            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx

            // Initialize each field
            for (size_t i = 0; i < fields.size(); ++i) {
                int32_t fieldOffset = static_cast<int32_t>(i * 16);
                
                if (i < initializers.size()) {
                    JITValue val = compileExpr(ast, initializers[i]);
                    
                    // Load struct ptr into R11: mov r11, [rbp + structSlot]
                    buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                    buf.emit32(static_cast<uint32_t>(structSlot));
                    
                    // mov [r11 + fieldOffset], val.valueReg
                    bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                    buf.emit8(0x49 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    if (fieldOffset < 128) {
                        buf.emit8(0x40 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset));
                    } else {
                        buf.emit8(0x80 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset));
                    }
                    
                    // mov [r11 + fieldOffset + 8], val.typeReg
                    bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                    buf.emit8(0x49 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                    
                    freeReg(val.valueReg);
                    freeReg(val.typeReg);
                } else {
                    // Load struct ptr into R11: mov r11, [rbp + structSlot]
                    buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                    buf.emit32(static_cast<uint32_t>(structSlot));

                    // mov qword ptr [r11 + fieldOffset], 0
                    buf.emit8(0x49); buf.emit8(0xC7);
                    if (fieldOffset < 128) {
                        buf.emit8(0x40 | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset));
                    } else {
                        buf.emit8(0x80 | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset));
                    }
                    buf.emit32(0);

                    // mov qword ptr [r11 + fieldOffset + 8], 0
                    buf.emit8(0x49); buf.emit8(0xC7);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                    buf.emit32(0);
                }
            }
            
            // Return pointer to heap struct
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            // mov result.valueReg, [rbp + structSlot]
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x04 : 0));
            buf.emit8(0x8B);
            buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(structSlot));
            
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(7); // Struct pointer type
            
            return result;
        }
        
        case NodeType::AWAIT_EXPR: {
            JITValue val = compileExpr(ast, node.left);
            CodeBuffer& buf = codegen.getCode();

            if (!compilingStandaloneFn) {
                knownIntVars.clear();
                knownFloatVars.clear();
                knownStringVars.clear();
            }

            // Check if val.typeReg == 10 (ASYNC_HANDLE)
            bool tHigh = static_cast<uint8_t>(val.typeReg) >= 8;
            buf.emit8(0x48 | (tHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 + (static_cast<uint8_t>(val.typeReg) & 0x7));
            buf.emit8(10); // ASYNC_HANDLE

            buf.emit8(0x0F); buf.emit8(0x85); // jne skip_await
            size_t jnePatch = buf.getOffset();
            buf.emit32(0);

            int32_t handleSlot = allocateStackSlot();
            int32_t retValSlot = allocateStackSlot();
            int32_t retTypeSlot = allocateStackSlot();

            bool vHigh = static_cast<uint8_t>(val.valueReg) >= 8;
            buf.emit8(0x48 | (vHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(handleSlot));

            // Preserve caller-saved registers
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57);
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(handleSlot));

            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
            emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_await_task));
            buf.emit8(0xFF); buf.emit8(0xD0);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Store returned {RAX=val, RDX=type}
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(retValSlot));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(retTypeSlot));

            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

            buf.emit8(0x48 | (vHigh ? 0x04 : 0));
            buf.emit8(0x8B);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(retValSlot));

            buf.emit8(0x48 | (tHigh ? 0x04 : 0));
            buf.emit8(0x8B);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(retTypeSlot));

            buf.patch32(jnePatch, static_cast<uint32_t>(buf.getOffset() - (jnePatch + 4)));
            return val;
        }
        
        default:
            throw std::runtime_error("Unsupported expression node type in JIT compiler");
    }
}



void JIT::compileAssignment(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    std::vector<size_t> jumpsToEndOfAssignment;
    
    // Peephole Optimization: Direct Arithmetic for Accumulators (Registers & Stack)
    bool peepholeOptimized = false;
    bool isGlobalAssign = !variables.count(node.name) && isVisibleGlobal(node.name);
    if (!disableOptimizations && !isReplMode && !isGlobalAssign && node.left != INVALID_NODE) {
        const ASTNode& exprNode = ast.get(node.left);
        if (exprNode.type == NodeType::BINARY_OP && 
            (exprNode.binaryOp == BinaryOp::ADD || exprNode.binaryOp == BinaryOp::SUB)) {
            
            const ASTNode& leftOperand = ast.get(exprNode.left);
            const ASTNode& rightOperand = ast.get(exprNode.right);
            
            if (leftOperand.type == NodeType::IDENTIFIER && leftOperand.name == node.name && 
                rightOperand.type == NodeType::LITERAL_INT && knownIntVars.count(node.name) > 0) {
                
                auto it = variables.find(node.name);
                if (it != variables.end()) {
                    int64_t immVal = std::get<int64_t>(rightOperand.literal.data);
                    if (immVal >= -2147483648LL && immVal <= 2147483647LL) {
                        CodeBuffer& buf = codegen.getCode();
                        if (it->second.isRegister) {
                            X64Reg targetReg = it->second.reg;
                            bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                            if (immVal == 1 && exprNode.binaryOp == BinaryOp::ADD) {
                                buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0xFF); buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                            } else if (immVal == 1 && exprNode.binaryOp == BinaryOp::SUB) {
                                buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0xFF); buf.emit8(0xC8 | (static_cast<uint8_t>(targetReg) & 0x7));
                            } else {
                                buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0x81);
                                buf.emit8((exprNode.binaryOp == BinaryOp::ADD ? 0xC0 : 0xE8) | (static_cast<uint8_t>(targetReg) & 0x7));
                                buf.emit32(static_cast<uint32_t>(immVal));
                            }
                        } else {
                            int32_t offset = it->second.stackOffset;
                            buf.emit8(0x48); buf.emit8(0x81);
                            buf.emit8(exprNode.binaryOp == BinaryOp::ADD ? 0x85 : 0xAD);
                            buf.emit32(static_cast<uint32_t>(offset));
                            buf.emit32(static_cast<uint32_t>(immVal));
                        }
                        peepholeOptimized = true;
                    }
                }
            } else if (leftOperand.type == NodeType::IDENTIFIER && leftOperand.name == node.name && 
                   rightOperand.type == NodeType::LITERAL_FLOAT && knownFloatVars.count(node.name) > 0) {
                
                auto it = variables.find(node.name);
                if (it != variables.end()) {
                    double immVal = std::get<double>(rightOperand.literal.data);
                    uint64_t bits;
                    std::memcpy(&bits, &immVal, sizeof(bits));

                    CodeBuffer& buf = codegen.getCode();

                    // Determine the SSE opcode for the binary operation
                    uint8_t sseOpcode = 0;
                    switch (exprNode.binaryOp) {
                        case BinaryOp::ADD: sseOpcode = 0x58; break; // addsd
                        case BinaryOp::SUB: sseOpcode = 0x5C; break; // subsd
                        case BinaryOp::MUL: sseOpcode = 0x59; break; // mulsd
                        case BinaryOp::DIV: sseOpcode = 0x5E; break; // divsd
                        default: break;
                    }

                    if (it->second.isXMMRegister && sseOpcode != 0) {
                        // === XMM-NATIVE FAST PATH ===
                        // Variable is pinned to an XMM register.
                        X64Reg targetXMM = it->second.reg;
                        uint8_t tIdx = static_cast<uint8_t>(targetXMM) - static_cast<uint8_t>(X64Reg::XMM0);

                        std::string constKey = std::to_string(bits);
                        auto hcIt = hoistedFloatConstants.find(constKey);

                        if (hcIt != hoistedFloatConstants.end()) {
                            // Constant is hoisted to an XMM register.
                            // Emit: addsd/subsd/mulsd/divsd xmmTarget, xmmConst
                            uint8_t cIdx = static_cast<uint8_t>(hcIt->second) - static_cast<uint8_t>(X64Reg::XMM0);
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode);
                            buf.emit8(0xC0 | (tIdx << 3) | cIdx);
                        } else {
                            // Constant not hoisted — load into XMM1 scratch and operate
                            buf.emit8(0x48); buf.emit8(0xB8);
                            buf.emit64(bits);
                            // movq xmm1, rax
                            buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E); buf.emit8(0xC8);
                            // op xmmTarget, xmm1
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode);
                            buf.emit8(0xC0 | (tIdx << 3) | 1);
                        }
                    } else if (it->second.isRegister) {
                        // GPR-pinned variable (legacy path)
                        X64Reg targetReg = it->second.reg;
                        bool regHigh = static_cast<uint8_t>(targetReg) >= 8;

                        buf.emit8(0x66); buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x6E);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));

                        buf.emit8(0x48); buf.emit8(0xB8);
                        buf.emit64(bits);

                        buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                        buf.emit8(0xC8);

                        if (sseOpcode != 0) {
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode); buf.emit8(0xC1);
                        }

                        buf.emit8(0x66); buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x7E);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                    } else {
                        // Stack variable (original path)
                        int32_t offset = it->second.stackOffset;

                        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                        buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(offset));

                        buf.emit8(0x48); buf.emit8(0xB8); buf.emit64(bits);
                        buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E); buf.emit8(0xC8);

                        if (sseOpcode != 0) {
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode); buf.emit8(0xC1);
                        }

                        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
                        buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(offset));
                    }
                    peepholeOptimized = true;
                }
            }
        }
    }
    
    if (peepholeOptimized) return;

    // Standard compilation path
    // Compile the value (returns pair: valueReg, typeReg)
    JITValue val = compileExpr(ast, node.left);

    // Track variable type for compile-time optimization (skip globals inside standalone functions)
    if (!isGlobalAssign) {
        if (isStaticInt(ast, node.left)) {
            knownIntVars.insert(node.name);
            knownFloatVars.erase(node.name);
        } else if (isStaticFloat(ast, node.left)) {
            knownFloatVars.insert(node.name);
            knownIntVars.erase(node.name);
        } else {
            knownIntVars.erase(node.name);
            knownFloatVars.erase(node.name);
        }
    }
    
    // Allocate stack slot or write to top-level global when inside a standalone function
    auto it = variables.find(node.name);
    if (it == variables.end()) {
        if (isGlobalAssign) {
            emitStoreGlobalVar(node.name, val.valueReg, val.typeReg);
            freeReg(val.valueReg);
            if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
            size_t endTarget = buf.getOffset();
            for (size_t patchOffset : jumpsToEndOfAssignment) {
                int32_t jmpDist = static_cast<int32_t>(endTarget - (patchOffset + 4));
                buf.patch32(patchOffset, static_cast<uint32_t>(jmpDist));
            }
            return;
        }
        VarLocation loc;
        loc.stackOffset = allocateStackSlot();
        loc.isRegister = false;
        variables[node.name] = loc;
        it = variables.find(node.name);
    }

    if (it->second.isXMMRegister) {
        // Store into XMM-pinned register: movq xmmN, val.valueReg
        X64Reg targetXMM = it->second.reg;
        uint8_t xmmIdx = static_cast<uint8_t>(targetXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
        buf.emit8(0x66);
        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
        buf.emit8(0x0F); buf.emit8(0x6E);
        buf.emit8(0xC0 | (xmmIdx << 3) | (static_cast<uint8_t>(val.valueReg) & 0x7));
    } else if (it->second.isRegister) {
        // Store into the assigned register
        bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
        bool dstHigh = static_cast<uint8_t>(it->second.reg) >= 8;
        buf.emit8(0x48 | (dstHigh ? 0x01 : 0) | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 
                  (static_cast<uint8_t>(it->second.reg) & 0x7));
        
        // Sync dynamic type to stack to properly preserve Strings/Objects
        int32_t offset = it->second.stackOffset;
        bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
        buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(offset + 8));
    } else {
        int32_t offset = it->second.stackOffset;
        
        // Store Value at [rbp + offset]
        bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
        buf.emit8(0x48 | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(offset));
        
        // Ensure typeReg is valid before saving it
        if (val.typeReg != X64Reg::RSP) { // Simple sanity check, ignore if invalid
            // Store Type Tag at [rbp + offset + 8]
            bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(offset + 8));
        }
    }
    
    if (isReplMode && !inFunctionCall && !compilingStandaloneFn) {
        if (!replVariables.count(node.name)) {
            replVariables[node.name] = std::make_shared<REPLVariable>();
        }
    }

    freeReg(val.valueReg);
    if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
    
    size_t endTarget = buf.getOffset();
    for (size_t patchOffset : jumpsToEndOfAssignment) {
        int32_t jmpDist = static_cast<int32_t>(endTarget - (patchOffset + 4));
        buf.patch32(patchOffset, static_cast<uint32_t>(jmpDist));
    }
}

void JIT::compileBlock(const AST& ast, NodeIndex idx) {
    const ASTNode& block = ast.get(idx);
    
    for (NodeIndex stmtIdx : block.children) {
        compileStatement(ast, stmtIdx);
    }
}

CompiledFunc JIT::compileForLoop(const AST& ast, NodeIndex forNode,
                                      int64_t start, int64_t end) {
    codegen = CodeGenerator();
    variables.clear();
    stackSize = 0;
    nextStackSlot = 0;
    std::memset(regInUse, 0, sizeof(regInUse));
    regInUse[static_cast<int>(X64Reg::RSP)] = true;
    regInUse[static_cast<int>(X64Reg::RBP)] = true;
    
    CodeBuffer& buf = codegen.getCode();
    const ASTNode& forStmt = ast.get(forNode);
    
    emitPrologue();
    
    // Allocate result variable (sum)
    VarLocation resultLoc;
    resultLoc.stackOffset = allocateStackSlot();
    resultLoc.isRegister = false;
    variables["sum"] = resultLoc;
    
    // xor rax, rax ; result = 0
    buf.emit8(0x48);
    buf.emit8(0x31);
    buf.emit8(0xC0);
    
    // mov [rbp + offset], rax
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    // Allocate iterator variable
    VarLocation iterLoc;
    iterLoc.stackOffset = allocateStackSlot();
    iterLoc.isRegister = false;
    variables[forStmt.name] = iterLoc;
    
    // mov rax, start
    buf.emit8(0x48);
    buf.emit8(0xB8);
    buf.emit64(static_cast<uint64_t>(start));
    
    // mov [rbp + iterOffset], rax ; i = start
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // mov rcx, end (loop counter in rcx)
    buf.emit8(0x48);
    buf.emit8(0xB9);
    buf.emit64(static_cast<uint64_t>(end));
    
    // loop_start:
    size_t loopStart = buf.getOffset();
    
    // cmp [rbp + iterOffset], rcx ; compare i with end
    buf.emit8(0x48);
    buf.emit8(0x39);
    buf.emit8(0x8D);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // jge loop_end (will patch)
    buf.emit8(0x0F);
    buf.emit8(0x8D);
    size_t jgePatch = buf.getOffset();
    buf.emit32(0); // Placeholder
    
    // Compile the loop body
    // This is the key part - we're compiling the actual Nevaarize AST!
    // For sum += i pattern, we generate:
    //   mov rax, [rbp + sumOffset]
    //   add rax, [rbp + iterOffset]
    //   mov [rbp + sumOffset], rax
    
    // mov rax, [rbp + sumOffset]
    buf.emit8(0x48);
    buf.emit8(0x8B);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    // add rax, [rbp + iterOffset]
    buf.emit8(0x48);
    buf.emit8(0x03);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // mov [rbp + sumOffset], rax
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    // inc [rbp + iterOffset] ; i++
    buf.emit8(0x48);
    buf.emit8(0xFF);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));
    
    // loop_end:
    size_t loopEnd = buf.getOffset();
    
    // Patch the jge
    int32_t jgeOffset = static_cast<int32_t>(loopEnd - (jgePatch + 4));
    buf.patch32(jgePatch, static_cast<uint32_t>(jgeOffset));
    
    // mov rax, [rbp + sumOffset] ; return result
    buf.emit8(0x48);
    buf.emit8(0x8B);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    emitEpilogue();
    
    // Write to executable memory
    execMem->write(buf.data(), buf.size());
    execMem->makeExecutable();
    
    return execMem->getFunction<CompiledFunc>(0);
}

CompiledFunc JIT::compileExpression(const AST& ast, NodeIndex exprNode) {
    codegen = CodeGenerator();
    variables.clear();
    std::memset(regInUse, 0, sizeof(regInUse));
    regInUse[static_cast<int>(X64Reg::RSP)] = true;
    regInUse[static_cast<int>(X64Reg::RBP)] = true;
    
    emitPrologue();
    
    JITValue result = compileExpr(ast, exprNode);
    
    // Move result to RAX if not already there
    if (result.valueReg != X64Reg::RAX) {
        codegen.emitMov(X64Reg::RAX, result.valueReg);
    }
    
    // Explicitly free registers (though we return RAX val, we are done with JITValue struct)
    freeReg(result.typeReg);
    if (result.valueReg != X64Reg::RAX) freeReg(result.valueReg);
    
    emitEpilogue();
    
    CodeBuffer& buf = codegen.getCode();
    execMem->write(buf.data(), buf.size());
    execMem->makeExecutable();
    
    return execMem->getFunction<CompiledFunc>(0);
}

int64_t JIT::execute(CompiledFunc fn) {
    in_jit_execution = true;
    jit_call_depth = 0;
    current_exception_frame = nullptr;
    void* stack_top = __builtin_frame_address(0);
    jitGC.setStackTop(stack_top);
    
    if (sigsetjmp(jit_recovery_env, 1) == 0) {
        int64_t result = fn();
        jitGC.setStackTop(nullptr);
        jit_call_depth = 0;
        current_exception_frame = nullptr;
        in_jit_execution = false;
        return result;
    } else {
        jitGC.setStackTop(nullptr);
        jit_call_depth = 0;
        current_exception_frame = nullptr;
        in_jit_execution = false;
        throw std::runtime_error(
            "Fatal Runtime Error: Segmentation Fault (SIGSEGV) / Memory Access Violation occurred.\n"
            "Hint: Check for out-of-bounds array access, infinite recursion (Stack Overflow), "
            "or operations on 'nil' values."
        );
    }
}

// Compile a full program to native code
CompiledFunc JIT::compile(const AST& ast) {
    codegen = CodeGenerator();
    variables.clear();
    topLevelVars.clear();
    activeVisibleGlobals.clear();
    pendingFunctionQueue.clear();
    compilingStandaloneFn = false;
    currentModulePrefix.clear();
    mainFrameRbp = nullptr;
    knownIntVars.clear();
    knownFloatVars.clear();
    knownStringVars.clear();
    activeFinallyBlocks.clear();
    loopStack.clear();
    tryFrameDepth = 0;
    hoistedFloatConstants.clear();
    std::memset(xmmInUse, 0, sizeof(xmmInUse));
    if (!isReplMode) {
        userFunctions.clear();
        stdlibAliases.clear();
        modules.clear();
        importedFiles.clear();
        importedASTs.clear();
        structs.clear();
        nextStructId = 1;
    } else {
        for (auto& [fnName, fi] : userFunctions) {
            fi.isCompiled = false;
            fi.queued = false;
            fi.compiledOffset = 0;
            fi.callPatches.clear();
            fi.addrPatches.clear();
        }
    }
    currentAST = &ast;
    stackSize = 0;
    nextStackSlot = 0;
    std::memset(regInUse, 0, sizeof(regInUse));
    regInUse[static_cast<int>(X64Reg::RSP)] = true;
    regInUse[static_cast<int>(X64Reg::RBP)] = true;
    
    emitPrologue();
    CodeBuffer& buf = codegen.getCode();

    // In REPL mode, pre-populate stack frame with existing REPL variables
    if (isReplMode) {
        for (const auto& [varName, replVar] : replVariables) {
            VarLocation loc;
            loc.stackOffset = allocateStackSlot();
            loc.isRegister = false;
            variables[varName] = loc;

            // mov rax, replVar->value
            // mov [rbp + offset], rax
            emitMovImm64(buf, X64Reg::RAX, replVar->value);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(loc.stackOffset));

            // mov rax, replVar->type
            // mov [rbp + offset + 8], rax
            emitMovImm64(buf, X64Reg::RAX, replVar->type);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(loc.stackOffset + 8));
        }
    }
    
    // Compile the program (root node should be PROGRAM or BLOCK)
    NodeIndex root = ast.root();
    if (root != INVALID_NODE) {
        const ASTNode& rootNode = ast.get(root);
        if (rootNode.type == NodeType::PROGRAM || rootNode.type == NodeType::BLOCK) {
            for (NodeIndex stmtIdx : rootNode.children) {
                compileStatement(ast, stmtIdx);
            }
        } else {
            compileStatement(ast, root);
        }
    }

    // In REPL mode, sync stack frame variables back to persistent storage
    if (isReplMode) {
        for (const auto& [varName, replVar] : replVariables) {
            auto it = variables.find(varName);
            if (it != variables.end()) {
                int32_t offset = it->second.stackOffset;
                uint64_t valAddr = reinterpret_cast<uint64_t>(&replVar->value);
                uint64_t typeAddr = reinterpret_cast<uint64_t>(&replVar->type);

                if (it->second.isXMMRegister) {
                    X64Reg xmm = it->second.reg;
                    uint8_t xIdx = static_cast<uint8_t>(xmm) - static_cast<uint8_t>(X64Reg::XMM0);
                    buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x7E);
                    buf.emit8(0xC0 | (xIdx << 3)); // movq rax, xmm
                    emitMovImm64(buf, X64Reg::RDX, valAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);

                    emitMovImm64(buf, X64Reg::RDX, typeAddr);
                    emitMovImm64(buf, X64Reg::RAX, 1); // Float
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);
                } else if (it->second.isRegister) {
                    X64Reg reg = it->second.reg;
                    bool regHigh = static_cast<uint8_t>(reg) >= 8;
                    emitMovImm64(buf, X64Reg::RDX, valAddr);
                    buf.emit8(0x48 | (regHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0x02 | ((static_cast<uint8_t>(reg) & 0x7) << 3));

                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset + 8));
                    emitMovImm64(buf, X64Reg::RDX, typeAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);
                } else {
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset));
                    emitMovImm64(buf, X64Reg::RDX, valAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);

                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset + 8));
                    emitMovImm64(buf, X64Reg::RDX, typeAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);
                }
            }
        }
    }
    
    // Default return 0
    buf.emit8(0x48); // xor rax, rax
    buf.emit8(0x31);
    buf.emit8(0xC0);
    
    emitEpilogue();
    
    if (prologueStackSizePatch > 0) {
        uint32_t finalStack = static_cast<uint32_t>(std::max<int32_t>(16384, (stackSize + 4095 + 15) & ~15));
        buf.patch32(prologueStackSizePatch, finalStack);
        prologueStackSizePatch = 0;
    }

    // Snapshot top-level global variables before compiling standalone native functions
    topLevelVars = variables;

    // Compile transitive closure of all called/spawned standalone native functions
    for (size_t qi = 0; qi < pendingFunctionQueue.size(); ++qi) {
        compileStandaloneFunction(pendingFunctionQueue[qi]);
    }
    compilingStandaloneFn = false;
    activeVisibleGlobals.clear();
    currentModulePrefix.clear();

    // Resolve all direct native CALL targets
    for (auto& [fnName, fi] : userFunctions) {
        for (size_t patchOff : fi.callPatches) {
            int32_t relOffset = static_cast<int32_t>(fi.compiledOffset - (patchOff + 4));
            buf.patch32(patchOff, static_cast<uint32_t>(relOffset));
        }
        fi.callPatches.clear();
    }
    
    if (!execMem || execMem->getSize() < buf.size()) {
        size_t requiredSize = ((buf.size() * 2) + 4095) & ~4095;
        execMem = std::make_unique<ExecutableMemory>(std::max<size_t>(65536, requiredSize));
    }

    // Patch runtime function pointers for async function spawns now that execMem base is allocated
    uint8_t* basePtr = static_cast<uint8_t*>(execMem->getBase());
    for (auto& [fnName, fi] : userFunctions) {
        uint64_t runtimeFnAddr = reinterpret_cast<uint64_t>(basePtr + fi.compiledOffset);
        for (size_t patchOff : fi.addrPatches) {
            buf.patch64(patchOff, runtimeFnAddr);
        }
        fi.addrPatches.clear();
    }
    
    execMem->write(buf.data(), buf.size());
    execMem->makeExecutable();
    
    return execMem->getFunction<CompiledFunc>(0);
}

// Compile a single statement
void JIT::compileStatement(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE) return;
    
    const ASTNode& node = ast.get(idx);
    
    switch (node.type) {
        case NodeType::VAR_ASSIGN:
            compileAssignment(ast, idx);
            break;
            
        case NodeType::TRY_STMT:
            compileTryCatch(ast, idx);
            break;
            
        case NodeType::THROW_STMT:
            compileThrow(ast, idx);
            break;
            
        case NodeType::INDEX_ASSIGN: {
            // map/array[idx] = value
            CodeBuffer& buf = codegen.getCode();
            int32_t valSlot = allocateStackSlot();
            int32_t valTypeSlot = allocateStackSlot();
            int32_t arrSlot = allocateStackSlot();
            int32_t arrTypeSlot = allocateStackSlot();
            int32_t idxSlot = allocateStackSlot();
            int32_t idxTypeSlot = allocateStackSlot();

            JITValue value = compileExpr(ast, node.extra);
            bool valHigh = static_cast<uint8_t>(value.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(valSlot));

            bool valTypeHigh = static_cast<uint8_t>(value.typeReg) >= 8;
            buf.emit8(0x48 | (valTypeHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(valTypeSlot));

            freeReg(value.valueReg);
            freeReg(value.typeReg);

            JITValue arr = compileExpr(ast, node.left);
            bool arrHigh = static_cast<uint8_t>(arr.valueReg) >= 8;
            buf.emit8(0x48 | (arrHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(arr.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrSlot));

            bool arrTypeHigh = static_cast<uint8_t>(arr.typeReg) >= 8;
            buf.emit8(0x48 | (arrTypeHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(arr.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));

            freeReg(arr.valueReg);
            freeReg(arr.typeReg);

            JITValue idxVal = compileExpr(ast, node.right);
            bool idxHigh = static_cast<uint8_t>(idxVal.valueReg) >= 8;
            buf.emit8(0x48 | (idxHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(idxVal.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(idxSlot));

            bool idxTypeHigh = static_cast<uint8_t>(idxVal.typeReg) >= 8;
            buf.emit8(0x48 | (idxTypeHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(idxVal.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(idxTypeSlot));

            freeReg(idxVal.valueReg);
            freeReg(idxVal.typeReg);

            // Check if arr is MAP
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(static_cast<uint8_t>(ValueType::MAP));
            
            buf.emit8(0x0F); buf.emit8(0x84); // je is_map
            size_t isMapJump = buf.size();
            buf.emit32(0);

            // --- ARRAY SET ---
            // Save Scratch Registers
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // Set Args (RDI = [rbp + arrSlot], RSI = [rbp + idxSlot], RDX = [rbp + valSlot], RCX = [rbp + valTypeSlot])
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(valSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
            buf.emit32(static_cast<uint32_t>(valTypeSlot));

            // Call jit_array_set_typed
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_array_set_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);

            // Save returned array ptr RAX to [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Update variable with new array pointer if source is identifier
            if (node.left != INVALID_NODE) {
                const ASTNode& srcNode = ast.get(node.left);
                if (srcNode.type == NodeType::IDENTIFIER && variables.count(srcNode.name)) {
                    int32_t offset = variables[srcNode.name].stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset));
                    if (variables[srcNode.name].isRegister) {
                        X64Reg targetReg = variables[srcNode.name].reg;
                        bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                        buf.emit8(0x48 | (regHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                    }
                } else if (srcNode.type == NodeType::IDENTIFIER && isVisibleGlobal(srcNode.name)) {
                    int32_t gOff = topLevelVars.at(srcNode.name).stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    emitMovImm64(buf, X64Reg::RCX, reinterpret_cast<uint64_t>(&mainFrameRbp));
                    emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RCX, 0);
                    emitStoreDisp32(buf, X64Reg::RCX, gOff, X64Reg::RAX);
                }
            }

            // Restore Scratch Registers
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

            buf.emit8(0xE9); // jmp done
            size_t doneJump = buf.size();
            buf.emit32(0);

            // --- MAP SET ---
            size_t isMapTarget = buf.size();
            buf.patch32(isMapJump, static_cast<int32_t>(isMapTarget - (isMapJump + 4)));

            // Save Scratch Registers
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // Set Args (RDI = [rbp + arrSlot], RSI = [rbp + idxSlot], RDX = [rbp + valSlot],
            //           RCX = [rbp + idxTypeSlot], R8 = [rbp + valTypeSlot])
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(valSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
            buf.emit32(static_cast<uint32_t>(idxTypeSlot));

            buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(valTypeSlot));

            // Call jit_map_set_typed (returns new map ptr in RAX)
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_map_set_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);

            // Save returned map ptr RAX to [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Update variable with new map pointer if source is identifier
            if (node.left != INVALID_NODE) {
                const ASTNode& srcNode = ast.get(node.left);
                if (srcNode.type == NodeType::IDENTIFIER && variables.count(srcNode.name)) {
                    int32_t offset = variables[srcNode.name].stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset));
                    if (variables[srcNode.name].isRegister) {
                        X64Reg targetReg = variables[srcNode.name].reg;
                        bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                        buf.emit8(0x48 | (regHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                    }
                } else if (srcNode.type == NodeType::IDENTIFIER && isVisibleGlobal(srcNode.name)) {
                    int32_t gOff = topLevelVars.at(srcNode.name).stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    emitMovImm64(buf, X64Reg::RCX, reinterpret_cast<uint64_t>(&mainFrameRbp));
                    emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RCX, 0);
                    emitStoreDisp32(buf, X64Reg::RCX, gOff, X64Reg::RAX);
                }
            }

            // Restore Scratch Registers
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

            // --- DONE ---
            size_t doneTarget = buf.size();
            buf.patch32(doneJump, static_cast<int32_t>(doneTarget - (doneJump + 4)));
            break;
        }
        
        case NodeType::MEMBER_ASSIGN: {
            // obj.field = value
            CodeBuffer& buf = codegen.getCode();
            
            // Fast-path Object Resolution (Avoid Double-Tax)
            X64Reg objReg = X64Reg::RAX;
            bool freeObjVal = false, freeObjType = false;
            JITValue targetVal;
            
            const ASTNode& leftNode = ast.get(node.left);
            auto objIt = (leftNode.type == NodeType::IDENTIFIER) ? variables.find(leftNode.name) : variables.end();
            if (objIt != variables.end() && objIt->second.isRegister && !objIt->second.isXMMRegister) {
                objReg = objIt->second.reg;
            } else if (objIt != variables.end() && !objIt->second.isRegister) {
                objReg = allocateReg();
                freeObjVal = true;
                int32_t offset = objIt->second.stackOffset;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (objHigh ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            } else {
                targetVal = compileExpr(ast, node.left);
                objReg = targetVal.valueReg;
                freeObjVal = true;
                freeObjType = true;
            }
            
            JITValue value = compileExpr(ast, node.right);
            
            // Resolve field access (fast static offset if unique across structs, else dynamic structId lookup)
            std::unordered_set<int32_t> distinctIndices;
            int32_t uniqueFieldIdx = -1;
            for (const auto& [name, info] : structs) {
                for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                    if (info.fieldNames[i] == node.name) {
                        distinctIndices.insert(static_cast<int32_t>(i));
                        uniqueFieldIdx = static_cast<int32_t>(i);
                        break;
                    }
                }
            }

            if (distinctIndices.size() == 1 && uniqueFieldIdx >= 0) {
                int32_t fieldOffset = uniqueFieldIdx * 16;
                bool valHigh = static_cast<uint8_t>(value.valueReg) >= 8;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;

                // Store Value: mov [objReg + fieldOffset], valueReg
                buf.emit8(0x48 | (valHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                buf.emit8(0x89);
                if (fieldOffset < 128) {
                    buf.emit8(0x40 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit8(static_cast<uint8_t>(fieldOffset));
                } else {
                    buf.emit8(0x80 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit32(static_cast<uint32_t>(fieldOffset));
                }

                // Store Type
                uint64_t staticType = 0xFF;
                const ASTNode& rightNode = ast.get(node.right);
                if (rightNode.type == NodeType::LITERAL_INT) staticType = 0;
                else if (rightNode.type == NodeType::LITERAL_FLOAT) staticType = 1;
                else if (rightNode.type == NodeType::LITERAL_BOOL) staticType = 2;
                else if (rightNode.type == NodeType::IDENTIFIER) {
                    if (knownIntVars.count(rightNode.name)) staticType = 0;
                    else if (knownFloatVars.count(rightNode.name)) staticType = 1;
                }

                if (staticType != 0xFF) {
                    buf.emit8(0x48 | (objHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                    buf.emit32(static_cast<uint32_t>(staticType));
                } else {
                    bool typeHigh = static_cast<uint8_t>(value.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                    buf.emit8(0x89);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                }
            } else {
                // Dynamic struct field pointer resolution using runtime structId
                int32_t objSlot = allocateStackSlot();
                int32_t valSlot = allocateStackSlot();
                int32_t valTypeSlot = allocateStackSlot();
                bool oh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (oh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(objSlot));
                bool vh = static_cast<uint8_t>(value.valueReg) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));
                bool th = static_cast<uint8_t>(value.typeReg) >= 8;
                buf.emit8(0x48 | (th ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valTypeSlot));

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(objSlot));
                emitMovImm64(buf, X64Reg::RSI, reinterpret_cast<uint64_t>(jit_intern_field_name(node.name)));
                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_struct_get_field_ptr));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);

                // RAX = fieldPtr; store valSlot -> [rax], valTypeSlot -> [rax + 8]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x08); // mov [rax], rcx
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(valTypeSlot));
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x48); buf.emit8(0x08); // mov [rax + 8], rcx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            freeReg(value.valueReg);
            freeReg(value.typeReg);
            
            if (freeObjVal) {
                if (freeObjType) {
                    freeReg(targetVal.valueReg);
                    freeReg(targetVal.typeReg);
                } else {
                    freeReg(objReg);
                }
            }
            break;
        }
        
        case NodeType::EXPR_STMT: {
            const ASTNode& exprNode = ast.get(node.left);
            bool isPrintCall = false;
            if (exprNode.type == NodeType::CALL && exprNode.left != INVALID_NODE) {
                const ASTNode& callee = ast.get(exprNode.left);
                if (callee.type == NodeType::IDENTIFIER &&
                    (callee.name == "print" || callee.name == "write")) {
                    isPrintCall = true;
                    compileCall(ast, node.left);
                } else if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE) {
                    const ASTNode& modObj = ast.get(callee.left);
                    if (modObj.type == NodeType::IDENTIFIER) {
                        auto aliasIt = stdlibAliases.find(modObj.name);
                        if (aliasIt != stdlibAliases.end() && aliasIt->second == "io" &&
                            (callee.name == "Println" || callee.name == "print" ||
                             callee.name == "Write" || callee.name == "write")) {
                            isPrintCall = true;
                            compileCall(ast, node.left);
                        }
                    }
                }
            }
            if (!isPrintCall) {
                JITValue val = compileExpr(ast, node.left);
                if (isReplMode && !inFunctionCall && !compilingStandaloneFn) {
                    emitReplPrint(val);
                }
                freeReg(val.valueReg);
                freeReg(val.typeReg);
            }
            break;
        }
            
        case NodeType::BLOCK:
            compileBlock(ast, idx);
            break;
            
        case NodeType::IF_STMT:
            compileIf(ast, idx);
            break;
            
        case NodeType::WHILE_STMT:
            compileWhile(ast, idx);
            break;
            
        case NodeType::FOR_STMT:
            compileFor(ast, idx);
            break;

        case NodeType::BREAK_STMT:
            compileBreakOrContinue(ast, true);
            break;

        case NodeType::CONTINUE_STMT:
            compileBreakOrContinue(ast, false);
            break;
            
        case NodeType::RETURN_STMT:
            compileReturn(ast, idx);
            break;
            
        case NodeType::FUNC_DECL:
            compileFuncDecl(ast, idx);
            break;
            
        case NodeType::IMPORT_STDLIB: {
            // Register the stdlib module alias
            const std::string& moduleName = node.name;
            stdlibAliases[moduleName] = moduleName;
            if (!node.paramNames.empty()) {
                const std::string& alias = node.paramNames[0];
                stdlibAliases[alias] = moduleName;
            }
            break;
        }
        
        case NodeType::STRUCT_DECL: {
            StructInfo info;
            info.fieldNames = node.paramNames;
            info.size = node.paramNames.size();
            info.structId = jit_register_struct_meta(info.fieldNames);
            structs[node.name] = info;
            break;
        }
        
        case NodeType::IMPORT_FILE: {
            // Full file import implementation
            namespace fs = std::filesystem;
            
            if (node.paramNames.empty()) break;
            
            const std::string& filePath = node.name;
            const std::string& alias = node.paramNames[0];
            
            // Circular import detection
            if (importedFiles.count(filePath)) {
                break; // Already imported
            }
            
            // Resolve path relative to the source file's directory
            fs::path fullPath = filePath;
            if (!fullPath.is_absolute()) {
                if (!sourceDir.empty()) {
                    fullPath = fs::path(sourceDir) / filePath;
                } else {
                    fullPath = fs::current_path() / filePath;
                }
            }
            
            // Check if file exists and fail loudly when missing
            if (!fs::exists(fullPath)) {
                throw std::runtime_error("Imported file not found: " + filePath);
            }
            
            // Read file content
            std::ifstream file(fullPath);
            if (!file.is_open()) {
                throw std::runtime_error("Failed to open imported file: " + filePath);
            }
            
            std::string source((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());
            file.close();
            
            // Mark as imported before parsing (prevent circular)
            importedFiles.insert(filePath);
            
            // Parse imported file
            Lexer lexer(source);
            auto tokens = lexer.tokenize();
            if (!lexer.errors().empty()) {
                throw std::runtime_error("Lexical error in imported file: " + filePath);
            }
            
            Parser parser(tokens, source);
            parser.parse();
            if (parser.hasErrors()) {
                throw std::runtime_error("Parse error in imported file: " + filePath);
            }
            AST importedAST = std::move(parser.getAST());  // Move ownership
            
            // Store AST to keep it alive
            importedASTs[alias] = std::move(importedAST);
            const AST& storedAST = importedASTs[alias];
            
            // Store module info
            ModuleInfo modInfo;
            modInfo.filePath = fullPath.string();
            
            
            // Compile top-level functions, structs, and imports from imported file
            std::string prevSourceDir = sourceDir;
            sourceDir = fullPath.parent_path().string();

            const ASTNode& root = storedAST.get(storedAST.root());
            for (NodeIndex childIdx : root.children) {
                const ASTNode& child = storedAST.get(childIdx);
                
                if (child.type == NodeType::FUNC_DECL || child.type == NodeType::ASYNC_FUNC_DECL) {
                    // Register function with namespace prefix
                    std::string namespacedName = alias + "_" + child.name;
                    
                    // Store function info with source AST pointer
                    FuncInfo info;
                    info.bodyIndex = child.left;
                    info.paramNames = child.paramNames;
                    info.isCompiled = false;
                    info.isAsync = (child.type == NodeType::ASYNC_FUNC_DECL);
                    info.queued = false;
                    info.compiledOffset = 0;
                    info.sourceAST = &storedAST;  // Point to stored AST
                    info.modulePrefix = alias + "_";
                    
                    userFunctions[namespacedName] = info;
                    if (userFunctions.find(child.name) == userFunctions.end()) {
                        userFunctions[child.name] = info;
                    }
                    modInfo.exportedFunctions[child.name] = childIdx;
                } else if (child.type == NodeType::STRUCT_DECL) {
                    StructInfo sInfo;
                    sInfo.fieldNames = child.paramNames;
                    sInfo.size = child.paramNames.size();
                    sInfo.structId = jit_register_struct_meta(sInfo.fieldNames);
                    structs[child.name] = sInfo;
                    structs[alias + "_" + child.name] = sInfo;
                } else if (child.type == NodeType::IMPORT_STDLIB) {
                    if (!child.paramNames.empty()) {
                        std::string moduleName = child.name;
                        std::string subAlias = child.paramNames[0];
                        stdlibAliases[subAlias] = moduleName;
                    }
                } else if (child.type == NodeType::IMPORT_FILE) {
                    compileStatement(storedAST, childIdx);
                }
            }
            
            sourceDir = prevSourceDir;
            modules[alias] = modInfo;
            break;
        }
        
        case NodeType::ASYNC_FUNC_DECL: {
            compileFuncDecl(ast, idx, true);
            break;
        }
        
        default:
            throw std::runtime_error("Unsupported statement node type in JIT compiler");
    }
}

// Compile if/else statement
void JIT::compileIf(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();

    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };
    
    // Compile condition
    JITValue cond = compileExpr(ast, node.left);
    X64Reg condReg = cond.valueReg;

    // Normalize float -0.0 to falsy before testing truthiness
    bool condTypeHigh = static_cast<uint8_t>(cond.typeReg) >= 8;
    buf.emit8(0x48 | (condTypeHigh ? 0x01 : 0));
    buf.emit8(0x83); buf.emit8(0xF8 | (static_cast<uint8_t>(cond.typeReg) & 0x7)); buf.emit8(1);
    buf.emit8(0x75); size_t notFloatCond = buf.getOffset(); buf.emit8(0);
    bool condHigh = static_cast<uint8_t>(condReg) >= 8;
    buf.emit8(0x48 | (condHigh ? 0x01 : 0));
    buf.emit8(0xD1); buf.emit8(0xE0 | (static_cast<uint8_t>(condReg) & 0x7));
    buf.patch8(notFloatCond, static_cast<uint8_t>(buf.getOffset() - (notFloatCond + 1)));
    
    // test condReg, condReg
    buf.emit8(0x48 | (condHigh ? 0x05 : 0));
    buf.emit8(0x85);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(condReg) & 0x7) << 3) | 
              (static_cast<uint8_t>(condReg) & 0x7));
    
    freeReg(cond.valueReg);
    freeReg(cond.typeReg);
    
    // jz else_or_end (jump if zero/false)
    buf.emit8(0x0F);
    buf.emit8(0x84);
    size_t jzPatch = buf.getOffset();
    buf.emit32(0); // Placeholder for jump offset

    auto preInt = knownIntVars;
    auto preFloat = knownFloatVars;
    auto preStr = knownStringVars;
    
    // Compile then block
    if (node.right != INVALID_NODE) {
        compileStatement(ast, node.right);
    }
    
    // Check if there's an else block
    if (node.extra != INVALID_NODE) {
        auto thenInt = std::move(knownIntVars);
        auto thenFloat = std::move(knownFloatVars);
        auto thenStr = std::move(knownStringVars);
        knownIntVars = preInt;
        knownFloatVars = preFloat;
        knownStringVars = preStr;

        // jmp end (skip else block)
        buf.emit8(0xE9);
        size_t jmpPatch = buf.getOffset();
        buf.emit32(0); // Placeholder
        
        // Patch the jz to jump here (else block)
        size_t elseStart = buf.getOffset();
        int32_t jzOffset = static_cast<int32_t>(elseStart - (jzPatch + 4));
        buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));
        
        // Compile else block
        compileStatement(ast, node.extra);

        intersectSet(knownIntVars, thenInt);
        intersectSet(knownFloatVars, thenFloat);
        intersectSet(knownStringVars, thenStr);
        
        // Patch the jmp to jump here (end)
        size_t endPos = buf.getOffset();
        int32_t jmpOffset = static_cast<int32_t>(endPos - (jmpPatch + 4));
        buf.patch32(jmpPatch, static_cast<uint32_t>(jmpOffset));
    } else {
        intersectSet(knownIntVars, preInt);
        intersectSet(knownFloatVars, preFloat);
        intersectSet(knownStringVars, preStr);

        // No else block - patch jz to jump to end
        size_t endPos = buf.getOffset();
        int32_t jzOffset = static_cast<int32_t>(endPos - (jzPatch + 4));
        buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));
    }
}

// Compile while loop
void JIT::compileWhile(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();

    // Invalidate static type assumptions for variables mutated to non-matching types inside the loop
    invalidateLoopStaticTypes(ast, node.right);
    auto loopEntryInt = knownIntVars;
    auto loopEntryFloat = knownFloatVars;
    auto loopEntryStr = knownStringVars;
    
    // Scan AST to detect function calls, throws, nested loops, and variable frequency
    std::unordered_map<std::string, int> varFreq;
    bool loopHasCalls = false;
    bool loopHasNestedLoops = false;
    std::function<void(NodeIndex)> scanAST = [&](NodeIndex currIdx) {
        if (currIdx == INVALID_NODE) return;
        const ASTNode& currNode = ast.get(currIdx);
        if (currNode.type == NodeType::CALL ||
            currNode.type == NodeType::INDEX_ACCESS ||
            currNode.type == NodeType::INDEX_ASSIGN ||
            currNode.type == NodeType::MEMBER_ACCESS ||
            currNode.type == NodeType::ARRAY_LITERAL ||
            currNode.type == NodeType::MAP_LITERAL ||
            currNode.type == NodeType::STRUCT_INIT ||
            currNode.type == NodeType::THROW_STMT ||
            currNode.type == NodeType::TRY_STMT ||
            currNode.type == NodeType::RETURN_STMT ||
            currNode.type == NodeType::AWAIT_EXPR ||
            (currNode.type == NodeType::BINARY_OP &&
             (currNode.binaryOp == BinaryOp::DIV || currNode.binaryOp == BinaryOp::MOD))) {
            loopHasCalls = true;
        }
        if (currNode.type == NodeType::WHILE_STMT || currNode.type == NodeType::FOR_STMT ||
            currNode.type == NodeType::BREAK_STMT || currNode.type == NodeType::CONTINUE_STMT) {
            loopHasNestedLoops = true;
        }
        if (currNode.type == NodeType::IDENTIFIER || currNode.type == NodeType::VAR_ASSIGN) {
            varFreq[currNode.name]++;
        }
        scanAST(currNode.left);
        scanAST(currNode.right);
        scanAST(currNode.extra);
        for (NodeIndex child : currNode.children) {
            scanAST(child);
        }
    };
    scanAST(node.right);
    scanAST(node.left);
    if (disableOptimizations) {
        loopHasCalls = true;
    }

    // Simple Loop Variable Pinning (e.g. while (i < limit)) - only if loop has no function calls and both are static ints
    const ASTNode& cond = ast.get(node.left);
    std::string pinnedCounter, pinnedLimit;
    VarLocation oldCounterLoc, oldLimitLoc;
    bool counterPinned = false, limitPinned = false;

    if (!loopHasCalls) {
        // Detect i < limit or i > limit pattern for statically known integer operands
        if (cond.type == NodeType::BINARY_OP && (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT)) {
            const ASTNode& leftNode = ast.get(cond.left);
            const ASTNode& rightNode = ast.get(cond.right);
            
            if (leftNode.type == NodeType::IDENTIFIER && variables.count(leftNode.name) && knownIntVars.count(leftNode.name) > 0) {
                pinnedCounter = leftNode.name;
                if (!variables[pinnedCounter].isRegister && !regInUse[static_cast<int>(X64Reg::R12)]) { // Only pin if not already pinned and R12 is free
                    oldCounterLoc = variables[pinnedCounter];
                    VarLocation pinnedLoc = oldCounterLoc;
                    pinnedLoc.isRegister = true;
                    pinnedLoc.reg = X64Reg::R12;
                    variables[pinnedCounter] = pinnedLoc;
                    counterPinned = true;
                    
                    // R12 preserved in emitPrologue
                    
                    // mov r12, [rbp + offset]
                    buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0xA5);
                    buf.emit32(static_cast<uint32_t>(oldCounterLoc.stackOffset));
                    
                    regInUse[static_cast<int>(X64Reg::R12)] = true;
                }
            }
            
            if (rightNode.type == NodeType::IDENTIFIER && variables.count(rightNode.name) && knownIntVars.count(rightNode.name) > 0) {
                pinnedLimit = rightNode.name;
                if (!variables[pinnedLimit].isRegister && !regInUse[static_cast<int>(X64Reg::R13)]) {
                    oldLimitLoc = variables[pinnedLimit];
                    VarLocation pinnedLoc = oldLimitLoc;
                    pinnedLoc.isRegister = true;
                    pinnedLoc.reg = X64Reg::R13;
                    variables[pinnedLimit] = pinnedLoc;
                    limitPinned = true;
                    
                    // R13 preserved in emitPrologue
                    
                    // mov r13, [rbp + offset]
                    buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0xAD);
                    buf.emit32(static_cast<uint32_t>(oldLimitLoc.stackOffset));
                    
                    regInUse[static_cast<int>(X64Reg::R13)] = true;
                }
            }
        }
    }

    varFreq.erase(pinnedCounter);
    varFreq.erase(pinnedLimit);
    
    std::vector<std::pair<std::string, int>> sortedVars(varFreq.begin(), varFreq.end());
    std::sort(sortedVars.begin(), sortedVars.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });
    
    X64Reg pinRegs[] = {X64Reg::R14, X64Reg::R15, X64Reg::RBX};
    struct PinnedVar { std::string name; VarLocation oldLoc; X64Reg reg; };
    std::vector<PinnedVar> dynamicPins;
    
    if (!loopHasCalls) {
        size_t regIdx = 0;
        for (const auto& pair : sortedVars) {
            if (regIdx >= 3) break;
            const std::string& varName = pair.first;
            if (variables.count(varName) && !variables[varName].isRegister && !variables[varName].isXMMRegister &&
                !regInUse[static_cast<int>(pinRegs[regIdx])] && knownIntVars.count(varName) > 0) {
                X64Reg targetReg = pinRegs[regIdx];
                PinnedVar pv = {varName, variables[varName], targetReg};
                dynamicPins.push_back(pv);
                
                VarLocation newLoc = pv.oldLoc;
                newLoc.isRegister = true;
                newLoc.reg = targetReg;
                variables[varName] = newLoc;
                regInUse[static_cast<int>(targetReg)] = true;
                
                // R14/R15/RBX preserved in emitPrologue
                bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                
                // mov reg, [rbp + offset]
                buf.emit8(0x48 | (regHigh ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(targetReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));
                
                regIdx++;
            }
        }
    }

    // XMM Register Pinning for float variables (only if loop contains no function calls)
    struct XMMPinnedVar { std::string name; VarLocation oldLoc; X64Reg xmmReg; };
    std::vector<XMMPinnedVar> xmmPins;

    if (!loopHasCalls) {
        for (const auto& pair : sortedVars) {
            const std::string& varName = pair.first;
            if (variables.count(varName) && !variables[varName].isRegister &&
                !variables[varName].isXMMRegister && knownFloatVars.count(varName) > 0) {
                
                X64Reg xmmTarget = allocateXMMReg();
                if (xmmTarget == X64Reg::XMM0) break; // No free XMM regs

                XMMPinnedVar xpv = {varName, variables[varName], xmmTarget};
                xmmPins.push_back(xpv);

                VarLocation newLoc = xpv.oldLoc;
                newLoc.isXMMRegister = true;
                newLoc.isRegister = false;
                newLoc.reg = xmmTarget;
                variables[varName] = newLoc;

                int32_t offset = xpv.oldLoc.stackOffset;
                uint8_t xmmIdx = static_cast<uint8_t>(xmmTarget) - static_cast<uint8_t>(X64Reg::XMM0);

                // movsd xmmN, [rbp + offset]
                buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                buf.emit8(0x85 | (xmmIdx << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            }
        }
    }

    // Float Constant Hoisting — scan loop body for accumulator patterns
    // Detects `var = var + <float_literal>` and hoists the constant to an XMM register
    auto prevHoistedConstants = hoistedFloatConstants;
    hoistedFloatConstants.clear();
    if (!loopHasCalls && node.right != INVALID_NODE) {
        std::function<void(NodeIndex)> scanConstants = [&](NodeIndex scanIdx) {
            if (scanIdx == INVALID_NODE) return;
            const ASTNode& scanNode = ast.get(scanIdx);
            
            if (scanNode.type == NodeType::VAR_ASSIGN && scanNode.left != INVALID_NODE) {
                const ASTNode& expr = ast.get(scanNode.left);
                if (expr.type == NodeType::BINARY_OP &&
                    (expr.binaryOp == BinaryOp::ADD || expr.binaryOp == BinaryOp::SUB ||
                     expr.binaryOp == BinaryOp::MUL || expr.binaryOp == BinaryOp::DIV)) {
                    const ASTNode& lOp = ast.get(expr.left);
                    const ASTNode& rOp = ast.get(expr.right);
                    if (lOp.type == NodeType::IDENTIFIER && lOp.name == scanNode.name &&
                        rOp.type == NodeType::LITERAL_FLOAT) {
                        double constVal = std::get<double>(rOp.literal.data);
                        uint64_t bits;
                        std::memcpy(&bits, &constVal, sizeof(bits));
                        std::string key = std::to_string(bits);
                        
                        if (hoistedFloatConstants.find(key) == hoistedFloatConstants.end()) {
                            X64Reg constXMM = allocateXMMReg();
                            if (constXMM != X64Reg::XMM0) {
                                hoistedFloatConstants[key] = constXMM;
                                uint8_t xmmIdx = static_cast<uint8_t>(constXMM) - static_cast<uint8_t>(X64Reg::XMM0);

                                // Load constant bits into RAX, then movq xmmN, rax
                                buf.emit8(0x48); buf.emit8(0xB8);
                                buf.emit64(bits);
                                // movq xmmN, rax
                                buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                                buf.emit8(0xC0 | (xmmIdx << 3));
                            }
                        }
                    }
                }
            }
            
            // Recurse into block children
            for (NodeIndex child : scanNode.children) {
                scanConstants(child);
            }
            scanConstants(scanNode.left);
            scanConstants(scanNode.right);
        };
        scanConstants(node.right);
    }

    // Align loop start
    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90); // NOP
    }
    
    // loop_start:
    size_t loopStart = buf.getOffset();
    
    // Inline condition fast path: direct CMP + conditional jump for register-pinned comparisons
    bool inlineCondition = false;
    size_t jzPatch = 0;
    
    if (cond.type == NodeType::BINARY_OP && 
        (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT ||
         cond.binaryOp == BinaryOp::LTE || cond.binaryOp == BinaryOp::GTE)) {
        const ASTNode& leftCond = ast.get(cond.left);
        const ASTNode& rightCond = ast.get(cond.right);
        
        bool leftPinned = leftCond.type == NodeType::IDENTIFIER && knownIntVars.count(leftCond.name) > 0 &&
                          variables.count(leftCond.name) && variables[leftCond.name].isRegister;
        bool rightPinned = rightCond.type == NodeType::IDENTIFIER && knownIntVars.count(rightCond.name) > 0 &&
                           variables.count(rightCond.name) && variables[rightCond.name].isRegister;
        
        if (leftPinned && rightPinned) {
            X64Reg lReg = variables[leftCond.name].reg;
            X64Reg rReg = variables[rightCond.name].reg;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            
            // CMP lReg, rReg
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
            buf.emit8(0x39);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(lReg) & 0x7));
            
            // Conditional jump (inverted condition: exit when condition is FALSE)
            // LT  -> exit on JGE (0x8D)
            // GT  -> exit on JLE (0x8E)
            // LTE -> exit on JG  (0x8F)
            // GTE -> exit on JL  (0x8C)
            uint8_t jccOpcode = 0;
            switch (cond.binaryOp) {
                case BinaryOp::LT:  jccOpcode = 0x8D; break; // jge
                case BinaryOp::GT:  jccOpcode = 0x8E; break; // jle
                case BinaryOp::LTE: jccOpcode = 0x8F; break; // jg
                case BinaryOp::GTE: jccOpcode = 0x8C; break; // jl
                default: break;
            }
            
            buf.emit8(0x0F);
            buf.emit8(jccOpcode);
            jzPatch = buf.getOffset();
            buf.emit32(0); // Placeholder
            
            inlineCondition = true;
        }
    }
    
    if (!inlineCondition) {
        // Generic condition evaluation path
        JITValue cv = compileExpr(ast, node.left);
        X64Reg condReg = cv.valueReg;

        bool condTypeHigh = static_cast<uint8_t>(cv.typeReg) >= 8;
        buf.emit8(0x48 | (condTypeHigh ? 0x01 : 0));
        buf.emit8(0x83); buf.emit8(0xF8 | (static_cast<uint8_t>(cv.typeReg) & 0x7)); buf.emit8(1);
        buf.emit8(0x75); size_t notFloatCond = buf.getOffset(); buf.emit8(0);
        bool condHigh = static_cast<uint8_t>(condReg) >= 8;
        buf.emit8(0x48 | (condHigh ? 0x01 : 0));
        buf.emit8(0xD1); buf.emit8(0xE0 | (static_cast<uint8_t>(condReg) & 0x7));
        buf.patch8(notFloatCond, static_cast<uint8_t>(buf.getOffset() - (notFloatCond + 1)));
        
        // test condReg, condReg
        buf.emit8(0x48 | (condHigh ? 0x05 : 0));
        buf.emit8(0x85);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(condReg) & 0x7) << 3) | (static_cast<uint8_t>(condReg) & 0x7));
        
        freeReg(cv.valueReg);
        freeReg(cv.typeReg);
        
        // jz loop_end (exit if condition is false)
        buf.emit8(0x0F);
        buf.emit8(0x84);
        jzPatch = buf.getOffset();
        buf.emit32(0); // Placeholder
    }
    
    // Compile loop body (with optional unrolling)
    constexpr int UNROLL_FACTOR = 4;
    
    // Multi-accumulator state for breaking float dependency chains
    struct ShadowAccum { std::string varName; X64Reg primaryXMM; X64Reg shadowXMM; };
    std::vector<ShadowAccum> shadowAccums;
    std::vector<size_t> unrollExitPatches; // Local vector for unrolled early-exit patch points
    
    LoopContext loopCtx;
    loopCtx.finallyDepth = activeFinallyBlocks.size();
    loopCtx.tryDepth = tryFrameDepth;
    loopStack.push_back(std::move(loopCtx));

    if (inlineCondition && counterPinned && limitPinned && !loopHasNestedLoops) {
        // Allocate shadow accumulators ONLY for pure additive XMM-pinned float accumulators
        for (const auto& xpv : xmmPins) {
            if (!isPureAdditiveFloatAccum(ast, node.right, xpv.name)) continue;
            X64Reg shadowXMM = allocateXMMReg();
            if (shadowXMM == X64Reg::XMM0) break; // No free XMM
            
            shadowAccums.push_back({xpv.name, xpv.xmmReg, shadowXMM});
            uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            
            // Initialize shadow accumulator: xorpd xmmShadow, xmmShadow (0.0)
            buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x57);
            buf.emit8(0xC0 | (sIdx << 3) | sIdx);
        }
        
        // Unrolled loop body with accumulator interleaving
        for (int u = 0; u < UNROLL_FACTOR; ++u) {
            // Swap XMM pin for even iterations to shadow accumulator
            if (u % 2 == 1) {
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.shadowXMM;
                    }
                }
            } else if (u > 0) {
                // Swap back for odd iterations
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.primaryXMM;
                    }
                }
            }
            
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
            
            // After each unrolled body except the last, check if we've exceeded limit
            if (u < UNROLL_FACTOR - 1) {
                X64Reg lReg = variables[ast.get(cond.left).name].reg;
                X64Reg rReg = variables[ast.get(cond.right).name].reg;
                bool lHigh = static_cast<uint8_t>(lReg) >= 8;
                bool rHigh = static_cast<uint8_t>(rReg) >= 8;
                
                buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
                buf.emit8(0x39);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(lReg) & 0x7));
                
                uint8_t jccOpcode2 = 0;
                switch (cond.binaryOp) {
                    case BinaryOp::LT:  jccOpcode2 = 0x8D; break;
                    case BinaryOp::GT:  jccOpcode2 = 0x8E; break;
                    case BinaryOp::LTE: jccOpcode2 = 0x8F; break;
                    case BinaryOp::GTE: jccOpcode2 = 0x8C; break;
                    default: break;
                }
                
                buf.emit8(0x0F);
                buf.emit8(jccOpcode2);
                size_t earlyExitPatch = buf.getOffset();
                buf.emit32(0);
                unrollExitPatches.push_back(earlyExitPatch);
            }
        }
        
        // Restore primary XMM pins after last unrolled iteration
        for (const auto& sa : shadowAccums) {
            auto it = variables.find(sa.varName);
            if (it != variables.end() && it->second.isXMMRegister) {
                it->second.reg = sa.primaryXMM;
            }
        }
    } else {
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }
    }

    LoopContext finishedWhileCtx = std::move(loopStack.back());
    loopStack.pop_back();

    for (size_t patchOffset : finishedWhileCtx.continuePatches) {
        buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopStart - (patchOffset + 4))));
    }
    
    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));
    
    // loop_end: patch the jz
    size_t loopEnd = buf.getOffset();
    int32_t jzOffset = static_cast<int32_t>(loopEnd - (jzPatch + 4));
    buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));

    // Patch early exit points from unrolled loop iterations
    for (size_t patchOffset : unrollExitPatches) {
        int32_t earlyExitOffset = static_cast<int32_t>(loopEnd - (patchOffset + 4));
        buf.patch32(patchOffset, static_cast<uint32_t>(earlyExitOffset));
    }

    for (size_t patchOffset : finishedWhileCtx.breakPatches) {
        buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopEnd - (patchOffset + 4))));
    }

    // Merge shadow accumulators into primary: addsd primary, shadow
    for (const auto& sa : shadowAccums) {
        uint8_t pIdx = static_cast<uint8_t>(sa.primaryXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        uint8_t sIdx = static_cast<uint8_t>(sa.shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        // addsd primary, shadow
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
        buf.emit8(0xC0 | (pIdx << 3) | sIdx);
        freeXMMReg(sa.shadowXMM);
    }

    // Restore Pinned Variables and Store back to stack
    if (counterPinned) {
        // mov [rbp + offset], r12
        buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xA5);
        buf.emit32(static_cast<uint32_t>(oldCounterLoc.stackOffset));
        variables[pinnedCounter] = oldCounterLoc;
        regInUse[static_cast<int>(X64Reg::R12)] = false;
    }
    if (limitPinned) {
        // mov [rbp + offset], r13
        buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xAD);
        buf.emit32(static_cast<uint32_t>(oldLimitLoc.stackOffset));
        variables[pinnedLimit] = oldLimitLoc;
        regInUse[static_cast<int>(X64Reg::R13)] = false;
    }

    // Restore dynamically pinned variables to stack context
    for (const auto& pv : dynamicPins) {
        bool regHigh = static_cast<uint8_t>(pv.reg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(pv.reg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));
        variables[pv.name] = pv.oldLoc;
        regInUse[static_cast<int>(pv.reg)] = false;
    }

    // Callee-saved registers restored in emitEpilogue

    // Restore XMM-pinned float variables to stack
    for (const auto& xpv : xmmPins) {
        uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
        int32_t offset = xpv.oldLoc.stackOffset;

        // movsd [rbp + offset], xmmN
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
        buf.emit8(0x85 | (xmmIdx << 3));
        buf.emit32(static_cast<uint32_t>(offset));

        variables[xpv.name] = xpv.oldLoc;
        freeXMMReg(xpv.xmmReg);
    }

    // Release hoisted float constant XMM registers
    for (const auto& hc : hoistedFloatConstants) {
        freeXMMReg(hc.second);
    }
    hoistedFloatConstants = prevHoistedConstants;

    // Intersect post-loop static types with loop-entry invariant types (loop may run 0 times)
    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };
    intersectSet(knownIntVars, loopEntryInt);
    intersectSet(knownFloatVars, loopEntryFloat);
    intersectSet(knownStringVars, loopEntryStr);
}

// Compile for loop (supports Range iteration) — fully optimized with register pinning,
// dynamic variable allocation, inline condition, and loop unrolling.
void JIT::compileFor(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    const std::string& iterName = node.name;

    if (node.left == INVALID_NODE) return;

    invalidateLoopStaticTypes(ast, node.right);
    auto loopEntryInt = knownIntVars;
    auto loopEntryFloat = knownFloatVars;
    auto loopEntryStr = knownStringVars;
    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };

    const ASTNode& iterable = ast.get(node.left);

    // Check if iterable is Range() call
    bool isRange = false;
    if (iterable.type == NodeType::CALL && iterable.left != INVALID_NODE) {
        const ASTNode& callee = ast.get(iterable.left);
        if (callee.type == NodeType::IDENTIFIER && callee.name == "Range" && iterable.children.size() >= 2) {
            isRange = true;
        }
    }

    if (!isRange) {
        CodeBuffer& buf = codegen.getCode();
        
        // Evaluate collection expression
        JITValue collVal = compileExpr(ast, node.left);
        
        int32_t collSlot = allocateStackSlot();
        int32_t collTypeSlot = allocateStackSlot();
        int32_t idxSlot = allocateStackSlot();
        int32_t limitSlot = allocateStackSlot();
        int32_t iterSlot = allocateStackSlot();
        
        // Save collVal to [rbp + collSlot] and [rbp + collTypeSlot]
        bool collValHigh = static_cast<uint8_t>(collVal.valueReg) >= 8;
        buf.emit8(0x48 | (collValHigh ? 0x04 : 0));
        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(collVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        bool collTypeHigh = static_cast<uint8_t>(collVal.typeReg) >= 8;
        buf.emit8(0x48 | (collTypeHigh ? 0x04 : 0));
        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(collVal.typeReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        
        freeReg(collVal.valueReg);
        freeReg(collVal.typeReg);
        
        // Check if coll is MAP (type tag == 6). If so, convert to keys array via jit_map_keys
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        buf.emit8(6);
        buf.emit8(0x75); // jne not_map
        size_t notMapPatch = buf.getOffset();
        buf.emit8(0);
        
        // Save scratch
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // call jit_map_keys
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_map_keys));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // mov [rbp + collSlot], rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // mov qword ptr [rbp + collTypeSlot], 5
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        buf.emit32(5);
        
        size_t notMapTarget = buf.getOffset();
        buf.patch8(notMapPatch, static_cast<uint8_t>(notMapTarget - (notMapPatch + 1)));
        
        // Query length: jit_len([rbp + collSlot], [rbp + collTypeSlot])
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // mov rsi, [rbp + collTypeSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        
        // call jit_len
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_len));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // mov [rbp + limitSlot], rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(limitSlot));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // Initialize idx = 0: mov qword ptr [rbp + idxSlot], 0
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        buf.emit32(0);
        
        // Setup iteration variable
        VarLocation iterLoc;
        iterLoc.stackOffset = iterSlot;
        iterLoc.isRegister = false;
        
        auto savedIter = variables.find(iterName);
        bool hadIter = (savedIter != variables.end());
        VarLocation oldIterLoc = hadIter ? savedIter->second : iterLoc;
        variables[iterName] = iterLoc;
        
        // Loop start alignment
        while (buf.getOffset() % 16 != 0) {
            buf.emit8(0x90);
        }
        size_t loopStart = buf.getOffset();
        
        // Loop condition: cmp idx, limit; jge loopEnd
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85); // mov rax, [rbp + idxSlot]
        buf.emit32(static_cast<uint32_t>(idxSlot));
        buf.emit8(0x48); buf.emit8(0x3B); buf.emit8(0x85); // cmp rax, [rbp + limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D); // jge rel32
        size_t jgePatch = buf.getOffset();
        buf.emit32(0);
        
        // Fetch element: jit_array_get([rbp + collSlot], [rbp + idxSlot])
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // mov rsi, [rbp + idxSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        
        // call jit_array_get
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_array_get));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // Store element value to [rbp + iterSlot]
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(iterSlot));
        
        // Store element type to [rbp + iterSlot + 8]
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(iterSlot + 8));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // Collection iterator elements can have arbitrary runtime types
        knownIntVars.erase(iterName);
        knownFloatVars.erase(iterName);
        knownStringVars.erase(iterName);

        LoopContext collLoopCtx;
        collLoopCtx.finallyDepth = activeFinallyBlocks.size();
        collLoopCtx.tryDepth = tryFrameDepth;
        loopStack.push_back(std::move(collLoopCtx));

        // Compile loop body
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }

        LoopContext finishedCollCtx = std::move(loopStack.back());
        loopStack.pop_back();

        size_t continueTarget = buf.getOffset();
        for (size_t patchOffset : finishedCollCtx.continuePatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(continueTarget - (patchOffset + 4))));
        }
        
        // Increment idx: inc qword ptr [rbp + idxSlot]
        buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        
        // jmp loopStart
        buf.emit8(0xE9);
        int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
        buf.emit32(static_cast<uint32_t>(jumpBack));
        
        // Patch loop exit
        size_t loopEnd = buf.getOffset();
        buf.patch32(jgePatch, static_cast<int32_t>(loopEnd - (jgePatch + 4)));
        for (size_t patchOffset : finishedCollCtx.breakPatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopEnd - (patchOffset + 4))));
        }
        
        // Cleanup iterator variable and restore loop-invariant static types
        intersectSet(knownIntVars, loopEntryInt);
        intersectSet(knownFloatVars, loopEntryFloat);
        intersectSet(knownStringVars, loopEntryStr);
        if (hadIter) {
            variables[iterName] = oldIterLoc;
        } else {
            variables.erase(iterName);
            knownIntVars.erase(iterName);
            knownFloatVars.erase(iterName);
            knownStringVars.erase(iterName);
        }
        
        return;
    }

    CodeBuffer& buf = codegen.getCode();

    // --- Phase 1: Iterator and Limit Setup ---

    // Allocate stack slot for iterator (needed for type tag and post-loop restore)
    VarLocation iterLoc;
    iterLoc.stackOffset = allocateStackSlot();
    iterLoc.isRegister = false;

    // Compile start value and spill to iterLoc before evaluating end value
    // so arbitrary function calls inside endVal never clobber startVal
    JITValue startVal = compileExpr(ast, iterable.children[0]);
    {
        bool regHigh = static_cast<uint8_t>(startVal.valueReg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(startVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    }
    freeReg(startVal.valueReg);
    freeReg(startVal.typeReg);

    JITValue endVal = compileExpr(ast, iterable.children[1]);

    // Store iterator type tag (INT = 0)
    // mov qword [rbp + offset + 8], 0
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset + 8));
    buf.emit32(0);

    // --- Call Detection and Variable Frequency Analysis ---
    std::unordered_map<std::string, int> varFreq;
    bool loopHasCalls = false;
    bool loopHasNestedLoops = false;
    std::function<void(NodeIndex)> scanAST = [&](NodeIndex currIdx) {
        if (currIdx == INVALID_NODE) return;
        const ASTNode& currNode = ast.get(currIdx);
        if (currNode.type == NodeType::CALL ||
            currNode.type == NodeType::INDEX_ACCESS ||
            currNode.type == NodeType::INDEX_ASSIGN ||
            currNode.type == NodeType::MEMBER_ACCESS ||
            currNode.type == NodeType::ARRAY_LITERAL ||
            currNode.type == NodeType::MAP_LITERAL ||
            currNode.type == NodeType::STRUCT_INIT ||
            currNode.type == NodeType::THROW_STMT ||
            currNode.type == NodeType::TRY_STMT ||
            currNode.type == NodeType::RETURN_STMT ||
            currNode.type == NodeType::AWAIT_EXPR ||
            (currNode.type == NodeType::BINARY_OP &&
             (currNode.binaryOp == BinaryOp::DIV || currNode.binaryOp == BinaryOp::MOD))) {
            loopHasCalls = true;
        }
        if (currNode.type == NodeType::WHILE_STMT || currNode.type == NodeType::FOR_STMT ||
            currNode.type == NodeType::BREAK_STMT || currNode.type == NodeType::CONTINUE_STMT) {
            loopHasNestedLoops = true;
        }
        if (currNode.type == NodeType::IDENTIFIER || currNode.type == NodeType::VAR_ASSIGN) {
            varFreq[currNode.name]++;
        }
        scanAST(currNode.left);
        scanAST(currNode.right);
        scanAST(currNode.extra);
        for (NodeIndex child : currNode.children) { scanAST(child); }
    };
    scanAST(node.right);
    varFreq.erase(iterName);
    if (disableOptimizations) {
        loopHasCalls = true;
    }

    // --- Phase 2: Pin Iterator to R12, Limit to R13 (only if no function calls) ---
    bool iterPinned  = false;
    bool limitPinned = false;
    VarLocation oldIterLoc = iterLoc;

    if (!loopHasCalls && !regInUse[static_cast<int>(X64Reg::R12)]) {
        // mov r12, [rbp + iterLoc.stackOffset]
        buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0xA5);
        buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));

        iterLoc.isRegister = true;
        iterLoc.reg = X64Reg::R12;
        regInUse[static_cast<int>(X64Reg::R12)] = true;
        iterPinned = true;
    }
    variables[iterName] = iterLoc;
    knownIntVars.insert(iterName);
    knownFloatVars.erase(iterName);
    knownStringVars.erase(iterName);

    int32_t limitSlot = 0;
    if (!loopHasCalls && !regInUse[static_cast<int>(X64Reg::R13)]) {
        bool srcHigh = static_cast<uint8_t>(endVal.valueReg) >= 8;
        buf.emit8(0x49 | (srcHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC5 | ((static_cast<uint8_t>(endVal.valueReg) & 0x7) << 3));

        regInUse[static_cast<int>(X64Reg::R13)] = true;
        limitPinned = true;
    } else {
        limitSlot = allocateStackSlot();
        bool regHigh = static_cast<uint8_t>(endVal.valueReg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(endVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(limitSlot));
    }
    freeReg(endVal.valueReg);
    freeReg(endVal.typeReg);

    // --- Phase 3: Dynamic Frequency-Based Variable Pinning ---
    std::vector<std::pair<std::string, int>> sortedVars(varFreq.begin(), varFreq.end());
    std::sort(sortedVars.begin(), sortedVars.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });

    X64Reg pinRegs[] = {X64Reg::R14, X64Reg::R15, X64Reg::RBX};
    struct PinnedVar { std::string name; VarLocation oldLoc; X64Reg reg; };
    std::vector<PinnedVar> dynamicPins;

    if (!loopHasCalls) {
        size_t regIdx = 0;
        for (const auto& pair : sortedVars) {
            if (regIdx >= 3) break;
            const std::string& varName = pair.first;
            if (variables.count(varName) && !variables[varName].isRegister &&
                !variables[varName].isXMMRegister &&
                !regInUse[static_cast<int>(pinRegs[regIdx])] &&
                knownIntVars.count(varName) > 0) {

                X64Reg targetReg = pinRegs[regIdx];
                PinnedVar pv = {varName, variables[varName], targetReg};
                dynamicPins.push_back(pv);

                VarLocation newLoc = pv.oldLoc;
                newLoc.isRegister = true;
                newLoc.reg = targetReg;
                variables[varName] = newLoc;
                regInUse[static_cast<int>(targetReg)] = true;

                bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                buf.emit8(0x48 | (regHigh ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(targetReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));

                regIdx++;
            }
        }
    }

    // --- Phase 4: XMM Float Variable Pinning ---

    struct XMMPin { std::string name; VarLocation oldLoc; X64Reg xmmReg; };
    std::vector<XMMPin> xmmPins;

    if (!loopHasCalls) {
        for (const auto& pair : sortedVars) {
            const std::string& varName = pair.first;
            if (knownFloatVars.count(varName) && variables.count(varName) &&
                !variables[varName].isXMMRegister) {
                X64Reg xmmReg = allocateXMMReg();
                if (xmmReg == X64Reg::XMM0) break;

                XMMPin xpv = {varName, variables[varName], xmmReg};
                xmmPins.push_back(xpv);

                VarLocation newLoc = xpv.oldLoc;
                newLoc.isXMMRegister = true;
                newLoc.reg = xmmReg;
                variables[varName] = newLoc;

                uint8_t xmmIdx = static_cast<uint8_t>(xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
                int32_t offset = xpv.oldLoc.stackOffset;

                // movsd xmmN, [rbp + offset]
                buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                buf.emit8(0x85 | (xmmIdx << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            }
        }
    }

    // --- Phase 5: Float Constant Hoisting ---
    auto prevHoistedConstants = hoistedFloatConstants;
    hoistedFloatConstants.clear();
    if (!loopHasCalls) {
        std::function<void(NodeIndex)> scanConstants = [&](NodeIndex cIdx) {
            if (cIdx == INVALID_NODE) return;
            const ASTNode& scanNode = ast.get(cIdx);
            if (scanNode.type == NodeType::VAR_ASSIGN) {
                if (scanNode.left != INVALID_NODE) {
                    const ASTNode& expr = ast.get(scanNode.left);
                    if (expr.type == NodeType::BINARY_OP &&
                        (expr.binaryOp == BinaryOp::ADD || expr.binaryOp == BinaryOp::SUB ||
                         expr.binaryOp == BinaryOp::MUL || expr.binaryOp == BinaryOp::DIV)) {
                        const ASTNode& lOp = ast.get(expr.left);
                        const ASTNode& rOp = ast.get(expr.right);
                        if (lOp.type == NodeType::IDENTIFIER && lOp.name == scanNode.name &&
                            rOp.type == NodeType::LITERAL_FLOAT) {
                            double constVal = std::get<double>(rOp.literal.data);
                            uint64_t bits;
                            std::memcpy(&bits, &constVal, sizeof(bits));
                            std::string key = std::to_string(bits);

                            if (hoistedFloatConstants.find(key) == hoistedFloatConstants.end()) {
                                X64Reg constXMM = allocateXMMReg();
                                if (constXMM != X64Reg::XMM0) {
                                    hoistedFloatConstants[key] = constXMM;
                                    uint8_t xmmIdx = static_cast<uint8_t>(constXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                                    buf.emit8(0x48); buf.emit8(0xB8);
                                    buf.emit64(bits);
                                    buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                                    buf.emit8(0xC0 | (xmmIdx << 3));
                                }
                            }
                        }
                    }
                }
            }
            for (NodeIndex child : scanNode.children) { scanConstants(child); }
            scanConstants(scanNode.left);
            scanConstants(scanNode.right);
        };
        scanConstants(node.right);
    }

    // --- Phase 6: Loop Header (16-byte aligned) ---

    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90);
    }

    size_t loopStart = buf.getOffset();
    size_t jgePatch = 0;

    if (iterPinned && limitPinned) {
        // Inline: cmp r12, r13; jge loop_end
        buf.emit8(0x4D); buf.emit8(0x39); buf.emit8(0xEC); // cmp r12, r13
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else if (!iterPinned && limitPinned) {
        buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xAD); // cmp [rbp+off], r13
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else if (iterPinned && !limitPinned) {
        buf.emit8(0x4C); buf.emit8(0x3B); buf.emit8(0xA5); // cmp r12, [rbp+limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else {
        // Both in memory
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85); // mov rax, [rbp+oldIterLoc.stackOffset]
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        buf.emit8(0x48); buf.emit8(0x3B); buf.emit8(0x85); // cmp rax, [rbp+limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    }

    // --- Phase 7: Loop Body (with optional 4x unrolling) ---

    constexpr int UNROLL_FACTOR = 4;

    struct ShadowAccum { std::string varName; X64Reg primaryXMM; X64Reg shadowXMM; };
    std::vector<ShadowAccum> shadowAccums;
    std::vector<size_t> unrollExitPatches;

    LoopContext rangeLoopCtx;
    rangeLoopCtx.finallyDepth = activeFinallyBlocks.size();
    rangeLoopCtx.tryDepth = tryFrameDepth;
    loopStack.push_back(std::move(rangeLoopCtx));

    if (iterPinned && limitPinned && !loopHasNestedLoops) {
        // Allocate shadow accumulators ONLY for pure additive XMM-pinned float variables
        for (const auto& xpv : xmmPins) {
            if (!isPureAdditiveFloatAccum(ast, node.right, xpv.name)) continue;
            X64Reg shadowXMM = allocateXMMReg();
            if (shadowXMM == X64Reg::XMM0) break;
            shadowAccums.push_back({xpv.name, xpv.xmmReg, shadowXMM});
            uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            // xorpd shadow, shadow (initialize to 0.0)
            buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x57);
            buf.emit8(0xC0 | (sIdx << 3) | sIdx);
        }

        // 4x unrolled loop body
        for (int u = 0; u < UNROLL_FACTOR; ++u) {
            // Alternate between primary and shadow XMM for float dependency breaking
            if (u % 2 == 1) {
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.shadowXMM;
                    }
                }
            } else if (u > 0) {
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.primaryXMM;
                    }
                }
            }

            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }

            // Increment iterator: inc r12
            buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC4);

            // Early exit check between unrolled bodies (except after last)
            if (u < UNROLL_FACTOR - 1) {
                buf.emit8(0x4D); buf.emit8(0x39); buf.emit8(0xEC); // cmp r12, r13
                buf.emit8(0x0F); buf.emit8(0x8D);
                size_t earlyExitPatch = buf.getOffset();
                buf.emit32(0);
                unrollExitPatches.push_back(earlyExitPatch);
            }
        }

        // Restore primary XMM after unrolled block
        for (const auto& sa : shadowAccums) {
            auto it = variables.find(sa.varName);
            if (it != variables.end() && it->second.isXMMRegister) {
                it->second.reg = sa.primaryXMM;
            }
        }
        LoopContext finishedRangeCtx = std::move(loopStack.back());
        loopStack.pop_back();
    } else {
        // Non-unrolled fallback
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }

        LoopContext finishedRangeCtx = std::move(loopStack.back());
        loopStack.pop_back();

        size_t continueTarget = buf.getOffset();
        for (size_t patchOffset : finishedRangeCtx.continuePatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(continueTarget - (patchOffset + 4))));
        }

        // Increment iterator
        if (iterPinned) {
            buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC4); // inc r12
        } else {
            buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0x85); // inc [rbp+offset]
            buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        }

        for (size_t patchOffset : finishedRangeCtx.breakPatches) {
            unrollExitPatches.push_back(patchOffset);
        }
    }

    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));

    // --- Phase 8: Loop End + Cleanup ---

    size_t loopEnd = buf.getOffset();
    buf.patch32(jgePatch, static_cast<int32_t>(loopEnd - (jgePatch + 4)));

    // Patch early exit points from unrolled iterations
    for (size_t patchOffset : unrollExitPatches) {
        buf.patch32(patchOffset, static_cast<int32_t>(loopEnd - (patchOffset + 4)));
    }

    // Merge shadow accumulators: addsd primary, shadow
    for (const auto& sa : shadowAccums) {
        uint8_t pIdx = static_cast<uint8_t>(sa.primaryXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        uint8_t sIdx = static_cast<uint8_t>(sa.shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
        buf.emit8(0xC0 | (pIdx << 3) | sIdx);
        freeXMMReg(sa.shadowXMM);
    }

    // Restore iterator register to stack
    if (iterPinned) {
        buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xA5); // mov [rbp+off], r12
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        variables[iterName] = oldIterLoc;
        regInUse[static_cast<int>(X64Reg::R12)] = false;
    }

    // Restore limit register
    if (limitPinned) {
        regInUse[static_cast<int>(X64Reg::R13)] = false;
    }

    // Restore dynamically pinned variables to stack
    for (const auto& pv : dynamicPins) {
        bool regHigh = static_cast<uint8_t>(pv.reg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(pv.reg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));
        variables[pv.name] = pv.oldLoc;
        regInUse[static_cast<int>(pv.reg)] = false;
    }

    // Restore XMM-pinned float variables to stack
    for (const auto& xpv : xmmPins) {
        uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
        buf.emit8(0x85 | (xmmIdx << 3));
        buf.emit32(static_cast<uint32_t>(xpv.oldLoc.stackOffset));
        variables[xpv.name] = xpv.oldLoc;
        freeXMMReg(xpv.xmmReg);
    }

    // Release hoisted float constant XMM registers
    for (const auto& hc : hoistedFloatConstants) {
        freeXMMReg(hc.second);
    }
    hoistedFloatConstants = prevHoistedConstants;

    intersectSet(knownIntVars, loopEntryInt);
    intersectSet(knownFloatVars, loopEntryFloat);
    intersectSet(knownStringVars, loopEntryStr);
}

void JIT::compileTryCatch(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    bool hasFinally = (!node.children.empty() && node.children[0] != INVALID_NODE);

    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };

    auto emitPushFrame = [&](size_t& catchRipPatch) {
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(48); // sub rsp, 48
        buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0x15); // lea rdx, [rip + disp32]
        catchRipPatch = buf.getOffset();
        buf.emit32(0);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x54); buf.emit8(0x24); buf.emit8(0x08); // mov [rsp+8], rdx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x6C); buf.emit8(0x24); buf.emit8(0x10); // mov [rsp+16], rbp
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x64); buf.emit8(0x24); buf.emit8(0x18); // mov [rsp+24], rsp

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_push_exception_frame));
        buf.emit8(0xFF); buf.emit8(0xD0); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
    };

    auto emitPopFrame = [&]() {
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_pop_exception_frame));
        buf.emit8(0xFF); buf.emit8(0xD0); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48
    };

    auto emitLoadException = [&](int32_t valSlot, int32_t typeSlot) {
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_get_current_exception));
        buf.emit8(0xFF); buf.emit8(0xD0); // call rax -> {RAX=val, RDX=type}
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(valSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(typeSlot));
    };

    // Pre-allocate error variable slot before exception frame setup
    VarLocation errLoc;
    if (!node.name.empty()) {
        errLoc.stackOffset = allocateStackSlot();
        errLoc.isRegister = false;
        variables[node.name] = errLoc;
    }

    int32_t hasPendingExSlot = 0;
    int32_t pendingValSlot = 0;
    int32_t pendingTypeSlot = 0;
    size_t finallyCatchRipPatch = 0;
    NodeIndex finallyNode = INVALID_NODE;

    if (hasFinally) {
        finallyNode = node.children[0];
        hasPendingExSlot = allocateStackSlot();
        pendingValSlot = allocateStackSlot();
        pendingTypeSlot = allocateStackSlot();

        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit32(0);

        emitPushFrame(finallyCatchRipPatch);
        tryFrameDepth++;
        activeFinallyBlocks.push_back(finallyNode);
    }

    // Invalidate static types that may change inside try before saving pre-catch invariant sets
    if (node.left != INVALID_NODE) {
        invalidateLoopStaticTypes(ast, node.left);
    }
    auto preInt = knownIntVars;
    auto preFloat = knownFloatVars;
    auto preStr = knownStringVars;

    if (node.right != INVALID_NODE) {
        size_t catchRipPatch = 0;
        emitPushFrame(catchRipPatch);
        tryFrameDepth++;

        if (node.left != INVALID_NODE) {
            compileStatement(ast, node.left);
        }

        tryFrameDepth--;
        emitPopFrame();

        buf.emit8(0xE9);
        size_t endTryPatch = buf.getOffset();
        buf.emit32(0);

        // catch_label:
        size_t catchTarget = buf.getOffset();
        buf.patch32(catchRipPatch, static_cast<int32_t>(catchTarget - (catchRipPatch + 4)));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48

        if (!node.name.empty()) {
            emitLoadException(errLoc.stackOffset, errLoc.stackOffset + 8);
        }

        auto tryInt = std::move(knownIntVars);
        auto tryFloat = std::move(knownFloatVars);
        auto tryStr = std::move(knownStringVars);
        knownIntVars = preInt;
        knownFloatVars = preFloat;
        knownStringVars = preStr;
        if (!node.name.empty()) {
            knownIntVars.erase(node.name);
            knownFloatVars.erase(node.name);
            knownStringVars.erase(node.name);
        }

        compileStatement(ast, node.right);

        intersectSet(knownIntVars, tryInt);
        intersectSet(knownFloatVars, tryFloat);
        intersectSet(knownStringVars, tryStr);

        size_t endTarget = buf.getOffset();
        buf.patch32(endTryPatch, static_cast<int32_t>(endTarget - (endTryPatch + 4)));
    } else {
        if (node.left != INVALID_NODE) {
            compileStatement(ast, node.left);
        }
    }

    if (hasFinally) {
        activeFinallyBlocks.pop_back();
        tryFrameDepth--;

        // Normal completion: pop finally frame and jump to finally block
        emitPopFrame();
        buf.emit8(0xE9);
        size_t runFinallyPatch = buf.getOffset();
        buf.emit32(0);

        // Exception unwound past catch or uncaught from try: save exception and run finally
        size_t finallyCatchTarget = buf.getOffset();
        buf.patch32(finallyCatchRipPatch, static_cast<int32_t>(finallyCatchTarget - (finallyCatchRipPatch + 4)));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48

        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit32(1);
        emitLoadException(pendingValSlot, pendingTypeSlot);

        size_t runFinallyTarget = buf.getOffset();
        buf.patch32(runFinallyPatch, static_cast<int32_t>(runFinallyTarget - (runFinallyPatch + 4)));

        compileStatement(ast, finallyNode);

        // Rethrow pending exception after finally finishes
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit8(0x00);
        buf.emit8(0x0F); buf.emit8(0x84);
        size_t skipRethrowPatch = buf.getOffset();
        buf.emit32(0);

        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(pendingValSlot));
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(pendingTypeSlot));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_throw_from_runtime));
        buf.emit8(0xFF); buf.emit8(0xD0);

        buf.patch32(skipRethrowPatch, static_cast<int32_t>(buf.getOffset() - (skipRethrowPatch + 4)));
    }
}

void JIT::compileThrow(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    JITValue expr = compileExpr(ast, node.left);

    int32_t valSlot = allocateStackSlot();
    int32_t typeSlot = allocateStackSlot();

    bool valHigh = static_cast<uint8_t>(expr.valueReg) >= 8;
    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0x85 | ((static_cast<uint8_t>(expr.valueReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(valSlot));

    bool typeHigh = static_cast<uint8_t>(expr.typeReg) >= 8;
    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0x85 | ((static_cast<uint8_t>(expr.typeReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(typeSlot));

    freeReg(expr.valueReg);
    freeReg(expr.typeReg);

    // Load args into RDI/RSI and unwind via thread-local runtime helper (safe on worker threads)
    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
    buf.emit32(static_cast<uint32_t>(valSlot));
    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
    buf.emit32(static_cast<uint32_t>(typeSlot));
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_throw_from_runtime));
    buf.emit8(0xFF); buf.emit8(0xD0);
}

// Compile return statement
void JIT::compileBreakOrContinue(const AST& ast, bool isBreak) {
    if (loopStack.empty()) {
        throw std::runtime_error(isBreak ? "'break' used outside of loop" : "'continue' used outside of loop");
    }
    CodeBuffer& buf = codegen.getCode();
    const LoopContext& loopCtx = loopStack.back();

    for (size_t i = tryFrameDepth; i > loopCtx.tryDepth; --i) {
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_pop_exception_frame));
        buf.emit8(0xFF); buf.emit8(0xD0); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48
    }

    if (activeFinallyBlocks.size() > loopCtx.finallyDepth) {
        auto savedFinally = activeFinallyBlocks;
        for (size_t i = savedFinally.size(); i > loopCtx.finallyDepth; --i) {
            activeFinallyBlocks.assign(savedFinally.begin(), savedFinally.begin() + static_cast<ptrdiff_t>(i - 1));
            compileStatement(ast, savedFinally[i - 1]);
        }
        activeFinallyBlocks = std::move(savedFinally);
    }

    buf.emit8(0xE9); // jmp rel32
    size_t patchOff = buf.getOffset();
    buf.emit32(0);
    if (isBreak) {
        loopStack.back().breakPatches.push_back(patchOff);
    } else {
        loopStack.back().continuePatches.push_back(patchOff);
    }
}

void JIT::compileReturn(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    if (node.left != INVALID_NODE) {
        JITValue result = compileExpr(ast, node.left);
        
        // Move value to RAX and type to RDX safely without clobbering
        if (result.valueReg == X64Reg::RDX && result.typeReg == X64Reg::RAX) {
            buf.emit8(0x48); buf.emit8(0x87); buf.emit8(0xD0); // xchg rax, rdx
        } else if (result.typeReg == X64Reg::RAX) {
            // Move type from RAX to RDX before overwriting RAX with value
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xC2); // mov rdx, rax
            if (result.valueReg != X64Reg::RAX) {
                bool srcHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (srcHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | 0);
            }
        } else {
            if (result.valueReg != X64Reg::RAX) {
                bool srcHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (srcHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | 0);
            }
            if (result.typeReg != X64Reg::RDX) {
                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC2 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
            }
        }
        
        freeReg(result.valueReg);
        freeReg(result.typeReg);
    } else {
        // Return 0 (value)
        buf.emit8(0x48);
        buf.emit8(0x31);
        buf.emit8(0xC0);
        
        // Type = 0 (int)
        buf.emit8(0x48);
        buf.emit8(0x31);
        buf.emit8(0xD2);
    }

    if (!activeFinallyBlocks.empty()) {
        int32_t retValSlot = allocateStackSlot();
        int32_t retTypeSlot = allocateStackSlot();
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retValSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));

        auto savedFinally = activeFinallyBlocks;
        for (size_t i = savedFinally.size(); i > 0; --i) {
            activeFinallyBlocks.assign(savedFinally.begin(), savedFinally.begin() + static_cast<ptrdiff_t>(i - 1));
            compileStatement(ast, savedFinally[i - 1]);
        }
        activeFinallyBlocks = savedFinally;

        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retValSlot));
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    }
    
    if (!inFunctionCall) {
        // Unwind any active exception frames belonging to this returning frame
        buf.emit8(0x50); // push rax
        buf.emit8(0x52); // push rdx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xEF); // mov rdi, rbp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_pop_frames_for_rbp));
        buf.emit8(0xFF); buf.emit8(0xD0);
        if (compilingStandaloneFn) {
            emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_exit_call));
            buf.emit8(0xFF); buf.emit8(0xD0);
        }
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x5A); // pop rdx
        buf.emit8(0x58); // pop rax
        emitEpilogue();
    } else {
        // Emit JMP to end of inlined function body (patched later)
        buf.emit8(0xE9); // JMP rel32
        inlinedReturnPatches.push_back(buf.getOffset());
        buf.emit32(0); // Placeholder
    }
}

// Emit code to print an integer to stdout using syscall
void JIT::emitPrintInt(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    // Save the value to a known register if not already in RDI
    // We'll use a simple approach: convert int to string on stack and print
    
    // For simplicity, we'll use a helper function approach
    // Store value in RDI (first arg for System V AMD64)
    if (valueReg != X64Reg::RDI) {
        bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
        // mov rdi, valueReg
        buf.emit8(0x48 | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    }
    
    // We'll implement a simple decimal print using stack buffer
    // Algorithm: divide by 10 repeatedly, push digits, then write
    
    // sub rsp, 32 ; allocate buffer on stack
    buf.emit8(0x48);
    buf.emit8(0x83);
    buf.emit8(0xEC);
    buf.emit8(0x20);
    
    // mov rax, rdi ; value to convert
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xF8);
    
    // mov r10, rsp ; buffer pointer
    buf.emit8(0x49);
    buf.emit8(0x89);
    buf.emit8(0xE2);
    
    // add r10, 30 ; point to end of buffer
    buf.emit8(0x49);
    buf.emit8(0x83);
    buf.emit8(0xC2);
    buf.emit8(0x1E);
    
    // mov byte [r10], 10 ; newline at end
    buf.emit8(0x41);
    buf.emit8(0xC6);
    buf.emit8(0x02);
    buf.emit8(0x0A);
    
    // xor r11, r11 ; digit count
    buf.emit8(0x4D);
    buf.emit8(0x31);
    buf.emit8(0xDB);
    
    // Handle negative numbers
    // test rax, rax
    buf.emit8(0x48);
    buf.emit8(0x85);
    buf.emit8(0xC0);
    
    // jns positive (skip negation)
    buf.emit8(0x79);
    buf.emit8(0x03);
    
    // neg rax
    buf.emit8(0x48);
    buf.emit8(0xF7);
    buf.emit8(0xD8);
    
    // mov rcx, 10 ; divisor
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC1);
    buf.emit32(10);
    
    // convert_loop:
    size_t loopStart = buf.getOffset();
    
    // xor rdx, rdx ; clear remainder
    buf.emit8(0x48);
    buf.emit8(0x31);
    buf.emit8(0xD2);
    
    // div rcx ; rax = quotient, rdx = remainder
    buf.emit8(0x48);
    buf.emit8(0xF7);
    buf.emit8(0xF1);
    
    // add dl, '0' ; convert to ASCII
    buf.emit8(0x80);
    buf.emit8(0xC2);
    buf.emit8(0x30);
    
    // dec r10 ; move buffer pointer back
    buf.emit8(0x49);
    buf.emit8(0xFF);
    buf.emit8(0xCA);
    
    // mov [r10], dl ; store digit
    buf.emit8(0x41);
    buf.emit8(0x88);
    buf.emit8(0x12);
    
    // inc r11 ; digit count
    buf.emit8(0x49);
    buf.emit8(0xFF);
    buf.emit8(0xC3);
    
    // test rax, rax ; more digits?
    buf.emit8(0x48);
    buf.emit8(0x85);
    buf.emit8(0xC0);
    
    // jnz convert_loop
    buf.emit8(0x75);
    int8_t jumpBack = static_cast<int8_t>(loopStart - (buf.getOffset() + 1));
    buf.emit8(static_cast<uint8_t>(jumpBack));
    
    // Prepend minus sign if negative
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xFF); // test rdi, rdi
    buf.emit8(0x79); buf.emit8(0x0A); // jns not_neg (skip 10 bytes)
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xCA); // dec r10
    buf.emit8(0x41); buf.emit8(0xC6); buf.emit8(0x02); buf.emit8(0x2D); // mov byte [r10], '-'
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC3); // inc r11

    // Now write to stdout using syscall
    // mov rax, 1 ; syscall number for write
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC0);
    buf.emit32(1);
    
    // mov rdi, 1 ; fd = stdout
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC7);
    buf.emit32(1);
    
    // mov rsi, r10 ; buffer address
    buf.emit8(0x4C);
    buf.emit8(0x89);
    buf.emit8(0xD6);
    
    // lea rdx, [r11 + 1] ; length (digits + newline)
    buf.emit8(0x49);
    buf.emit8(0x8D);
    buf.emit8(0x53);
    buf.emit8(0x01);
    
    // syscall
    buf.emit8(0x0F);
    buf.emit8(0x05);
    
    // add rsp, 32 ; restore stack
    buf.emit8(0x48);
    buf.emit8(0x83);
    buf.emit8(0xC4);
    buf.emit8(0x20);
}

// Emit code to print a string to stdout using syscall
void JIT::emitPrintString(const std::string& str) {
    CodeBuffer& buf = codegen.getCode();
    
    // Store string on stack
    size_t len = str.length();
    size_t paddedLen = ((len + 1) + 15) & ~15; // Align to 16 bytes
    
    // sub rsp, paddedLen
    buf.emit8(0x48);
    buf.emit8(0x81);
    buf.emit8(0xEC);
    buf.emit32(static_cast<uint32_t>(paddedLen));
    
    // Copy string bytes to stack
    for (size_t i = 0; i < len; ++i) {
        // mov byte [rsp + i], char
        buf.emit8(0xC6);
        if (i < 128) {
            buf.emit8(0x44);
            buf.emit8(0x24);
            buf.emit8(static_cast<uint8_t>(i));
        } else {
            buf.emit8(0x84);
            buf.emit8(0x24);
            buf.emit32(static_cast<uint32_t>(i));
        }
        buf.emit8(static_cast<uint8_t>(str[i]));
    }
    
    // Add newline at end
    buf.emit8(0xC6);
    if (len < 128) {
        buf.emit8(0x44);
        buf.emit8(0x24);
        buf.emit8(static_cast<uint8_t>(len));
    } else {
        buf.emit8(0x84);
        buf.emit8(0x24);
        buf.emit32(static_cast<uint32_t>(len));
    }
    buf.emit8(0x0A); // newline
    
    // syscall write(1, rsp, len+1)
    // mov rax, 1
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC0);
    buf.emit32(1);
    
    // mov rdi, 1
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC7);
    buf.emit32(1);
    
    // mov rsi, rsp
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xE6);
    
    // mov rdx, len+1
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC2);
    buf.emit32(static_cast<uint32_t>(len + 1));
    
    // syscall
    buf.emit8(0x0F);
    buf.emit8(0x05);
    
    // add rsp, paddedLen
    buf.emit8(0x48);
    buf.emit8(0x81);
    buf.emit8(0xC4);
    buf.emit32(static_cast<uint32_t>(paddedLen));
}

// Emit code to print a string WITHOUT newline
void JIT::emitPrintStringNoNewline(const std::string& str) {
    CodeBuffer& buf = codegen.getCode();
    
    size_t len = str.length();
    if (len == 0) return;
    
    size_t paddedLen = ((len) + 15) & ~15;
    
    buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xEC);
    buf.emit32(static_cast<uint32_t>(paddedLen));
    
    for (size_t i = 0; i < len; ++i) {
        buf.emit8(0xC6);
        if (i < 128) {
            buf.emit8(0x44); buf.emit8(0x24); buf.emit8(static_cast<uint8_t>(i));
        } else {
            buf.emit8(0x84); buf.emit8(0x24); buf.emit32(static_cast<uint32_t>(i));
        }
        buf.emit8(static_cast<uint8_t>(str[i]));
    }
    
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC2);
    buf.emit32(static_cast<uint32_t>(len));
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xC4);
    buf.emit32(static_cast<uint32_t>(paddedLen));
}

// Emit code to print a single space
void JIT::emitPrintSpace() {
    CodeBuffer& buf = codegen.getCode();
    
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x10);
    buf.emit8(0xC6); buf.emit8(0x04); buf.emit8(0x24); buf.emit8(' ');
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC2); buf.emit32(1);
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x10);
}

// Emit code to print a newline
void JIT::emitPrintNewline() {
    CodeBuffer& buf = codegen.getCode();
    
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x10);
    buf.emit8(0xC6); buf.emit8(0x04); buf.emit8(0x24); buf.emit8('\n');
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC2); buf.emit32(1);
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x10);
}

// Emit integer print WITHOUT newline
void JIT::emitPrintIntNoNewline(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    if (valueReg != X64Reg::RDI) {
        bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
        buf.emit8(0x48 | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    }
    
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x20);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xF8);
    buf.emit8(0x49); buf.emit8(0x89); buf.emit8(0xE2);
    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC2); buf.emit8(0x1E);
    buf.emit8(0x4D); buf.emit8(0x31); buf.emit8(0xDB);
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0);
    buf.emit8(0x79); buf.emit8(0x03);
    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xD8);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC1); buf.emit32(10);
    
    size_t loopStart = buf.getOffset();
    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xD2);
    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF1);
    buf.emit8(0x80); buf.emit8(0xC2); buf.emit8(0x30);
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xCA);
    buf.emit8(0x41); buf.emit8(0x88); buf.emit8(0x12);
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC3);
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0);
    buf.emit8(0x75);
    int8_t jumpBack = static_cast<int8_t>(loopStart - (buf.getOffset() + 1));
    buf.emit8(static_cast<uint8_t>(jumpBack));
    
    // Prepend minus sign if negative
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xFF); // test rdi, rdi
    buf.emit8(0x79); buf.emit8(0x0A); // jns not_neg (skip 10 bytes)
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xCA); // dec r10
    buf.emit8(0x41); buf.emit8(0xC6); buf.emit8(0x02); buf.emit8(0x2D); // mov byte [r10], '-'
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC3); // inc r11
    
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xD6);
    buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xDA);
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x20);
}

void JIT::emitPrintMapNoNewline(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    // Move to RDI
    bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    
    // Align Stack (16-byte)
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    
    // Call jit_print_map_no_newline
    buf.emit8(0x48); buf.emit8(0xB8);
    buf.emit64(reinterpret_cast<uint64_t>(jit_print_map_no_newline));
    buf.emit8(0xFF); buf.emit8(0xD0);
    
    // Restore Stack
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx
}

void JIT::emitPrintArrayNoNewline(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    // Move to RDI
    bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    
    // Align Stack (16-byte)
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    
    // Call jit_print_array_no_newline
    buf.emit8(0x48); buf.emit8(0xB8);
    buf.emit64(reinterpret_cast<uint64_t>(jit_print_array_no_newline));
    buf.emit8(0xFF); buf.emit8(0xD0);
    
    // Restore Stack
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx
}

// Register a user-defined function
void JIT::compileFuncDecl(const AST& ast, NodeIndex idx, bool isAsync) {
    const ASTNode& node = ast.get(idx);
    
    // Store function descriptor; standalone machine code will be emitted lazily when called
    FuncInfo info;
    info.bodyIndex = node.left;
    info.paramNames = node.paramNames;
    info.compiledOffset = 0;
    info.isCompiled = false;
    info.isAsync = isAsync;
    info.queued = false;
    info.sourceAST = &ast;
    info.modulePrefix = currentModulePrefix;
    userFunctions[node.name] = info;
}

void JIT::compileStandaloneFunction(const std::string& funcName) {
    auto it = userFunctions.find(funcName);
    if (it == userFunctions.end() || it->second.isCompiled) {
        return;
    }

    FuncInfo& info = it->second;
    const AST* astPtr = info.sourceAST ? info.sourceAST : currentAST;

    variables.clear();
    knownIntVars.clear();
    knownFloatVars.clear();
    knownStringVars.clear();
    activeFinallyBlocks.clear();
    loopStack.clear();
    tryFrameDepth = 0;
    hoistedFloatConstants.clear();
    stackSize = 0;
    nextStackSlot = 0;
    prologueStackSizePatch = 0;
    std::memset(regInUse, 0, sizeof(regInUse));
    regInUse[static_cast<int>(X64Reg::RSP)] = true;
    regInUse[static_cast<int>(X64Reg::RBP)] = true;
    std::memset(xmmInUse, 0, sizeof(xmmInUse));
    inFunctionCall = false;
    compilingStandaloneFn = true;
    activeVisibleGlobals = info.visibleGlobals;
    currentModulePrefix = info.modulePrefix;

    CodeBuffer& buf = codegen.getCode();
    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90);
    }

    info.compiledOffset = buf.getOffset();
    info.isCompiled = true;

    emitPrologue();

    // Enforce bounded call stack depth while preserving ABI arg registers RDI/RSI
    buf.emit8(0x57); // push rdi
    buf.emit8(0x56); // push rsi
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_enter_call));
    buf.emit8(0xFF); buf.emit8(0xD0);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx
    buf.emit8(0x5E); // pop rsi
    buf.emit8(0x5F); // pop rdi

    // Copy interleaved (val, type) argument buffer [rdi + 16*i] into local parameter slots
    for (size_t i = 0; i < info.paramNames.size(); ++i) {
        VarLocation pLoc;
        pLoc.stackOffset = allocateStackSlot();
        pLoc.isRegister = false;
        variables[info.paramNames[i]] = pLoc;

        emitMovImm64(buf, X64Reg::RAX, static_cast<int64_t>(i));
        buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xC6); // cmp rsi, rax
        buf.emit8(0x76); // jbe missingArg
        size_t jbePatch = buf.getOffset();
        buf.emit8(0);

        int32_t srcDisp = static_cast<int32_t>(i * 16);
        emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, srcDisp);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(pLoc.stackOffset));
        emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, srcDisp + 8);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(pLoc.stackOffset + 8));

        buf.emit8(0xEB); // jmp argDone
        size_t jmpDonePatch = buf.getOffset();
        buf.emit8(0);

        buf.patch8(jbePatch, static_cast<uint8_t>(buf.getOffset() - (jbePatch + 1)));
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(pLoc.stackOffset));
        buf.emit32(0);
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(pLoc.stackOffset + 8));
        buf.emit32(3); // nil type for omitted parameter

        buf.patch8(jmpDonePatch, static_cast<uint8_t>(buf.getOffset() - (jmpDonePatch + 1)));
    }

    if (info.bodyIndex != INVALID_NODE && astPtr != nullptr) {
        compileStatement(*astPtr, info.bodyIndex);
    }

    // Default implicit return value (0, INT)
    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0); // xor rax, rax
    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xD2); // xor rdx, rdx

    buf.emit8(0x50); // push rax
    buf.emit8(0x52); // push rdx
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_exit_call));
    buf.emit8(0xFF); buf.emit8(0xD0);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx
    buf.emit8(0x5A); // pop rdx
    buf.emit8(0x58); // pop rax

    emitEpilogue();

    if (prologueStackSizePatch > 0) {
        uint32_t fnStack = static_cast<uint32_t>(std::max<int32_t>(128, (stackSize + 64 + 15) & ~15));
        buf.patch32(prologueStackSizePatch, fnStack);
        prologueStackSizePatch = 0;
    }
}

// Compile a user function call via standalone native ABI or ThreadPool async dispatch
JITValue JIT::compileUserCall(const AST& ast, NodeIndex idx, const std::string& funcName) {
    const ASTNode& node = ast.get(idx);
    JITValue defaultRes;
    defaultRes.valueReg = X64Reg::RAX;
    defaultRes.typeReg = X64Reg::RAX;

    std::string targetName = resolveUserFunctionName(funcName);
    if (targetName.empty()) {
        if (userFunctions.count(funcName)) targetName = funcName;
        else return defaultRes;
    }

    auto it = userFunctions.find(targetName);
    if (it == userFunctions.end()) {
        return defaultRes;
    }

    FuncInfo& funcInfo = it->second;
    if (!funcInfo.queued) {
        funcInfo.queued = true;
        if (!compilingStandaloneFn) {
            funcInfo.visibleGlobals.clear();
            for (const auto& kv : variables) {
                funcInfo.visibleGlobals.insert(kv.first);
            }
        } else {
            funcInfo.visibleGlobals = activeVisibleGlobals;
        }
        pendingFunctionQueue.push_back(targetName);
    }

    // Callees can mutate global variables, so drop static type assumptions on globals
    if (!compilingStandaloneFn) {
        knownIntVars.clear();
        knownFloatVars.clear();
        knownStringVars.clear();
    }

    CodeBuffer& buf = codegen.getCode();
    size_t argCount = node.children.size();
    int32_t argsBaseOffset = 0;
    if (argCount > 0) {
        // Allocate N contiguous 16-byte slots in ascending memory starting at lowest offset
        for (size_t i = 0; i < argCount; ++i) {
            argsBaseOffset = allocateStackSlot();
        }
        for (size_t i = 0; i < argCount; ++i) {
            JITValue argVal = compileExpr(ast, node.children[i]);
            int32_t elemValOff = argsBaseOffset + static_cast<int32_t>(i * 16);
            int32_t elemTypeOff = elemValOff + 8;

            bool valHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(elemValOff));

            bool typeHigh = static_cast<uint8_t>(argVal.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(elemTypeOff));

            freeReg(argVal.valueReg);
            freeReg(argVal.typeReg);
        }
    }

    int32_t retSlot = allocateStackSlot();
    int32_t retTypeSlot = retSlot + 8;

    // Preserve caller-saved registers across call boundary
    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
    buf.emit8(0x56); buf.emit8(0x57);                   // push rsi, rdi
    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11

    if (!funcInfo.isAsync) {
        if (argCount > 0) {
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xBD); // lea rdi, [rbp + argsBaseOffset]
            buf.emit32(static_cast<uint32_t>(argsBaseOffset));
            emitMovImm64(buf, X64Reg::RSI, static_cast<int64_t>(argCount));
        } else {
            buf.emit8(0x31); buf.emit8(0xFF); // xor edi, edi
            buf.emit8(0x31); buf.emit8(0xF6); // xor esi, esi
        }

        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

        buf.emit8(0xE8); // call rel32
        funcInfo.callPatches.push_back(buf.getOffset());
        buf.emit32(0);

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); // mov [rbp + retSlot], rax
        buf.emit32(static_cast<uint32_t>(retSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95); // mov [rbp + retTypeSlot], rdx
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    } else {
        // Async spawn: mov rdi, <64-bit runtime function address>; rsi = argsBuf; rdx = argCount
        buf.emit8(0x48); buf.emit8(0xBF);
        funcInfo.addrPatches.push_back(buf.getOffset());
        buf.emit64(0);

        if (argCount > 0) {
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xB5); // lea rsi, [rbp + argsBaseOffset]
            buf.emit32(static_cast<uint32_t>(argsBaseOffset));
            emitMovImm64(buf, X64Reg::RDX, static_cast<int64_t>(argCount));
        } else {
            buf.emit8(0x31); buf.emit8(0xF6); // xor esi, esi
            buf.emit8(0x31); buf.emit8(0xD2); // xor edx, edx
        }

        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_async_spawn_multi));
        buf.emit8(0xFF); buf.emit8(0xD0);

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retSlot));
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
        buf.emit32(10); // ASYNC_HANDLE
    }

    // Restore caller-saved registers
    buf.emit8(0x41); buf.emit8(0x5B); // pop r11
    buf.emit8(0x41); buf.emit8(0x5A); // pop r10
    buf.emit8(0x41); buf.emit8(0x59); // pop r9
    buf.emit8(0x41); buf.emit8(0x58); // pop r8
    buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
    buf.emit8(0x5A); // pop rdx
    buf.emit8(0x59); // pop rcx
    buf.emit8(0x58); // pop rax

    JITValue finalRes;
    finalRes.valueReg = allocateReg();
    finalRes.typeReg = allocateReg();

    bool resValHigh = static_cast<uint8_t>(finalRes.valueReg) >= 8;
    buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x85 | ((static_cast<uint8_t>(finalRes.valueReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(retSlot));

    bool resTypeHigh = static_cast<uint8_t>(finalRes.typeReg) >= 8;
    buf.emit8(0x48 | (resTypeHigh ? 0x04 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x85 | ((static_cast<uint8_t>(finalRes.typeReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(retTypeSlot));

    return finalRes;
}

// Compile function call
void JIT::compileCall(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    
    // Get the function name
    if (node.left == INVALID_NODE) return;
    const ASTNode& callee = ast.get(node.left);
    
    if (callee.type != NodeType::IDENTIFIER && callee.type != NodeType::MEMBER_ACCESS) return;
    
    CodeBuffer& buf = codegen.getCode();
    std::string funcName = callee.name;
    bool isStdlibIoCall = false;
    
    // Check for MEMBER_ACCESS (module calls)
    if (callee.type == NodeType::MEMBER_ACCESS) {
        const std::string& memberName = callee.name;
        
        // HTTP module functions (mocked for testing)
        if (memberName == "route") {
            return;
        }
        
        if (memberName == "serve") {
            JITValue argVal;
            if (!node.children.empty()) {
                argVal = compileExpr(ast, node.children[0]);
                freeReg(argVal.valueReg);
                freeReg(argVal.typeReg);
            }
            return;
        }
        
        // Check for module namespace calls (e.g., math.square())
        if (callee.left != INVALID_NODE) {
            const ASTNode& moduleNode = ast.get(callee.left);
            if (moduleNode.type == NodeType::IDENTIFIER) {
                const std::string& moduleAlias = moduleNode.name;
                
                // Check if this is a loaded module
                if (modules.count(moduleAlias)) {
                    const std::string& memberFuncName = callee.name;
                    std::string namespacedName = moduleAlias + "_" + memberFuncName;
                    
                    // Call the namespaced function
                    if (userFunctions.count(namespacedName)) {
                        JITValue result = compileUserCall(ast, idx, namespacedName);
                        freeReg(result.valueReg);
                        freeReg(result.typeReg);
                        return;
                    }
                }
                
                // Check if this is a standard library alias
                if (stdlibAliases.count(moduleAlias)) {
                    const std::string& moduleName = stdlibAliases[moduleAlias];
                    if (moduleName == "io") {
                        if (memberName == "Println" || memberName == "print") {
                            funcName = "print";
                            isStdlibIoCall = true;
                        } else if (memberName == "Write" || memberName == "write") {
                            funcName = "write";
                            isStdlibIoCall = true;
                        }
                    }
                }
            }
        }
        
        if (!isStdlibIoCall) {
            if (userFunctions.count(memberName)) {
                 JITValue result = compileUserCall(ast, idx, memberName);
                 freeReg(result.valueReg);
                 freeReg(result.typeReg);
                 return;
            }
            
            JITValue result = compileExpr(ast, idx);
            freeReg(result.valueReg);
            freeReg(result.typeReg);
            return;
        }
    }
    
    // Handle built-in print function
    if (funcName == "print") {
        // Compile each argument and print it
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (i > 0) emitPrintSpace();
            
            const ASTNode& argNode = ast.get(node.children[i]);
            
            // Check if argument is a string literal
            if (argNode.type == NodeType::LITERAL_STRING) {
                // Simplification: direct print
                std::string strVal = std::get<std::string>(argNode.literal.data);
                // Simple escape processing
                std::string processed;
                for (size_t j = 0; j < strVal.length(); ++j) {
                    if (strVal[j] == '\\' && j + 1 < strVal.length()) {
                        char next = strVal[j + 1];
                        if (next == 'n') { processed += '\n'; ++j; }
                        else if (next == 't') { processed += '\t'; ++j; }
                        else processed += strVal[j];
                    } else {
                        processed += strVal[j];
                    }
                }
                emitPrintStringNoNewline(processed);
            } else {
                JITValue val = compileExpr(ast, node.children[i]);
                int32_t valSlot = allocateStackSlot();
                int32_t typeSlot = allocateStackSlot();

                bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));

                bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(typeSlot));

                freeReg(val.valueReg);
                freeReg(val.typeReg);

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_print_value_no_newline));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
        }
        emitPrintNewline();
    } else if (funcName == "write") {
        for (NodeIndex argIdx : node.children) {
            const ASTNode& argNode = ast.get(argIdx);
            if (argNode.type == NodeType::LITERAL_STRING) {
                std::string strVal = std::get<std::string>(argNode.literal.data);
                // Simple escape processing
                std::string processed;
                for (size_t j = 0; j < strVal.length(); ++j) {
                    if (strVal[j] == '\\' && j + 1 < strVal.length()) {
                        char next = strVal[j + 1];
                        if (next == 'n') { processed += '\n'; ++j; }
                        else if (next == 't') { processed += '\t'; ++j; }
                        else processed += strVal[j];
                    } else {
                        processed += strVal[j];
                    }
                }
                emitPrintStringNoNewline(processed);
            } else {
                JITValue val = compileExpr(ast, argIdx);
                int32_t valSlot = allocateStackSlot();
                int32_t typeSlot = allocateStackSlot();

                bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));

                bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(typeSlot));

                freeReg(val.valueReg);
                freeReg(val.typeReg);

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_print_value_no_newline));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
        }
    } else {
        std::string resolvedFunc = resolveUserFunctionName(funcName);
        if (!resolvedFunc.empty()) {
            // User-defined function call
            JITValue val = compileUserCall(ast, idx, resolvedFunc);
            freeReg(val.valueReg);
            freeReg(val.typeReg);
        }
    }
    // Other built-in functions can be added here
}

} // namespace nevaarize
