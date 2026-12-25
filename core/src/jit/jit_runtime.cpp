#include "jit_internal.hpp"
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
    if (current_exception_type == 4 && current_exception_val != 0) {
        // String exception: print the message
        void* dataPtr = reinterpret_cast<void*>(current_exception_val);
        JITString* str = reinterpret_cast<JITString*>(
            reinterpret_cast<char*>(dataPtr) - offsetof(JITString, data));
        nevaarize::console::err << "Unhandled Exception: ";
        nevaarize::console::err.write(str->data, str->length);
        nevaarize::console::err << nevaarize::console::endl;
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
    if (jit_recovery_available) {
        siglongjmp(jit_recovery_env, 2);
    }
    throw std::runtime_error("Unhandled Nevaarize exception");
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
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            result = std::move(completed);
            done.store(true, std::memory_order_release);
        }
        stateCv.notify_all();
    }

    ~JITTask() {
        std::lock_guard<std::mutex> lock(arenaMutex);
        nevaarize::SharedMemoryRegion::instance().freeTrackedBatch(sharedBlocks);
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

static std::shared_ptr<JITTask> lookup_task(void* ptr) {
    return TaskRegistry::instance().lookup(ptr);
}

static bool is_valid_task(void* ptr) {
    return lookup_task(ptr) != nullptr;
}


template <typename AllocFn>
static void* cloneStringWithAllocator(const char* str, AllocFn&& allocFn) {
    if (!str) return nullptr;
    size_t len = std::strlen(str);
    if (len >= (1ull << 62)) return nullptr;
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(len));
    void* mem = allocFn(totalBytes);
    if (!mem) return nullptr;
    JITString* s = reinterpret_cast<JITString*>(mem);
    s->magic = JIT_STRING_MAGIC;
    s->padding = 0;
    s->capacity = static_cast<int64_t>(len);
    s->length = static_cast<int64_t>(len);
    std::memcpy(s->data, str, len);
    s->data[len] = '\0';
    return s->data;
}

template <typename AllocFn>
static void* cloneValueWithContext(void* ptr, int64_t type, AllocFn& allocFn,
                                   std::unordered_map<uint64_t, void*>& memo, bool& failed) {
    if (failed) return nullptr;
    if (!ptr) return nullptr;
    if (nevaarize::SharedMemoryRegion::instance().isPermanent(ptr)) {
        return ptr;
    }
    uint64_t memoKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ptr)) ^
        (static_cast<uint64_t>(static_cast<uint8_t>(type)) << 56);
    auto memoIt = memo.find(memoKey);
    if (memoIt != memo.end()) return memoIt->second;

    if (type == 4) {
        JITString* s = jit_string_from_data_checked(ptr);
        if (s) {
            size_t totalBytes = jit_string_alloc_bytes(s->length);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            JITString* cloned = reinterpret_cast<JITString*>(mem);
            cloned->magic = JIT_STRING_MAGIC;
            cloned->padding = 0;
            cloned->capacity = s->length;
            cloned->length = s->length;
            std::memcpy(cloned->data, s->data, static_cast<size_t>(s->length));
            cloned->data[s->length] = '\0';
            memo.emplace(memoKey, cloned->data);
            return cloned->data;
        }
    } else if (type == 5) {
        JITArray* arr = jit_array_from_data_checked(ptr);
        if (arr) {
            int64_t cap = arr->capacity > arr->size ? arr->capacity : arr->size;
            if (cap < 8) cap = 8;
            if (cap > (1ll << 40)) { failed = true; return nullptr; }
            size_t totalBytes = jit_array_alloc_bytes(cap, arr->elemType);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            std::memset(mem, 0, totalBytes);
            JITArray* cloned = reinterpret_cast<JITArray*>(mem);
            cloned->magic = JIT_ARRAY_MAGIC;
            cloned->elemType = arr->elemType;
            cloned->capacity = cap;
            cloned->size = arr->size > 0 ? arr->size : 0;
            memo.emplace(memoKey, cloned->data);
            if (arr->elemType == JIT_ARRAY_PACKED_INT) {
                if (arr->size > 0) {
                    std::memcpy(cloned->data, arr->data,
                                static_cast<size_t>(arr->size) * sizeof(int32_t));
                }
                return cloned->data;
            }
            bool mixed = arr->elemType == 255u;
            uint8_t* dstTags = mixed ? jit_array_type_tags(cloned) : nullptr;
            for (int64_t i = 0; i < arr->size; ++i) {
                uint8_t et = jit_array_elem_type(arr, i);
                int64_t val = jit_array_load_value(arr, i);
                if (mixed) dstTags[i] = et;
                if (et == 4 || et == 5 || et == 6 || et == 7) {
                    void* child = cloneValueWithContext(
                        reinterpret_cast<void*>(static_cast<intptr_t>(val)),
                        static_cast<int64_t>(et), allocFn, memo, failed);
                    if (failed) return nullptr;
                    cloned->data[i] = reinterpret_cast<int64_t>(child);
                } else {
                    cloned->data[i] = val;
                }
            }
            return cloned->data;
        }
    } else if (type == 6) {
        JITMap* map = jit_map_from_entries_checked(ptr);
        if (map) {
            if (map->capacity <= 0 || map->capacity > (1ll << 34)) {
                failed = true;
                return nullptr;
            }
            size_t totalBytes = sizeof(JITMap) + (map->capacity - 1) * sizeof(JITMapEntry);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            std::memset(mem, 0, totalBytes);
            JITMap* cloned = reinterpret_cast<JITMap*>(mem);
            cloned->magic = JIT_MAP_MAGIC;
            cloned->padding = map->padding & JIT_MAP_REF_FLAG;
            cloned->capacity = map->capacity;
            cloned->size = map->size;
            memo.emplace(memoKey, cloned->entries);
            for (int64_t i = 0; i < map->capacity; ++i) {
                JITMapEntry entry = map->entries[i];
                if (entry.state == 1) {
                    int8_t kt = entry.keyType;
                    if (kt == 4 || kt == 5 || kt == 6 || kt == 7) {
                        void* child = cloneValueWithContext(
                            reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                            static_cast<int64_t>(kt), allocFn, memo, failed);
                        if (failed) return nullptr;
                        entry.key = reinterpret_cast<int64_t>(child);
                    }
                    int8_t vt = entry.valType;
                    if (vt == 4 || vt == 5 || vt == 6 || vt == 7) {
                        void* child = cloneValueWithContext(
                            reinterpret_cast<void*>(static_cast<intptr_t>(entry.value)),
                            static_cast<int64_t>(vt), allocFn, memo, failed);
                        if (failed) return nullptr;
                        entry.value = reinterpret_cast<int64_t>(child);
                    }
                }
                cloned->entries[i] = entry;
            }
            return cloned->entries;
        }
    } else if (type == 7) {
        JITStruct* st = reinterpret_cast<JITStruct*>(static_cast<char*>(ptr) - offsetof(JITStruct, fields));
        if (st->magic == JIT_STRUCT_MAGIC) {
            size_t count = st->numFields > 0 ? static_cast<size_t>(st->numFields) : 1;
            size_t totalBytes = sizeof(JITStruct) + (count - 1) * sizeof(JITStructField);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            std::memset(mem, 0, totalBytes);
            JITStruct* cloned = reinterpret_cast<JITStruct*>(mem);
            cloned->magic = JIT_STRUCT_MAGIC;
            cloned->numFields = st->numFields;
            cloned->reserved = st->reserved;
            memo.emplace(memoKey, cloned->fields);
            for (size_t i = 0; i < count; ++i) {
                int64_t ft = st->fields[i].type;
                cloned->fields[i].type = ft;
                if (ft == 4 || ft == 5 || ft == 6 || ft == 7) {
                    void* child = cloneValueWithContext(
                        reinterpret_cast<void*>(static_cast<intptr_t>(st->fields[i].value)),
                        ft, allocFn, memo, failed);
                    if (failed) return nullptr;
                    cloned->fields[i].value = reinterpret_cast<int64_t>(child);
                } else {
                    cloned->fields[i].value = st->fields[i].value;
                }
            }
            return cloned->fields;
        }
    }
    return ptr;
}

template <typename AllocFn>
static void* cloneValueWithAllocator(void* ptr, int64_t type, AllocFn&& allocFn, bool& failed) {
    failed = false;
    auto alloc = std::forward<AllocFn>(allocFn);
    std::unordered_map<uint64_t, void*> memo;
    return cloneValueWithContext(ptr, type, alloc, memo, failed);
}

static void* cloneForTaskArena(JITTask& task, void* ptr, int64_t type, bool& failed) {
    std::lock_guard<std::mutex> lock(task.arenaMutex);
    return cloneValueWithAllocator(ptr, type, [&task](size_t bytes) {
        return nevaarize::allocateSharedTracked(bytes, task.sharedBlocks);
    }, failed);
}

static void* cloneStringForTaskArena(JITTask& task, const char* str) {
    std::lock_guard<std::mutex> lock(task.arenaMutex);
    return cloneStringWithAllocator(str, [&task](size_t bytes) {
        return nevaarize::allocateSharedTracked(bytes, task.sharedBlocks);
    });
}

static void* cloneToLocalGC(void* ptr, int64_t type, bool& failed) {
    return cloneValueWithAllocator(ptr, type, [](size_t bytes) -> void* {
        return jitGC.allocate(bytes);
    }, failed);
}


static JITTaskResult executeAsyncWorker(const std::shared_ptr<JITTask>& task,
                                          JITCompiledFunc fn,
                                          const int64_t* rawArgs,
                                          int64_t argCount) {
    AsyncWorkerGCScope workerGc;
    bool prevInJit = in_jit_execution;
    in_jit_execution = true;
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
            bool cloneFailed = false;
            if (ret.type == 4 || ret.type == 5 || ret.type == 6 || ret.type == 7) {
                safeVal = reinterpret_cast<int64_t>(
                    cloneForTaskArena(*task, reinterpret_cast<void*>(ret.val), ret.type, cloneFailed)
                );
            }
            if (cloneFailed) {
                result.hasError = true;
                result.errorType = 4;
                void* msg = jit_alloc_immortal_string("Out of memory while returning async result");
                result.errorVal = reinterpret_cast<int64_t>(msg);
                if (!result.errorVal) result.errorType = 3;
                result.errorMsg = "Out of memory while returning async result";
            } else {
                result.val = safeVal;
                result.type = ret.type;
                result.hasError = false;
            }
        } catch (const std::exception& e) {
            result.hasError = true;
            result.errorType = 4;
            void* msg = cloneStringForTaskArena(*task, e.what());
            if (!msg) msg = jit_alloc_immortal_string(e.what());
            result.errorVal = reinterpret_cast<int64_t>(msg);
            if (!result.errorVal) result.errorType = 3;
            result.errorMsg = e.what();
        } catch (...) {
            result.hasError = true;
            result.errorType = 4;
            void* msg = cloneStringForTaskArena(*task, "Unknown runtime exception in async task");
            if (!msg) msg = jit_alloc_immortal_string("Unknown runtime exception in async task");
            result.errorVal = reinterpret_cast<int64_t>(msg);
            if (!result.errorVal) result.errorType = 3;
            result.errorMsg = "Unknown runtime exception in async task";
        }
    } else {
        result.hasError = true;
        if (current_exception_type == 4 || current_exception_type == 5 ||
            current_exception_type == 6 || current_exception_type == 7) {
            bool cloneFailed = false;
            void* cloned = cloneForTaskArena(
                *task, reinterpret_cast<void*>(current_exception_val), current_exception_type, cloneFailed);
            if (cloneFailed) {
                void* msg = jit_alloc_immortal_string("Out of memory while cloning async exception");
                result.errorType = 4;
                result.errorVal = reinterpret_cast<int64_t>(msg);
                if (!result.errorVal) result.errorType = 3;
                result.errorMsg = "Out of memory while cloning async exception";
            } else {
                result.errorType = current_exception_type;
                result.errorVal = reinterpret_cast<int64_t>(cloned);
            }
        } else {
            result.errorType = current_exception_type;
            result.errorVal = current_exception_val;
        }
        if (current_exception_type == 4 && current_exception_val != 0) {
            JITString* s = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(current_exception_val) - offsetof(JITString, data));
            result.errorMsg = std::string(s->data, s->length);
        } else if (result.errorMsg.empty()) {
            result.errorMsg = "Task threw exception: " + nevaarize::formatDecimal(current_exception_val);
        }
        result.errorTrace = std::move(jit_async_diagnostic_trace);
        jit_async_diagnostic_trace.clear();
    }
    current_async_task_env = nullptr;
    current_exception_frame = prevExFrame;
    jit_call_depth = prevCallDepth;
    in_jit_execution = prevInJit;
    return result;
}

extern "C" void* jit_async_spawn(void* funcPtr) {
    JITExecutionGuard guard;
    if (!funcPtr) jit_raise_runtime_error("Invalid async function pointer");
    auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
    void* taskPtr = nullptr;
    bool poolStopping = false;
    {
        auto task = std::make_shared<JITTask>();
        TaskRegistry::instance().insert(task.get(), task);
        task->runFn = fn;
        task->argCount = 0;
        if (nevaarize::ThreadPool::instance().submit([task]() {
                task->complete(executeAsyncWorker(task, task->runFn, task->taskArgs(), task->argCount));
            })) {
            taskPtr = static_cast<void*>(task.get());
        } else {
            TaskRegistry::instance().erase(task.get());
            poolStopping = true;
        }
    }
    if (poolStopping) jit_raise_runtime_error("Async worker pool is stopping");
    return taskPtr;
}

extern "C" void* jit_async_spawn_multi(void* funcPtr, const int64_t* argsBuf, int64_t argCount) {
    JITExecutionGuard guard;
    if (!funcPtr) jit_raise_runtime_error("Invalid async function pointer");
    if (argCount < 0 || argCount > 1024) jit_raise_runtime_error("Invalid async argument count");
    void* taskPtr = nullptr;
    bool cloneFailed = false;
    bool poolStopping = false;
    {
        auto task = std::make_shared<JITTask>();
        if (argCount > 0 && argsBuf) {
            int64_t* destination = task->prepareArgs(argCount);
            for (int64_t i = 0; i < argCount; ++i) {
                int64_t v = argsBuf[2 * i];
                int64_t t = argsBuf[2 * i + 1];
                if (t == 4 || t == 5 || t == 6 || t == 7) {
                    bool failed = false;
                    void* cloned = cloneForTaskArena(*task, reinterpret_cast<void*>(v), t, failed);
                    if (failed) {
                        cloneFailed = true;
                        break;
                    }
                    v = reinterpret_cast<int64_t>(cloned);
                }
                destination[2 * static_cast<size_t>(i)] = v;
                destination[2 * static_cast<size_t>(i) + 1] = t;
            }
        }
        if (!cloneFailed) {
            auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
            task->runFn = fn;
            TaskRegistry::instance().insert(task.get(), task);
            if (!nevaarize::ThreadPool::instance().submit([task]() {
                    task->complete(executeAsyncWorker(task, task->runFn, task->taskArgs(), task->argCount));
                })) {
                TaskRegistry::instance().erase(task.get());
                poolStopping = true;
            } else {
                taskPtr = static_cast<void*>(task.get());
            }
        }
    }
    if (cloneFailed) jit_raise_runtime_error("Out of memory while cloning async arguments");
    if (poolStopping) jit_raise_runtime_error("Async worker pool is stopping");
    return taskPtr;
}

extern "C" void* jit_async_spawn_with_arg(void* funcPtr, int64_t argVal, int64_t argType) {
    int64_t pair[2] = {argVal, argType};
    return jit_async_spawn_multi(funcPtr, pair, 1);
}

extern "C" JITExceptionValue jit_await_task(void* taskPtr) {
    JITExecutionGuard guard;
    bool hasDirectFallback = false;
    bool shouldThrow = false;
    bool oomFailure = false;
    int64_t throwVal = 0;
    int64_t throwType = 0;
    int64_t localVal = 0;
    int64_t localType = 0;
    std::string asyncTrace;

    {
        std::shared_ptr<JITTask> task = lookup_task(taskPtr);
        if (!task) {
            hasDirectFallback = true;
        } else {
            auto& pool = nevaarize::ThreadPool::instance();
            if (!task->done.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            while (!task->done.load(std::memory_order_acquire)) {
                pool.ensureDeadlockRelief();
                std::unique_lock<std::mutex> lock(task->stateMutex);
                task->stateCv.wait_for(lock, std::chrono::milliseconds(1), [&task]() {
                    return task->done.load(std::memory_order_acquire);
                });
            }
            JITTaskResult res;
            {
                std::lock_guard<std::mutex> lock(task->stateMutex);
                res = std::move(task->result);
            }
            asyncTrace = std::move(res.errorTrace);

            if (!res.hasError) {
                localVal = res.val;
                if (res.type == 4 || res.type == 5 || res.type == 6 || res.type == 7) {
                    bool failed = false;
                    void* cloned = cloneToLocalGC(reinterpret_cast<void*>(res.val), res.type, failed);
                    if (failed) {
                        oomFailure = true;
                    } else {
                        localVal = reinterpret_cast<int64_t>(cloned);
                    }
                }
                localType = res.type;
            } else {
                shouldThrow = true;
                throwVal = res.errorVal;
                throwType = res.errorType;
                if (res.errorType == 4 || res.errorType == 5 || res.errorType == 6 || res.errorType == 7) {
                    if (nevaarize::SharedMemoryRegion::instance().contains(reinterpret_cast<const void*>(res.errorVal))) {
                        bool failed = false;
                        void* cloned = cloneToLocalGC(reinterpret_cast<void*>(res.errorVal), res.errorType, failed);
                        if (failed) {
                            oomFailure = true;
                        } else {
                            throwVal = reinterpret_cast<int64_t>(cloned);
                        }
                    }
                }
                if (throwType == 4 && throwVal == 0) throwType = 3;
            }

            {
                std::lock_guard<std::mutex> lock(task->arenaMutex);
                nevaarize::SharedMemoryRegion::instance().freeTrackedBatch(task->sharedBlocks);
            }
            {
                TaskRegistry::instance().erase(task.get());
            }
        }
    } // Ensure task and res destructors run before any longjmp-based throw

    if (oomFailure) jit_raise_runtime_error("Out of memory while receiving async result");
    if (hasDirectFallback) {
        return {reinterpret_cast<int64_t>(taskPtr), 0};
    }
    if (shouldThrow) {
        if (!asyncTrace.empty()) jit_pending_diagnostic_trace = std::move(asyncTrace);
        jit_throw_from_runtime(throwVal, throwType);
    }
    return {localVal, localType};
}

extern "C" int64_t jit_is_task(void* taskPtr) {
    return is_valid_task(taskPtr) ? 1 : 0;
}

extern "C" void* jit_task_status(void* taskPtr) {
    JITExecutionGuard guard;
    const char* label = "invalid";
    {
        std::shared_ptr<JITTask> task = lookup_task(taskPtr);
        if (task) {
            label = task->done.load(std::memory_order_acquire) ? "ready" : "pending";
        }
    }
    void* result = jit_try_alloc_string_copy(label, std::strlen(label));
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void jit_task_free(void* taskPtr) {
    JITExecutionGuard guard;
    if (!taskPtr) return;
    JITTask* task = static_cast<JITTask*>(taskPtr);
    TaskRegistry::instance().erase(task);
}

extern "C" [[noreturn]] void jit_throw_arithmetic_error(int64_t isOverflow) {
    JITExecutionGuard guard;
    const char* msg = isOverflow ? "Signed integer division overflow" : "Division by zero";
    void* s = jit_alloc_immortal_string(msg);
    jit_throw_from_runtime(reinterpret_cast<int64_t>(s), 4);
}

// Check if an AST node is statically known to be an Int
