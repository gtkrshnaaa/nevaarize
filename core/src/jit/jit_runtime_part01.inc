#include "jit_internal.hpp"
#include "crash_report.hpp"
namespace { thread_local std::string g_jitRecoveredExceptionMessage; }
std::string jitTakeRecoveredExceptionMessage() { std::string out; out.swap(g_jitRecoveredExceptionMessage); return out; }
#include "diagnostics.hpp"
#include "thread_stack.hpp"
#include "vectorOps.hpp"
#include "numeric_text.hpp"
#include "console.hpp"
#include "stdio_io.hpp"
#include "code_layout.hpp"
#include <algorithm>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <ucontext.h>

thread_local bool in_jit_execution = false;
thread_local sigjmp_buf jit_recovery_env;

// Recursion depth guard per execution thread (scaled dynamically from thread stack bounds)
thread_local int64_t jit_call_depth = 0;
thread_local int64_t jit_dynamic_max_depth = JIT_DEFAULT_MAX_CALL_DEPTH;
thread_local uintptr_t jit_stack_limit_low = 0;
thread_local bool jit_recovery_available = false;
thread_local bool jit_stack_bounds_initialized = false;
thread_local bool jit_trap_captured = false;
thread_local int jit_trap_signal = 0;
thread_local uintptr_t jit_trap_rip = 0;
thread_local uintptr_t jit_trap_rsp = 0;
thread_local std::string jit_async_diagnostic_trace;
thread_local std::string jit_pending_diagnostic_trace;

NEVAARIZE_HOT_CODE void jit_init_thread_stack_bounds() {
    if (jit_stack_bounds_initialized) return;
    jit_stack_bounds_initialized = true;
    size_t configuredDepth = nevaarize::parseSizeEnv("NEVAARIZE_MAX_CALL_DEPTH", 0);
    if (configuredDepth > 0 && configuredDepth <= static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        jit_dynamic_max_depth = static_cast<int64_t>(configuredDepth);
    } else {
        jit_dynamic_max_depth = JIT_DEFAULT_MAX_CALL_DEPTH;
    }
    jit_stack_limit_low = 0;
    void* stackAddr = nullptr;
    size_t stackSize = 0;
    if (nevaarize::queryCurrentThreadStack(stackAddr, stackSize) && stackAddr != nullptr && stackSize > 0) {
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
        if (configuredDepth == 0) {
            jit_dynamic_max_depth = static_cast<int64_t>(std::max<size_t>(1, usable / kFrameEstimate));
        }
    }
}

// Hardware trap handler
extern "C" void nevaarize_hardware_trap_handler(int sig, siginfo_t *si, void *rawContext) {
    if (in_jit_execution || jit_recovery_available) {
        jit_trap_captured = true;
        jit_trap_signal = sig;
        jit_trap_rip = 0;
        jit_trap_rsp = 0;
        if (rawContext != nullptr) {
            const auto* uc = static_cast<const ucontext_t*>(rawContext);
            jit_trap_rip = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
            jit_trap_rsp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]);
        }
        siglongjmp(jit_recovery_env, 1);
    }
    nevaarize::console::err << "\n[Nevaarize Core Panic] Fatal hardware trap " << sig
                             << " at " << (si ? si->si_addr : nullptr) << "\n";
    std::abort();
}

extern "C" [[noreturn]] void jit_raise_member_access_error() {
    JITExecutionGuard guard;
    jit_raise_runtime_error("Member access target is not a struct");
}

extern "C" [[noreturn]] void jit_raise_index_access_error() {
    JITExecutionGuard guard;
    jit_raise_runtime_error("Index access requires array or map");
}

extern "C" [[noreturn]] void jit_raise_index_assign_error() {
    JITExecutionGuard guard;
    jit_raise_runtime_error("Index assignment requires array or map");
}

extern "C" [[noreturn]] void jit_raise_length_access_error() {
    JITExecutionGuard guard;
    jit_raise_runtime_error("Length property requires array, map, or string");
}

extern "C" [[noreturn]] void jit_raise_runtime_error(const char* message) {
    if (in_jit_execution || jit_recovery_available) {
        void* err = jit_alloc_immortal_string(message ? message : "Runtime error");
        jit_throw_from_runtime(reinterpret_cast<int64_t>(err), err ? 4 : 3);
    }
    throw std::runtime_error(message ? message : "Runtime error");
}

extern "C" void jit_check_typed_boundary(int64_t expectedKind, int64_t actualTypeTag) {
    // TypeKind enum values (G005 + G006):
    // 0=UNKNOWN, 1=INT(0), 2=FLOAT(1), 3=BOOL(2), 4=STRING(4), 5=ANY,
    // 6=ARRAY(5), 7=MAP(6), 8=TASK(10), 9=FUNC(8), 10=STRUCT(7),
    // 11=VOID, 12=NIL(3), 13=I32(0), 14=U32(0), 15=U64(0), 16=F32(1), 17=BYTE(0),
    // 18=RESULT(5), 19=TUPLE(5), 20=ENUM(5)
    switch (expectedKind) {
        case 0: // UNKNOWN
        case 5: // ANY
        case 11: // VOID
            return;
        case 1: // INT
        case 13: // I32
        case 14: // U32
        case 15: // U64
        case 17: // BYTE
            if (actualTypeTag == 0) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected integer");
        case 2: // FLOAT (allow int widening)
        case 16: // F32
            if (actualTypeTag == 1 || actualTypeTag == 0) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected float");
        case 3: // BOOL
            if (actualTypeTag == 2) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected 'bool'");
        case 4: // STRING
            if (actualTypeTag == 4) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected 'string'");
        case 12: // NIL
            if (actualTypeTag == 3) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected 'nil'");
        case 6: // ARRAY
        case 18: // RESULT (3-slot array)
        case 19: // TUPLE (fixed array)
        case 20: // ENUM (tagged array)
            if (actualTypeTag == 5) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected array/composite");
        case 7: // MAP
            if (actualTypeTag == 6) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected 'map'");
        case 8: // TASK
            if (actualTypeTag == 10) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected 'task'");
        case 9: // FUNC
            if (actualTypeTag == 8) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected 'function'");
        case 10: // STRUCT
            if (actualTypeTag == 7) return;
            jit_raise_runtime_error("Runtime type boundary violation: expected struct");
        default:
            return;
    }
}

// Hardware trap initialization (called from main)
NEVAARIZE_HOT_CODE void setup_hardware_traps() {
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
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER; // Run on alternate stack without blocking mask restore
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
        nevaarize::console::out << nevaarize::stdio_io::formatDoubleFixed1(val);
    } else {
        nevaarize::console::out << nevaarize::stdio_io::formatDoubleDefault(val);
    }
    nevaarize::console::out << '\n';
    nevaarize::console::out.flush();
}

// Helper for JIT to call for float printing (no newline - for multiple args)
extern "C" void jit_print_double_no_newline(double val) {
    JITExecutionGuard guard;
    if (jit_is_whole_printable_double(val)) {
        nevaarize::console::out << nevaarize::stdio_io::formatDoubleFixed1(val);
    } else {
        nevaarize::console::out << nevaarize::stdio_io::formatDoubleDefault(val);
    }
    nevaarize::console::out.flush();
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
static bool jit_current_exception_is_stack_overflow() {
    if (current_exception_type != 4 || current_exception_val == 0) return false;
    JITString* str = reinterpret_cast<JITString*>(
        reinterpret_cast<char*>(current_exception_val) - offsetof(JITString, data));
    static constexpr const char kMessage[] = "Maximum call stack depth exceeded";
    return str->length == sizeof(kMessage) - 1 &&
           std::memcmp(str->data, kMessage, sizeof(kMessage) - 1) == 0;
}

static std::string jit_capture_current_trace() {
    uintptr_t stackMarker = reinterpret_cast<uintptr_t>(&stackMarker);
    auto& diagnostics = nevaarize::DiagnosticRegistry::instance();
    std::vector<nevaarize::RuntimeDiagnosticFrame> frames =
        diagnostics.captureStack(0, stackMarker);
    if (frames.empty()) return "";
    return diagnostics.formatTrace(frames);
}

extern "C" void jit_unhandled_exception() {
    JITExecutionGuard guard;
    bool stackOverflow = jit_current_exception_is_stack_overflow();
    if (current_async_task_env) {
        jit_async_diagnostic_trace.clear();
        if (!stackOverflow) jit_async_diagnostic_trace = jit_capture_current_trace();
        longjmp(*current_async_task_env, 1);
    }
    std::string unhandledExceptionValue;
    if (current_exception_type == 4 && current_exception_val != 0) {
        // String exception: print the message
        void* dataPtr = reinterpret_cast<void*>(current_exception_val);
        JITString* str = reinterpret_cast<JITString*>(
            reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
        std::string exceptionText(str->data, std::min<size_t>(str->length, 4096));
        exceptionText = nevaarize::crash_report::redactText(exceptionText);
        nevaarize::console::err << "Unhandled Exception: ";
        nevaarize::console::err.write(exceptionText.data(), exceptionText.size());
        nevaarize::console::err << nevaarize::console::endl;
        unhandledExceptionValue = exceptionText;
    } else if (current_exception_type == 0) {
        nevaarize::console::err << "Unhandled Exception: " << current_exception_val << nevaarize::console::endl;
    } else {
        nevaarize::console::err << "Unhandled Exception (type=" << current_exception_type
                  << ", value=" << current_exception_val << ")" << nevaarize::console::endl;
    }
    if (!stackOverflow) {
        if (!jit_pending_diagnostic_trace.empty()) {
            nevaarize::console::err << jit_pending_diagnostic_trace;
            jit_pending_diagnostic_trace.clear();
        }
        std::string trace = jit_capture_current_trace();
        if (!trace.empty()) nevaarize::console::err << trace;
    } else {
        jit_pending_diagnostic_trace.clear();
    }
    std::string message = "Unhandled Nevaarize exception";
    if (!unhandledExceptionValue.empty()) {
        message += ": " + nevaarize::crash_report::redactText(unhandledExceptionValue);
    }
    if (jit_recovery_available) {
        g_jitRecoveredExceptionMessage = message;
        std::string().swap(message);
        std::string().swap(unhandledExceptionValue);
        siglongjmp(jit_recovery_env, 2);
    }
    throw std::runtime_error(message);
}

/**
 * Throw exception into active JIT frame or unhandled handler.
 */
extern "C" [[noreturn]] void jit_throw_from_runtime(int64_t val, int64_t type) {
    current_exception_val = val;
    current_exception_type = type;
    in_jit_execution = true;
    if (current_exception_frame) {
        void* framePtr = current_exception_frame;
        void* prevFrame = *reinterpret_cast<void**>(framePtr);
        void* catchRip = *reinterpret_cast<void**>(static_cast<char*>(framePtr) + 8);
        void* savedRbp = *reinterpret_cast<void**>(static_cast<char*>(framePtr) + 16);
        void* savedRsp = *reinterpret_cast<void**>(static_cast<char*>(framePtr) + 24);
        int64_t savedDepth = *reinterpret_cast<int64_t*>(static_cast<char*>(framePtr) + 32);
        
        jit_call_depth = savedDepth;
        current_exception_frame = prevFrame;
        nevaarize::nvaGcRuntimeGuardDepth = 0;
        jitGC.unwindPreciseFramesTo(savedRbp);
        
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
    jit_pending_diagnostic_trace.clear();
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
        nevaarize::console::out << "nil";
        nevaarize::console::out.flush();
        return;
    }
    JITString* str = reinterpret_cast<JITString*>(
        reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
    nevaarize::console::out << std::string(str->data, str->length);
    nevaarize::console::out.flush();
}

extern "C" void jit_debug_value_type(int64_t value, int64_t type) {
    JITExecutionGuard guard;
    nevaarize::console::out << "DEBUG_JIT: value="
        << nevaarize::stdio_io::formatHex64(static_cast<uint64_t>(value))
        << " type=" << type << nevaarize::console::endl;
}

// Recursive container renderer. Guards against cycles so mutable containers
// containing themselves never recurse forever; depth and element budgets are
// configurable instead of hidden constants.
static size_t jit_render_limit(const char* envName) {
    return nevaarize::parseSizeEnv(envName, 0);
}

static void jit_render_typed_value(int64_t val, int64_t type, size_t depth,
                                   size_t containerCap, std::unordered_set<uint64_t>& active);

static void jit_render_container(int64_t val, int64_t type, size_t depth,
                                 size_t containerCap, std::unordered_set<uint64_t>& active) {
    void* dataPtr = reinterpret_cast<void*>(static_cast<intptr_t>(val));
    if (!dataPtr) {
        nevaarize::console::out << "nil";
        return;
    }
    size_t maxDepth = jit_render_limit("NEVAARIZE_RENDER_MAX_DEPTH");
    if (maxDepth != 0 && depth >= maxDepth) {
        nevaarize::console::out << (type == 5 ? "[...]" : "{...}");
        return;
    }
    uint64_t cycleKey = static_cast<uint64_t>(val) ^ (static_cast<uint64_t>(type) << 56);
    if (!active.insert(cycleKey).second) {
        nevaarize::console::out << (type == 5 ? "[...]" : "{...}");
        return;
    }

    if (type == 5) {
        JITArray* arr = jit_array_from_data_checked(dataPtr);
        if (!arr) {
            nevaarize::console::out << "[Array at " << dataPtr << "]";
            active.erase(cycleKey);
            return;
        }
        int64_t size = arr->size > 0 ? arr->size : 0;
        nevaarize::console::out << "[";
        for (int64_t i = 0; i < size; ++i) {
            if (i > 0) nevaarize::console::out << ", ";
            if (containerCap > 0 && static_cast<size_t>(i) >= containerCap) {
                nevaarize::console::out << "... " << (size - i) << " more";
                break;
            }
            jit_render_typed_value(jit_array_load_value(arr, i), static_cast<int64_t>(jit_array_elem_type(arr, i)),
                                   depth + 1, containerCap, active);
        }
        nevaarize::console::out << "]";
        active.erase(cycleKey);
        return;
    }

    JITMap* map = jit_map_from_entries_checked(dataPtr);
    if (!map) {
        nevaarize::console::out << "[Map at " << dataPtr << "]";
        active.erase(cycleKey);
        return;
    }
    nevaarize::console::out << "{";
    bool first = true;
    size_t emitted = 0;
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state != 1) continue;
        if (containerCap > 0 && emitted >= containerCap) {
            nevaarize::console::out << ", ...";
            break;
        }
        if (!first) nevaarize::console::out << ", ";
        first = false;
        ++emitted;
        jit_render_typed_value(map->entries[i].key,
                               static_cast<int64_t>(map->entries[i].keyType),
                               depth + 1, containerCap, active);
        nevaarize::console::out << ": ";
        jit_render_typed_value(map->entries[i].value,
                               static_cast<int64_t>(map->entries[i].valType),
                               depth + 1, containerCap, active);
    }
    nevaarize::console::out << "}";
    active.erase(cycleKey);
}

static void jit_render_typed_value(int64_t val, int64_t type, size_t depth,
                                   size_t containerCap, std::unordered_set<uint64_t>& active) {
    switch (type) {
        case 0:
            nevaarize::console::out << val;
            return;
        case 1: {
            double d = 0.0;
            std::memcpy(&d, &val, sizeof(d));
            if (jit_is_whole_printable_double(d)) {
                nevaarize::console::out << nevaarize::stdio_io::formatDoubleFixed1(d);
            } else {
                nevaarize::console::out << nevaarize::stdio_io::formatDoubleDefault(d);
            }
            return;
        }
        case 2:
            nevaarize::console::out << (val ? 1 : 0);
            return;
        case 3:
            nevaarize::console::out << "nil";
            return;
        case 4: {
            void* dataPtr = reinterpret_cast<void*>(static_cast<intptr_t>(val));
            if (!dataPtr) {
                nevaarize::console::out << "nil";
                return;
            }
            JITString* str = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
            if (str->magic == JIT_STRING_MAGIC && str->length > 0) {
                nevaarize::console::out.write(str->data, static_cast<size_t>(str->length));
            }
            return;
        }
        case 5:
        case 6:
            jit_render_container(val, type, depth, containerCap, active);
            return;
        case 7: {
            void* dataPtr = reinterpret_cast<void*>(static_cast<intptr_t>(val));
            if (!dataPtr) {
                nevaarize::console::out << "nil";
            } else {
                nevaarize::console::out << "[Struct at " << dataPtr << "]";
            }
            return;
        }
        default:
            nevaarize::console::out << val;
            return;
    }
}

static void jit_render_top(int64_t val, int64_t type) {
    std::unordered_set<uint64_t> active;
    size_t cap = jit_render_limit("NEVAARIZE_RENDER_MAX_ELEMENTS");
    jit_render_container(val, type, 0, cap, active);
}

extern "C" void jit_print_map_no_newline(void* dataPtr) {
    JITExecutionGuard guard;
    jit_render_top(reinterpret_cast<int64_t>(reinterpret_cast<intptr_t>(dataPtr)), 6);
    nevaarize::console::out.flush();
}

extern "C" void jit_print_array_no_newline(void* dataPtr) {
    JITExecutionGuard guard;
    jit_render_top(reinterpret_cast<int64_t>(reinterpret_cast<intptr_t>(dataPtr)), 5);
    nevaarize::console::out.flush();
}


// Thread-local garbage collector instance for JIT heap allocations
// Ensures memory isolation and eliminates race conditions during async execution
namespace nevaarize {
alignas(GarbageCollector) thread_local unsigned char jitGCStorageBytes[sizeof(GarbageCollector)];
thread_local bool jitGCStorageActive = false;

NEVAARIZE_HOT_CODE void releaseThreadGC() {
    if (!jitGCStorageActive) return;
    reinterpret_cast<GarbageCollector*>(jitGCStorageBytes)->~GarbageCollector();
    jitGCStorageActive = false;
}
}

extern "C" NEVAARIZE_HOT_CODE void jit_gc_frame_push(void* rbp, int64_t bytes) {
    jitGC.pushPreciseFrame(rbp, bytes > 0 ? static_cast<size_t>(bytes) : 0);
}

extern "C" NEVAARIZE_HOT_CODE void jit_gc_frame_pop_rbp(void* rbp) {
    jitGC.popPreciseFrame(rbp);
}

extern "C" NEVAARIZE_HOT_CODE void jit_gc_scope_enter(void* ownerRbp) {
    jitGC.enterAllocationScope(ownerRbp);
}

int64_t jit_safepoint_flag_tls_offset() {
    uintptr_t address = reinterpret_cast<uintptr_t>(&nevaarize::nvaSafepointFlag);
    uintptr_t threadPointer = reinterpret_cast<uintptr_t>(__builtin_thread_pointer());
    return static_cast<int64_t>(address - threadPointer);
}

extern "C" void jit_gc_safepoint_impl(const uintptr_t* regs, int64_t count) {
    bool prevInJit = in_jit_execution;
    in_jit_execution = false;
    try {
        if (jitGC.shouldCollectAtSafepoint()) {
            nevaarize::nvaSafepointFlag = 0;
            jitGC.safepoint(regs, count > 0 ? static_cast<size_t>(count) : 0);
        } else if (nevaarize::nvaGcRuntimeGuardDepth == 0 && !jitGC.isGCLocked()) {
            if (jitGC.inAllocationScope()) jitGC.deferSafepoint();
            nevaarize::nvaSafepointFlag = 0;
        }
    } catch (...) {
        in_jit_execution = prevInJit;
        throw;
    }
    in_jit_execution = prevInJit;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void jit_gc_alloc_failed(size_t bytes, const char* context) {
    char message[192];
    size_t pos = 0;
    auto append = [&](const char* text) {
        while (*text && pos + 1 < sizeof(message)) message[pos++] = *text++;
    };
    char digits[24];
    size_t digitCount = 0;
    size_t value = bytes;
    do {
        digits[digitCount++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value != 0);
    append("Out of memory while allocating ");
    append(context ? context : "runtime value");
    append(" (");
    while (digitCount > 0 && pos + 1 < sizeof(message)) message[pos++] = digits[--digitCount];
    append(" bytes)");
    message[pos] = '\0';
    jit_raise_runtime_error(message);
}

static NEVAARIZE_HOT_CODE void* jit_gc_alloc(size_t bytes, const char* context) {
    void* mem = jitGC.allocate(bytes);
    if (!mem) {
        jit_gc_alloc_failed(bytes, context);
    }
    return mem;
}

static void appendTypedText(int64_t val, int64_t type, std::string& out, int depth,
                            std::unordered_set<uint64_t>& active) {
    if (depth > 128) {
        out += "...";
        return;
    }
    switch (type) {
        case 0:
            out += nevaarize::formatDecimal(val);
            return;
        case 1: {
            double d = 0.0;
            std::memcpy(&d, &val, sizeof(d));
            if (jit_is_whole_printable_double(d)) {
                out += nevaarize::stdio_io::formatDoubleFixed1(d);
            } else {
                out += nevaarize::stdio_io::formatDoubleDefault(d);
            }
            return;
        }
        case 2:
            out += (val != 0) ? "true" : "false";
            return;
        case 3:
            out += "nil";
            return;
        case 4: {
            uint64_t u = static_cast<uint64_t>(val);
            if (!val || !jit_is_tracked_heap_ptr(u, offsetof(JITString, data))) {
                out += "";
                return;
            }
            const JITString* s = reinterpret_cast<const JITString*>(
                static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(val))) - offsetof(JITString, data));
            if (s->magic != JIT_STRING_MAGIC || s->length < 0) {
                out += "";
                return;
            }
            out.append(s->data, static_cast<size_t>(s->length));
            return;
        }
        case 5:
        case 6:
        case 7: {
            if (val == 0) {
                out += "nil";
                return;
            }
            uint64_t key = static_cast<uint64_t>(val) ^ (static_cast<uint64_t>(type) << 56);
            if (active.count(key)) {
                out += "...";
                return;
            }
            active.insert(key);
            if (type == 5) {
                const JITArray* arr = jit_array_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(val)));
                if (!arr) {
                    out += "[Array]";
                } else {
                    out += "[";
                    for (int64_t i = 0; i < arr->size; ++i) {
                        if (i > 0) out += ", ";
                        appendTypedText(jit_array_load_value(arr, i), jit_array_elem_type(arr, i), out, depth + 1, active);
                    }
                    out += "]";
                }
            } else if (type == 6) {
                const JITMap* map = jit_map_from_entries_checked(reinterpret_cast<void*>(static_cast<intptr_t>(val)));
                if (!map) {
                    out += "{Map}";
                } else {
                    out += "{";
                    bool first = true;
                    for (int64_t i = 0; i < map->capacity; ++i) {
                        if (map->entries[i].state != 1) continue;
                        if (!first) out += ", ";
                        first = false;
                        appendTypedText(map->entries[i].key, map->entries[i].keyType, out, depth + 1, active);
                        out += ": ";
                        appendTypedText(map->entries[i].value, map->entries[i].valType, out, depth + 1, active);
                    }
                    out += "}";
                }
            } else {
                const JITStruct* st = reinterpret_cast<const JITStruct*>(
                    static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(val))) - offsetof(JITStruct, fields));
                if (!st || st->magic != JIT_STRUCT_MAGIC) {
                    out += "[Struct]";
                } else {
                    out += "[Struct]";
                }
            }
            active.erase(key);
            return;
        }
        default:
            out += nevaarize::formatDecimal(val);
            return;
    }
}

extern "C" int64_t jit_float_to_int_mod(int64_t bits, int64_t divisor) {
    JITExecutionGuard guard;
    double d = 0.0;
    std::memcpy(&d, &bits, sizeof(d));
    if (!std::isfinite(d) || d >= 9223372036854775808.0 || d < -9223372036854775808.0) {
        jit_raise_runtime_error("Cannot convert non-finite or out-of-range float to int");
    }
    if (divisor <= 0) jit_raise_runtime_error("Invalid modulo divisor");
    return static_cast<int64_t>(d) % divisor;
}

extern "C" JITValueResult jit_value_to_int(int64_t val, int64_t type) {
    JITExecutionGuard guard;
    int64_t result = 0;
    const char* error = nullptr;
    switch (type) {
        case 0:
            result = val;
            break;
        case 1: {
            double d = 0.0;
            std::memcpy(&d, &val, sizeof(d));
            if (!std::isfinite(d) || d >= 9223372036854775808.0 || d < -9223372036854775808.0) {
                error = "Cannot convert non-finite or out-of-range float to int";
            } else {
                result = static_cast<int64_t>(d);
            }
            break;
        }
        case 2:
            result = val ? 1 : 0;
            break;
        case 3:
            error = "Cannot convert nil to int";
            break;
        case 4: {
            const char* data = nullptr;
            size_t length = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(val)), data, length);
            if (!data || length == 0) {
                error = "Cannot convert empty or invalid string to int";
                break;
            }
            std::string text(data, length);
            int64_t parsed = 0;
            if (!nevaarize::parseSignedDecimal(text, parsed)) {
                error = "Invalid integer string";
            } else {
                result = parsed;
            }
            break;
        }
        default:
            error = "Unsupported value type for int conversion";
            break;
    }
    if (error) {
        jit_raise_runtime_error(error);
    }
    return {reinterpret_cast<void*>(static_cast<intptr_t>(result)), 0};
}

