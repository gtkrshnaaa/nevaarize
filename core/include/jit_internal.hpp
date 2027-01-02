#ifndef NEVAARIZE_JIT_INTERNAL_HPP
#define NEVAARIZE_JIT_INTERNAL_HPP

#include "jit.hpp"
#include "runtime_policy.hpp"
#include "parser.hpp"
#include "lexer.hpp"
#include "gc.hpp"
#include "threadPool.hpp"
#include "csv.hpp"
#include "json.hpp"
#include "buffer.hpp"
#include "harness.hpp"
#include "resolver.hpp"
#include "views.hpp"
#include "claw.hpp"
#include "io.hpp"
#include "http.hpp"
#include "http_client.hpp"
#include "ai.hpp"
#include "model.hpp"
#include "simd.hpp"
#include "vectorOps.hpp"
#include "tensor.hpp"

#ifdef __linux__
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <pthread.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct JITString {
    uint32_t magic;
    uint32_t padding;
    int64_t capacity;
    int64_t length;
    char data[1];
};

struct JITExceptionValue {
    int64_t val;
    int64_t type;
};

struct JITArray {
    uint32_t magic;
    uint32_t elemType;
    int64_t capacity;
    int64_t size;
    int64_t data[1];
};

struct JITArrayGetResult {
    int64_t value;
    int64_t type;
};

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

struct JITMapEntry {
    int64_t key;
    int64_t value;
    int8_t state;
    int8_t keyType;
    int8_t valType;
    uint8_t reserved;
    uint32_t hash;
};

struct JITMap {
    uint32_t magic;
    uint32_t padding;
    int64_t capacity;
    int64_t size;
    JITMapEntry entries[1];
};

struct JITValueResult {
    void* ptr;
    int64_t type;
};

constexpr uint32_t JIT_STRING_MAGIC = 0x4E455641;
constexpr uint32_t JIT_ARRAY_MAGIC  = 0x41525259;
constexpr uint32_t JIT_MAP_MAGIC    = 0x4D415053;
constexpr uint32_t JIT_STRUCT_MAGIC = 0x53545255;
constexpr uint32_t JIT_TASK_MAGIC   = 0x5441534B;
constexpr uint32_t JIT_ARRAY_PACKED_INT = 254u;

constexpr int64_t JIT_DEFAULT_MAX_CALL_DEPTH = 4096;

using JITCompiledFunc = JITExceptionValue (*)(const int64_t*, int64_t);

extern void* g_jitMainFrameRbp;
extern thread_local bool in_jit_execution;
extern thread_local bool jit_recovery_available;
extern thread_local sigjmp_buf jit_recovery_env;
extern thread_local int64_t jit_call_depth;
extern thread_local int64_t jit_dynamic_max_depth;
extern thread_local uintptr_t jit_stack_limit_low;
extern thread_local void* current_exception_frame;
extern thread_local bool jit_trap_captured;
extern thread_local int jit_trap_signal;
extern thread_local uintptr_t jit_trap_rip;
extern thread_local uintptr_t jit_trap_rsp;
extern thread_local int64_t current_exception_val;
extern thread_local int64_t current_exception_type;
extern thread_local jmp_buf* current_async_task_env;
namespace nevaarize {
alignas(GarbageCollector) extern thread_local unsigned char jitGCStorageBytes[sizeof(GarbageCollector)];
extern thread_local bool jitGCStorageActive;
[[gnu::always_inline]] inline GarbageCollector& threadGC() {
    if (__builtin_expect(!jitGCStorageActive, 0)) {
        new (static_cast<void*>(jitGCStorageBytes)) GarbageCollector();
        jitGCStorageActive = true;
    }
    return *reinterpret_cast<GarbageCollector*>(jitGCStorageBytes);
}
void releaseThreadGC();
}

#define jitGC (::nevaarize::threadGC())

extern "C" nevaarize::JITLazyResult jit_lazy_invoke(int64_t fnId, void* argsBuf, int64_t argCount);

extern std::string jit_csv_source_dir;
extern std::string jit_json_source_dir;
extern std::string jit_claw_source_dir;

void jit_init_thread_stack_bounds();
extern thread_local bool jit_stack_bounds_initialized;

void* jit_replay_immortal_string(const std::string& text);
void* jit_replay_immortal_string_raw(const char* data, size_t length);
void jit_immortal_log_begin();
std::vector<std::string> jit_immortal_log_end();
size_t jit_immortal_pool_size();
size_t jit_permanent_arena_used_bytes();
void* jit_alloc_immortal_string(const std::string& text);
void* jit_alloc_immortal_string(const char* text);
int64_t jit_register_struct_meta(const std::vector<std::string>& fieldNames);
const char* jit_intern_field_name(const std::string& name);
void jit_shutdown_http_servers();
int64_t jit_safepoint_flag_tls_offset();
void jit_register_function_constant_return(uint64_t address, const std::string& value);
bool jit_lookup_function_constant_return(uint64_t address, std::string& value);
void jit_register_function_request_mask(uint64_t address, uint8_t mask);
bool jit_lookup_function_request_mask(uint64_t address, uint8_t& mask);

[[gnu::always_inline]] inline uint32_t jitHashBytes32(const char* data, size_t length) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; ++i) {
        hash ^= static_cast<uint8_t>(data[i]);
        hash *= 16777619u;
    }
    hash ^= hash >> 16;
    hash *= 0x7feb352du;
    hash ^= hash >> 15;
    hash *= 0x846ca68bu;
    hash ^= hash >> 16;
    return hash == 0 ? 1u : hash;
}

inline uint64_t jitMix64Hash(uint64_t x) {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

inline uint64_t jitMapHashNonStringKey(int64_t key, int64_t keyType) {
    if (keyType == 0) {
        return static_cast<uint64_t>(key);
    }
    if (keyType == 2) {
        return static_cast<uint64_t>(key != 0 ? 1 : 0);
    }
    if (keyType == 1) {
        double d = 0.0;
        std::memcpy(&d, &key, sizeof(d));
        if (std::isfinite(d) && d >= -9223372036854775808.0 && d < 9223372036854775808.0) {
            int64_t integral = static_cast<int64_t>(d);
            if (static_cast<double>(integral) == d) {
                return static_cast<uint64_t>(integral);
            }
        }
        uint64_t bits = 0;
        if (std::isnan(d)) {
            bits = 0x7FF8000000000000ULL;
        } else {
            std::memcpy(&bits, &d, sizeof(bits));
        }
        return jitMix64Hash(bits ^ 0x517CC1B727220A95ULL);
    }
    uint64_t combined = static_cast<uint64_t>(key) ^
        (static_cast<uint64_t>(static_cast<uint8_t>(keyType)) * 0x9E3779B97F4A7C15ULL);
    return jitMix64Hash(combined);
}

struct JitMapLiteralEntry {
    int64_t key;
    int64_t constantValue;
    uint32_t slot;
    int8_t constantType;
    int8_t dynamicIndex;
    int16_t reserved;
};

struct JitMapLiteralTemplate {
    uint32_t capacity;
    uint32_t count;
    uint32_t dynamicCount;
    uint32_t usedSlotMask;
    uint32_t jsonId;
    uint32_t reserved;
    uint32_t dynamicSlot0;
    uint32_t dynamicSlot1;
    const void* mapImage;
    JitMapLiteralEntry entries[1];
};

struct JitMapJsonField {
    uint32_t slot;
    uint32_t keyOffset;
    uint32_t keyLength;
    uint32_t reserved;
    int64_t key;
    int64_t constantValue;
};

struct JitMapJsonInfo {
    uint32_t count;
    bool allConstantStringHeaders = false;
    std::string keys;
    std::vector<JitMapJsonField> fields;
};

constexpr uint32_t JIT_MAP_IMMUTABLE_FLAG = 0x80000000u;
constexpr uint32_t JIT_MAP_REF_FLAG = 0x40000000u;
constexpr uint32_t JIT_MAP_JSON_MAX_ENTRIES = 4096;
extern std::atomic<const JitMapJsonInfo*> g_jitMapJsonEntries[JIT_MAP_JSON_MAX_ENTRIES];

uint32_t jit_register_map_literal_template_json(const JitMapLiteralTemplate* tpl);
[[gnu::always_inline]] inline const JitMapJsonInfo* jit_lookup_map_json_info(uint32_t id) {
    id &= ~(JIT_MAP_IMMUTABLE_FLAG | JIT_MAP_REF_FLAG);
    if (id == 0 || id >= JIT_MAP_JSON_MAX_ENTRIES) return nullptr;
    return g_jitMapJsonEntries[id].load(std::memory_order_acquire);
}

extern "C" void* jit_map_create_const_template(const void* templatePtr);
extern "C" void* jit_map_create_template1(const void* templatePtr, int64_t value0, int64_t type0);
extern "C" void* jit_map_create_template2(const void* templatePtr,
                                          int64_t value0, int64_t type0,
                                          int64_t value1, int64_t type1);

struct AsyncWorkerGCScope {
    AsyncWorkerGCScope() {
        if (!jit_stack_bounds_initialized) jit_init_thread_stack_bounds();
        jitGC.resetPreciseFrames();
    }
    ~AsyncWorkerGCScope() {
        jitGC.resetPreciseFrames();
        if (jitGC.shouldCollectAtSafepoint()) {
            jitGC.collectYoung();
        }
    }
};

inline uint8_t* jit_array_type_tags(JITArray* arr) {
    return reinterpret_cast<uint8_t*>(arr->data + arr->capacity);
}

inline bool jit_array_is_mixed(const JITArray* arr) {
    return arr && arr->elemType == 255u;
}

inline bool jit_array_is_packed_int(const JITArray* arr) {
    return arr && arr->elemType == JIT_ARRAY_PACKED_INT;
}

inline int64_t jit_array_load_value(const JITArray* arr, int64_t index) {
    if (!arr) return 0;
    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        return static_cast<int64_t>(reinterpret_cast<const int32_t*>(arr->data)[index]);
    }
    return arr->data[index];
}

inline void jit_array_store_value(JITArray* arr, int64_t index, int64_t value) {
    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        reinterpret_cast<int32_t*>(arr->data)[index] = static_cast<int32_t>(value);
    } else {
        arr->data[index] = value;
    }
}

inline uint8_t jit_array_elem_type(const JITArray* arr, int64_t index) {
    if (!arr) return 0;
    if (arr->elemType == JIT_ARRAY_PACKED_INT) return 0;
    if (arr->elemType != 255u) return static_cast<uint8_t>(arr->elemType);
    return jit_array_type_tags(const_cast<JITArray*>(arr))[index];
}

inline size_t jit_array_alloc_bytes(int64_t capacity, uint32_t elemType = 255u) {
    size_t cap = static_cast<size_t>(capacity > 0 ? capacity : 0);
    size_t dataBytes = (elemType == JIT_ARRAY_PACKED_INT) ? cap * sizeof(int32_t) : cap * sizeof(int64_t);
    size_t tags = (elemType == 255u) ? cap : 0;
    return offsetof(JITArray, data) + dataBytes + tags;
}

inline size_t jit_string_alloc_bytes(int64_t length) {
    return offsetof(JITString, data) + static_cast<size_t>(length) + 1;
}

inline void* jit_string_data(void* value) {
    if (!value) return nullptr;
    JITString* s = reinterpret_cast<JITString*>(static_cast<char*>(value) - offsetof(JITString, data));
    return s->magic == JIT_STRING_MAGIC ? static_cast<void*>(s->data) : value;
}

[[gnu::always_inline]] inline bool jit_extract_string_view(void* value, const char*& data, size_t& length) {
    if (!value) {
        data = "";
        length = 0;
        return false;
    }
    const uint64_t raw = reinterpret_cast<uint64_t>(value);
    if ((raw & 0x7) == 0 && raw >= 0x400000 && raw <= 0x7fffffffffff) {
        uintptr_t headerAddr = static_cast<uintptr_t>(raw - offsetof(JITString, data));
        bool tracked = nevaarize::SharedMemoryRegion::instance().contains(
                           reinterpret_cast<const void*>(headerAddr)) ||
                       jitGC.isTrackedPayload(headerAddr);
        if (tracked) {
            const JITString* s = reinterpret_cast<const JITString*>(
                static_cast<const char*>(value) - offsetof(JITString, data));
            if (s->magic == JIT_STRING_MAGIC && s->length >= 0) {
                data = s->data;
                length = static_cast<size_t>(s->length);
                return true;
            }
        }
    }
    data = "";
    length = 0;
    return false;
}

inline JITArray* jit_array_from_data(void* dataPtr) {
    if (!dataPtr) return nullptr;
    JITArray* arr = reinterpret_cast<JITArray*>(static_cast<char*>(dataPtr) - offsetof(JITArray, data));
    while (arr->magic == JIT_ARRAY_MAGIC && arr->size < 0 && arr->data[0] != 0) {
        arr = reinterpret_cast<JITArray*>(reinterpret_cast<char*>(arr->data[0]) - offsetof(JITArray, data));
    }
    return arr;
}

inline const JITArray* jit_array_from_data_const(const void* dataPtr) {
    return jit_array_from_data(const_cast<void*>(dataPtr));
}

inline JITMap* jit_map_from_entries(void* entriesPtr) {
    if (!entriesPtr) return nullptr;
    JITMap* map = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    while (map->magic == JIT_MAP_MAGIC && map->size < 0 && map->entries[0].key != 0) {
        map = reinterpret_cast<JITMap*>(reinterpret_cast<char*>(map->entries[0].key) - offsetof(JITMap, entries));
    }
    return map;
}

[[gnu::always_inline]] inline bool jit_is_tracked_heap_ptr(uint64_t uaddr, size_t headerOffset) {
    if (uaddr < 0x400000 || (uaddr & 0x7) != 0 || uaddr > 0x7fffffffffff) return false;
    uintptr_t payloadAddr = static_cast<uintptr_t>(uaddr - headerOffset);
    if (nevaarize::SharedMemoryRegion::instance().contains(reinterpret_cast<const void*>(payloadAddr))) {
        return true;
    }
    return jitGC.isTrackedPayload(payloadAddr);
}

[[gnu::always_inline]] inline bool jit_is_tracked_header(uintptr_t headerAddr) {
    return nevaarize::SharedMemoryRegion::instance().contains(
               reinterpret_cast<const void*>(headerAddr)) ||
           jitGC.isTrackedPayload(headerAddr);
}

inline JITString* jit_string_from_data_checked(void* dataPtr) {
    if (!dataPtr) return nullptr;
    uintptr_t raw = reinterpret_cast<uintptr_t>(dataPtr);
    if (raw < 0x400000 || (raw & 0x7) != 0 || raw > 0x7fffffffffff) return nullptr;
    uintptr_t headerAddr = raw - offsetof(JITString, data);
    if (!jit_is_tracked_header(headerAddr)) return nullptr;
    JITString* str = reinterpret_cast<JITString*>(headerAddr);
    if (str->magic != JIT_STRING_MAGIC || str->length < 0 || str->length > (1ll << 50)) return nullptr;
    return str;
}

inline JITArray* jit_array_from_data_checked(void* dataPtr) {
    if (!dataPtr) return nullptr;
    uintptr_t raw = reinterpret_cast<uintptr_t>(dataPtr);
    if (raw < 0x400000 || (raw & 0x7) != 0 || raw > 0x7fffffffffff) return nullptr;
    uintptr_t headerAddr = raw - offsetof(JITArray, data);
    if (!jit_is_tracked_header(headerAddr)) return nullptr;
    JITArray* arr = reinterpret_cast<JITArray*>(headerAddr);
    for (int hops = 0; hops < 64; ++hops) {
        if (arr->magic != JIT_ARRAY_MAGIC) return nullptr;
        if (arr->size >= 0) {
            if (arr->capacity < 0 || arr->capacity > (1ll << 40) || arr->size > arr->capacity) return nullptr;
            return arr;
        }
        uintptr_t next = static_cast<uintptr_t>(arr->data[0]);
        if (next < 0x400000 || (next & 0x7) != 0 || next > 0x7fffffffffff) return nullptr;
        uintptr_t nextHeader = next - offsetof(JITArray, data);
        if (!jit_is_tracked_header(nextHeader)) return nullptr;
        arr = reinterpret_cast<JITArray*>(nextHeader);
    }
    return nullptr;
}

inline JITStruct* jit_struct_from_fields_checked(void* fieldsPtr) {
    if (!fieldsPtr) return nullptr;
    uintptr_t raw = reinterpret_cast<uintptr_t>(fieldsPtr);
    if (raw < 0x400000 || (raw & 0x7) != 0 || raw > 0x7fffffffffff) return nullptr;
    uintptr_t headerAddr = raw - offsetof(JITStruct, fields);
    if (!jit_is_tracked_header(headerAddr)) return nullptr;
    JITStruct* st = reinterpret_cast<JITStruct*>(headerAddr);
    if (st->magic != JIT_STRUCT_MAGIC) return nullptr;
    if (st->numFields > (1u << 20)) return nullptr;
    return st;
}

inline JITMap* jit_map_from_entries_checked(void* entriesPtr) {
    if (!entriesPtr) return nullptr;
    uintptr_t raw = reinterpret_cast<uintptr_t>(entriesPtr);
    if (raw < 0x400000 || (raw & 0x7) != 0 || raw > 0x7fffffffffff) return nullptr;
    uintptr_t headerAddr = raw - offsetof(JITMap, entries);
    if (!jit_is_tracked_header(headerAddr)) return nullptr;
    JITMap* map = reinterpret_cast<JITMap*>(headerAddr);
    for (int hops = 0; hops < 64; ++hops) {
        if (map->magic != JIT_MAP_MAGIC) return nullptr;
        if (map->size >= 0) {
            if (map->capacity <= 0 || map->capacity > (1ll << 34) || map->size > map->capacity) return nullptr;
            return map;
        }
        uintptr_t next = static_cast<uintptr_t>(map->entries[0].key);
        if (next < 0x400000 || (next & 0x7) != 0 || next > 0x7fffffffffff) return nullptr;
        uintptr_t nextHeader = next - offsetof(JITMap, entries);
        if (!jit_is_tracked_header(nextHeader)) return nullptr;
        map = reinterpret_cast<JITMap*>(nextHeader);
    }
    return nullptr;
}

extern "C" void nevaarize_hardware_trap_handler(int sig, siginfo_t *si, void *unused);
extern "C" void jit_print_double(double val);
extern "C" void jit_print_double_no_newline(double val);
extern "C" int64_t jit_get_nanos();
extern "C" int64_t jit_get_clock_ns();
extern "C" void jit_unhandled_exception();
extern "C" [[noreturn]] void jit_throw_from_runtime(int64_t val, int64_t type);
extern "C" void jit_push_exception_frame(void** framePtr);
extern "C" void jit_pop_exception_frame(void** framePtr);
extern "C" JITExceptionValue jit_get_current_exception();
extern "C" void jit_pop_frames_for_rbp(void* targetRbp);
extern "C" void jit_print_jitstring_no_newline(void* dataPtr);
extern "C" void jit_debug_value_type(int64_t value, int64_t type);
extern "C" void jit_print_map_no_newline(void* dataPtr);
extern "C" void jit_print_array_no_newline(void* dataPtr);
extern "C" void jit_enter_call();
extern "C" void jit_exit_call();
extern "C" [[noreturn]] void jit_call_depth_overflow();
int64_t jit_call_depth_tls_offset();
int64_t jit_dynamic_max_depth_tls_offset();
int64_t jit_stack_limit_low_tls_offset();
extern "C" void* jit_alloc_array(int64_t size);
extern "C" void* jit_alloc_typed_array(int64_t size, int64_t elemType);
extern "C" void* jit_alloc_empty_array();
extern "C" void* jit_alloc_empty_map();
extern "C" void* jit_alloc_typed_array_uninit(int64_t size, int64_t elemType);
extern "C" void jit_print_value_no_newline(int64_t val, int64_t type);
extern "C" void jit_repl_print_result(int64_t val, int64_t type);
extern "C" int64_t jit_struct_get_field_offset(void* fieldsPtr, const char* fieldName);
extern "C" void* jit_struct_get_field_ptr(void* fieldsPtr, const char* fieldName);
extern "C" void* jit_alloc_struct_typed(int64_t numFields, int64_t structId);
extern "C" void* jit_alloc_struct(int64_t numFields);
extern "C" int64_t jit_array_get_type(void* dataPtr);
extern "C" void* jit_array_reserve_append(void* dataPtr, int64_t additional);
extern "C" void* jit_array_push_typed(void* dataPtr, int64_t value, int64_t type);
extern "C" int64_t jit_array_sum_range(void* dataPtr, int64_t start, int64_t end);
extern "C" int64_t jit_string_byte_sum(void* dataPtr, int64_t start, int64_t end);
extern "C" int64_t jit_string_poly_hash(void* dataPtr, int64_t start, int64_t end, int64_t initial, int64_t base, int64_t mod);
extern "C" void* jit_array_push(void* dataPtr, int64_t value);
extern "C" void* jit_array_set_typed(void* dataPtr, int64_t index, int64_t value, int64_t type);
extern "C" void* jit_index_assign_typed(void* container, int64_t containerType, int64_t key, int64_t keyType, int64_t value, int64_t valType);
extern "C" void* jit_array_set(void* dataPtr, int64_t index, int64_t value);
extern "C" JITArrayGetResult jit_array_get(void* dataPtr, int64_t index);
extern "C" int64_t jit_array_size(void* dataPtr);
extern "C" JITArrayGetResult jit_array_pop(void* dataPtr);
extern "C" int64_t jit_len(void* ptr, int64_t type);
extern "C" int64_t jit_detect_type(int64_t val);
extern "C" void* jit_alloc_map(int64_t initial_capacity);
extern "C" void* jit_map_set_typed(void* entriesPtr, int64_t key, int64_t value, int64_t keyType, int64_t valType);
extern "C" void* jit_map_set(void* entriesPtr, int64_t key, int64_t value);
extern "C" JITArrayGetResult jit_map_get_typed(void* entriesPtr, int64_t key);
extern "C" JITArrayGetResult jit_map_get_key_typed(void* entriesPtr, int64_t key, int64_t keyType);
extern "C" JITArrayGetResult jit_map_get_string_fast(void* entriesPtr, void* keyPtr);
extern "C" void* jit_map_set_string_fast(void* entriesPtr, void* keyPtr, int64_t value);
extern "C" JITArrayGetResult jit_index_get_typed(void* container, int64_t containerType, int64_t key, int64_t keyType);
extern "C" int64_t jit_map_get(void* entriesPtr, int64_t key);
extern "C" int64_t jit_map_remove(void* entriesPtr, int64_t key);
extern "C" int64_t jit_map_remove_key_typed(void* entriesPtr, int64_t key, int64_t keyType);
extern "C" int64_t jit_map_has_key_typed(void* entriesPtr, int64_t key, int64_t keyType);
extern "C" int64_t jit_contains_any(int64_t container, int64_t containerType,
                                    int64_t item, int64_t itemType);
extern "C" JITArrayGetResult jit_map_get_default(void* entriesPtr, int64_t key, int64_t keyType,
                                                 int64_t defVal, int64_t defType);
extern "C" JITArrayGetResult jit_slice_value(void* container, int64_t containerType,
                                             int64_t start, int64_t hasStart,
                                             int64_t end, int64_t hasEnd);
extern "C" void* jit_stdin_lines();
extern "C" void* jit_array_spread_into(void* dstArr, void* srcArr);
extern "C" void* jit_map_spread_into(void* dstEntries, void* srcEntries);
extern "C" void* jit_array_map_fn(void* srcArrPtr, void* fnPtr);
extern "C" void* jit_array_filter_fn(void* srcArrPtr, void* fnPtr);
extern "C" int64_t jit_array_remove(void* dataPtr, int64_t index);
extern "C" int64_t jit_remove_value(int64_t container, int64_t type, int64_t key);
extern "C" int64_t jit_remove_value_typed(int64_t container, int64_t type, int64_t key, int64_t keyType);
extern "C" int64_t jit_map_has(void* entriesPtr, int64_t key);
extern "C" int64_t jit_map_size(void* entriesPtr);
extern "C" void* jit_map_keys(void* entriesPtr);
extern "C" void* jit_map_values(void* entriesPtr);
extern "C" void* jit_alloc_string_len(int64_t len);
extern "C" void* jit_alloc_string_n(const char* data, int64_t len);
extern "C" void* jit_alloc_string(const char* s);
void* jit_try_alloc_string_copy(const char* data, size_t length);
void* jit_try_alloc_typed_array(int64_t size, int64_t elemType);
void* jit_try_alloc_map(int64_t initialCapacity);
extern "C" JITValueResult jit_value_to_int(int64_t val, int64_t type);
extern "C" int64_t jit_float_to_int_mod(int64_t bits, int64_t divisor);
extern "C" JITValueResult jit_value_to_float(int64_t val, int64_t type);
extern "C" void* jit_value_to_string(int64_t val, int64_t type);
extern "C" [[noreturn]] void jit_raise_runtime_error(const char* message);
extern "C" void jit_check_typed_boundary(int64_t expectedKind, int64_t actualTypeTag);
extern "C" [[noreturn]] void jit_raise_member_access_error();
extern "C" [[noreturn]] void jit_raise_index_access_error();
extern "C" [[noreturn]] void jit_raise_index_assign_error();
extern "C" [[noreturn]] void jit_raise_length_access_error();
extern "C" void jit_gc_collect();
extern "C" void jit_gc_inhibit();
extern "C" void jit_gc_resume();
extern "C" void jit_gc_frame_push(void* rbp, int64_t bytes);
extern "C" void jit_gc_frame_pop_rbp(void* rbp);
extern "C" void jit_gc_scope_enter(void* ownerRbp);
extern "C" void jit_gc_safepoint_impl(const uintptr_t* regs, int64_t count);
extern "C" char* jit_string_concat(char* s1, char* s2);
extern "C" char* jit_string_add_any(char* dataPtr, int64_t val, int64_t type);
extern "C" char* jit_string_add_char_block(char* dataPtr, int64_t count, int64_t ch);
extern "C" char* jit_string_reserve_append(char* dataPtr, int64_t additional);
extern "C" void* jit_string_concat_dynamic(int64_t val1, int64_t type1, int64_t val2, int64_t type2);
extern "C" void* jit_string_concat_str_int(void* strPtr, int64_t value);
extern "C" void* jit_string_concat_int_str(int64_t value, void* strPtr);
extern "C" void* jit_async_spawn(void* funcPtr);
extern "C" void* jit_async_spawn_multi(void* funcPtr, const int64_t* argsBuf, int64_t argCount);
extern "C" void* jit_async_spawn_with_arg(void* funcPtr, int64_t argVal, int64_t argType);
extern "C" JITExceptionValue jit_await_task(void* taskPtr);
extern "C" int64_t jit_is_task(void* taskPtr);
extern "C" void* jit_task_status(void* taskPtr);
extern "C" void jit_task_free(void* taskPtr);
extern "C" void* jit_string_to_upper(void* strPtr);
extern "C" void* jit_string_to_lower(void* strPtr);
extern "C" void* jit_string_trim(void* strPtr);
extern "C" void* jit_string_split(void* strPtr, void* delimPtr);
extern "C" void* jit_string_replace(void* strPtr, void* oldPtr, void* newPtr);
extern "C" void* jit_string_replace_first(void* strPtr, void* oldPtr, void* newPtr);
extern "C" void* jit_string_replace_last(void* strPtr, void* oldPtr, void* newPtr);
extern "C" void* jit_string_substring(void* strPtr, int64_t start, int64_t length);
extern "C" void* jit_string_char_at(void* strPtr, int64_t index);
extern "C" JITArrayGetResult jit_string_index_get(void* strPtr, int64_t index);
extern "C" void* jit_ptr_alloc();
extern "C" void jit_ptr_free(void* cell);
extern "C" int64_t jit_string_char_code_at(void* strPtr, int64_t index);
extern "C" int64_t jit_string_eq(void* strPtr1, void* strPtr2);
extern "C" int64_t jit_string_cmp(void* strPtr1, void* strPtr2);
extern "C" int64_t jit_string_contains(void* strPtr, void* subPtr);
extern "C" int64_t jit_string_index_of(void* strPtr, void* subPtr);
extern "C" int64_t jit_string_last_index_of(void* strPtr, void* subPtr);
extern "C" int64_t jit_string_count(void* strPtr, void* subPtr);
extern "C" int64_t jit_string_starts_with(void* strPtr, void* prefixPtr);
extern "C" int64_t jit_string_ends_with(void* strPtr, void* suffixPtr);
extern "C" int64_t jit_string_length(void* strPtr);
extern "C" void* jit_string_join(void* arrayPtr, void* delimPtr);
extern "C" void* jit_string_repeat(void* strPtr, int64_t count);
extern "C" void* jit_string_join_parts_fast(void* strPtr, void* splitPtr, void* joinPtr);
extern "C" void* jit_string_format(void* patternPtr, void* argsArrayPtr);
extern "C" void* jit_string_template(void* textPtr, void* valuesMapPtr);
extern "C" int64_t jit_string_is_valid_utf8(void* strPtr);
extern "C" int64_t jit_string_codepoint_count(void* strPtr);
extern "C" int64_t jit_string_codepoint_at(void* strPtr, int64_t byteOffset);
extern "C" void* jit_string_from_codepoint(int64_t codepoint);
extern "C" int64_t jit_string_view_root(void* strPtr);
extern "C" int64_t jit_string_view_slice(int64_t handle, int64_t start, int64_t length);
extern "C" int64_t jit_string_view_length(int64_t handle);
extern "C" int64_t jit_string_view_byte_at(int64_t handle, int64_t index);
extern "C" void* jit_string_view_to_string(int64_t handle);
extern "C" int64_t jit_string_view_free(int64_t handle);
extern "C" int64_t jit_string_view_active_count();
extern "C" int64_t jit_buffer_create(int64_t initialCapacity);
extern "C" int64_t jit_buffer_free(int64_t handle);
extern "C" int64_t jit_buffer_clear(int64_t handle);
extern "C" int64_t jit_buffer_reserve(int64_t handle, int64_t capacity);
extern "C" int64_t jit_buffer_append(int64_t handle, void* strPtr);
extern "C" int64_t jit_buffer_appendInt(int64_t handle, int64_t value);
extern "C" int64_t jit_buffer_appendChar(int64_t handle, int64_t codepoint);
extern "C" int64_t jit_buffer_appendLine(int64_t handle);
extern "C" int64_t jit_buffer_appendSpaces(int64_t handle, int64_t count);
extern "C" int64_t jit_buffer_length(int64_t handle);
extern "C" int64_t jit_buffer_capacity(int64_t handle);
extern "C" int64_t jit_buffer_getByte(int64_t handle, int64_t index);
extern "C" void* jit_buffer_toString(int64_t handle);
extern "C" int64_t jit_buffer_activeCount();
extern "C" void* jit_harness_read_line();
extern "C" int64_t jit_harness_eof();
extern "C" int64_t jit_harness_last_line_truncated();
extern "C" int64_t jit_harness_write_line(void* strPtr);
extern "C" int64_t jit_harness_write(void* strPtr);
extern "C" int64_t jit_harness_flush();
extern "C" int64_t jit_harness_log(void* strPtr);
extern "C" int64_t jit_harness_logEvent(void* levelPtr, void* messagePtr, int64_t fieldsVal);
extern "C" int64_t jit_harness_metricAdd(void* namePtr, int64_t delta);
extern "C" int64_t jit_harness_metricSet(void* namePtr, int64_t value);
extern "C" int64_t jit_harness_metricGet(void* namePtr);
extern "C" void* jit_harness_metricRender();
extern "C" int64_t jit_harness_metricReset();
extern "C" void* jit_harness_traceStart(void* namePtr);
extern "C" int64_t jit_harness_traceEnd(void* spanPtr, void* statusPtr);
extern "C" int64_t jit_harness_traceParent(void* headerPtr);
extern "C" void* jit_harness_traceCurrent();
extern "C" void* jit_harness_traceRender();
extern "C" int64_t jit_harness_traceReset();
extern "C" int64_t jit_harness_bytesRead();
extern "C" int64_t jit_harness_bytesWritten();
extern "C" int64_t jit_harness_linesRead();
extern "C" int64_t jit_harness_resetMetrics();
extern "C" int64_t jit_harness_listenUnix(void* pathPtr);
extern "C" int64_t jit_harness_acceptUnix();
extern "C" int64_t jit_harness_closeUnix();
extern "C" void* jit_harness_env(void* namePtr);
extern "C" int64_t jit_harness_setCapabilities(int64_t mask);
extern "C" int64_t jit_harness_capabilities();
extern "C" int64_t jit_harness_jobOpen(void* idPtr);
extern "C" int64_t jit_harness_jobClose(void* idPtr);
extern "C" int64_t jit_harness_jobCancel(void* idPtr);
extern "C" int64_t jit_harness_jobIsCancelled(void* idPtr);
extern "C" int64_t jit_harness_jobActiveCount();
extern "C" int64_t jit_harness_setMaxJobs(int64_t maxJobs);
extern "C" int64_t jit_harness_sessionOpen(void* idPtr);
extern "C" int64_t jit_harness_sessionClose(void* idPtr);
extern "C" int64_t jit_harness_sessionExists(void* idPtr);
extern "C" int64_t jit_harness_sessionCount();
extern "C" void* jit_harness_runWorker(void* scriptPtr, void* inputPtr, int64_t timeoutMs);
extern "C" int64_t jit_harness_jobStoreInit(void* directoryPtr);
extern "C" void* jit_harness_jobStoreSubmit(void* scriptPtr, void* idempotencyKeyPtr,
                                            int64_t timeoutMs);
extern "C" void* jit_harness_jobStoreGet(void* jobIdPtr);
extern "C" void* jit_harness_jobStoreList(int64_t limit, int64_t offset);
extern "C" void* jit_harness_jobStoreCancel(void* jobIdPtr, int64_t graceMs);
extern "C" void* jit_harness_jobStoreHealth();
extern "C" int64_t jit_harness_store_open(void* pathPtr);
extern "C" int64_t jit_harness_store_close(int64_t handle);
extern "C" int64_t jit_harness_store_sync(int64_t handle);
extern "C" int64_t jit_harness_store_compact(int64_t handle);
extern "C" void* jit_harness_store_stats(int64_t handle);
extern "C" void* jit_harness_store_last_error();
extern "C" int64_t jit_harness_cache_set(int64_t handle, void* keyPtr, void* valuePtr, int64_t ttlMs);
extern "C" void* jit_harness_cache_get(int64_t handle, void* keyPtr);
extern "C" int64_t jit_harness_cache_delete(int64_t handle, void* keyPtr);
extern "C" int64_t jit_harness_session_set(int64_t handle, void* keyPtr, void* valuePtr);
extern "C" void* jit_harness_session_get(int64_t handle, void* keyPtr);
extern "C" int64_t jit_harness_session_delete(int64_t handle, void* keyPtr);
extern "C" int64_t jit_harness_queue_push(int64_t handle, void* queuePtr, void* payloadPtr);
extern "C" void* jit_harness_queue_claim(int64_t handle, void* queuePtr, int64_t visibilityMs);
extern "C" int64_t jit_harness_queue_last_claim_id(int64_t handle);
extern "C" int64_t jit_harness_queue_ack(int64_t handle, int64_t id);
extern "C" int64_t jit_harness_queue_nack(int64_t handle, int64_t id);
extern "C" void* jit_claw_crawl_file(const char* path);
extern "C" void* jit_claw_crawl_string(const char* content);
extern "C" void* jit_claw_select(void* elementsPtr, const char* selector);
extern "C" int64_t jit_claw_save_csv(const char* path, void* elementsPtr);
extern "C" int64_t jit_claw_save_json(const char* path, void* elementsPtr);
extern "C" void* jit_crypto_random_bytes(int64_t length);
extern "C" void* jit_crypto_sha256(void* dataPtr);
extern "C" void* jit_crypto_sha256_hex(void* dataPtr);
extern "C" void* jit_crypto_sha512(void* dataPtr);
extern "C" void* jit_crypto_sha512_hex(void* dataPtr);
extern "C" void* jit_crypto_hmac_sha256(void* keyPtr, void* messagePtr);
extern "C" void* jit_crypto_hmac_sha256_hex(void* keyPtr, void* messagePtr);
extern "C" void* jit_crypto_hmac_sha512(void* keyPtr, void* messagePtr);
extern "C" void* jit_crypto_hmac_sha512_hex(void* keyPtr, void* messagePtr);
extern "C" void* jit_crypto_pbkdf2_hmac_sha256(void* passwordPtr, void* saltPtr,
                                               int64_t iterations, int64_t length);
extern "C" void* jit_crypto_pbkdf2_hmac_sha256_hex(void* passwordPtr, void* saltPtr,
                                                   int64_t iterations, int64_t length);
extern "C" void* jit_crypto_pbkdf2_hmac_sha512(void* passwordPtr, void* saltPtr,
                                               int64_t iterations, int64_t length);
extern "C" void* jit_crypto_pbkdf2_hmac_sha512_hex(void* passwordPtr, void* saltPtr,
                                                   int64_t iterations, int64_t length);
extern "C" void* jit_crypto_hkdf_sha256(void* ikmPtr, void* saltPtr, void* infoPtr,
                                        int64_t length);
extern "C" int64_t jit_crypto_constant_time_equal(void* leftPtr, void* rightPtr);
extern "C" void* jit_crypto_chacha20_poly1305_encrypt(void* keyPtr, void* noncePtr,
                                                     void* plaintextPtr, void* aadPtr);
extern "C" void* jit_crypto_chacha20_poly1305_decrypt(void* keyPtr, void* noncePtr,
                                                     void* ciphertextPtr, void* aadPtr);
extern "C" void* jit_crypto_hex_encode(void* dataPtr);
extern "C" void* jit_crypto_hex_decode(void* textPtr);
extern "C" void* jit_crypto_base64_encode(void* dataPtr);
extern "C" void* jit_crypto_base64_decode(void* textPtr);
extern "C" void* jit_crypto_base64url_encode(void* dataPtr);
extern "C" void* jit_crypto_base64url_decode(void* textPtr);
extern "C" void* jit_crypto_x25519_public(void* privateKeyPtr);
extern "C" void* jit_crypto_x25519_shared(void* privateKeyPtr, void* peerPtr);
extern "C" void* jit_crypto_p256_public(void* privateKeyPtr);
extern "C" void* jit_crypto_p256_sign(void* privateKeyPtr, void* messagePtr);
extern "C" int64_t jit_crypto_p256_verify(void* publicKeyPtr, void* messagePtr, void* signaturePtr);
extern "C" void* jit_crypto_ed25519_public(void* seedPtr);
extern "C" void* jit_crypto_ed25519_sign(void* seedPtr, void* messagePtr);
extern "C" int64_t jit_crypto_ed25519_verify(void* publicKeyPtr, void* messagePtr, void* signaturePtr);
extern "C" int64_t jit_crypto_x509_verify(void* leafPtr, void* rootPtr, void* hostnamePtr, int64_t unixTime);
extern "C" int64_t jit_time_millis();
extern "C" int64_t jit_time_nanos();
extern "C" void* g_jitClockFn;
extern "C" uint64_t g_jitTscMul;
extern "C" void jit_init_clock_fn();
extern "C" bool jit_tsc_timer_ready();
extern "C" int64_t jit_time_micros();
extern "C" uint64_t jit_time_clock();
extern "C" void jit_time_sleep(uint64_t bits, int64_t type);
extern "C" int64_t jit_time_timestamp();
extern "C" void* jit_alloc_string(const char* s);  extern "C" void* jit_time_format(const char* fmtPtr);
extern "C" int64_t jit_time_parse_iso8601(const char* textPtr);
extern "C" void* jit_time_format_iso8601(int64_t epochMs);
extern "C" int64_t jit_time_part(int64_t partId);
extern "C" int64_t jit_math_seed(int64_t seed);
extern "C" uint64_t jit_math_random();
extern "C" int64_t jit_math_random_int(uint64_t minBits, int64_t minType, uint64_t maxBits, int64_t maxType, int64_t numArgs);
extern "C" uint64_t jit_math_sqrt(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_abs(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_pow(uint64_t bBits, int64_t bType, uint64_t eBits, int64_t eType);
extern "C" uint64_t jit_math_floor(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_ceil(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_round(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_sin(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_cos(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_tan(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_asin(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_acos(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_atan(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_atan2(uint64_t yBits, int64_t yType, uint64_t xBits, int64_t xType);
extern "C" uint64_t jit_math_log(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_log10(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_exp(uint64_t bits, int64_t type);
extern "C" uint64_t jit_math_min(uint64_t aBits, int64_t aType, uint64_t bBits, int64_t bType);
extern "C" uint64_t jit_math_max(uint64_t aBits, int64_t aType, uint64_t bBits, int64_t bType);
extern "C" uint64_t jit_math_log2(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_exp2(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_expm1(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_log1p(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_cbrt(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_hypot(uint64_t ab, int64_t at, uint64_t bb, int64_t bt);
extern "C" uint64_t jit_math_fma(uint64_t ab, int64_t at, uint64_t bb, int64_t bt, uint64_t cb, int64_t ct);
extern "C" uint64_t jit_math_trunc(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_sign(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_clamp(uint64_t xb, int64_t xt, uint64_t lb, int64_t lt, uint64_t hb, int64_t ht);
extern "C" uint64_t jit_math_lerp(uint64_t ab, int64_t at, uint64_t bb, int64_t bt, uint64_t tb, int64_t tt);
extern "C" uint64_t jit_math_copysign(uint64_t xb, int64_t xt, uint64_t yb, int64_t yt);
extern "C" int64_t jit_math_isnan(uint64_t b, int64_t t);
extern "C" int64_t jit_math_isinf(uint64_t b, int64_t t);
extern "C" int64_t jit_math_isfinite(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_sinh(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_cosh(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_tanh(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_asinh(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_acosh(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_atanh(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_erf(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_erfc(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_gamma(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_lgamma(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_beta(uint64_t ab, int64_t at, uint64_t bb, int64_t bt);
extern "C" int64_t jit_math_gcd(uint64_t ab, int64_t at, uint64_t bb, int64_t bt);
extern "C" int64_t jit_math_lcm(uint64_t ab, int64_t at, uint64_t bb, int64_t bt);
extern "C" int64_t jit_math_modpow(uint64_t bb, int64_t bt, uint64_t eb, int64_t et, uint64_t mb, int64_t mt);
extern "C" int64_t jit_math_modinv(uint64_t ab, int64_t at, uint64_t mb, int64_t mt);
extern "C" int64_t jit_math_isprime(uint64_t b, int64_t t);
extern "C" int64_t jit_math_nextprime(uint64_t b, int64_t t);
extern "C" int64_t jit_math_factorial(uint64_t b, int64_t t);
extern "C" int64_t jit_math_perm(uint64_t nb, int64_t nt, uint64_t kb, int64_t kt);
extern "C" int64_t jit_math_comb(uint64_t nb, int64_t nt, uint64_t kb, int64_t kt);
extern "C" int64_t jit_math_popcnt(uint64_t b, int64_t t);
extern "C" int64_t jit_math_clz(uint64_t b, int64_t t);
extern "C" int64_t jit_math_ctz(uint64_t b, int64_t t);
extern "C" uint64_t jit_math_sum(void* ptr);
extern "C" uint64_t jit_math_mean(void* ptr);
extern "C" uint64_t jit_math_variance(void* ptr);
extern "C" uint64_t jit_math_stddev(void* ptr);
extern "C" uint64_t jit_math_median(void* ptr);
extern "C" uint64_t jit_math_quantile(void* ptr, uint64_t qb, int64_t qt);
extern "C" uint64_t jit_math_covariance(void* aPtr, void* bPtr);
extern "C" uint64_t jit_math_correlation(void* aPtr, void* bPtr);
extern "C" uint64_t jit_math_dot(void* aPtr, void* bPtr);
extern "C" uint64_t jit_math_norm(void* ptr);
extern "C" void* jit_math_normalize(void* ptr);
extern "C" void* jit_math_cross(void* aPtr, void* bPtr);
extern "C" void* jit_math_matmul(void* aPtr, void* bPtr);
extern "C" void* jit_math_mattranspose(void* aPtr);
extern "C" uint64_t jit_math_det(void* aPtr);
extern "C" void* jit_math_solve(void* aPtr, void* bPtr);
extern "C" uint64_t jit_math_integrate(void* ysPtr, uint64_t ab, int64_t at, uint64_t bb, int64_t bt);
extern "C" uint64_t jit_math_diff(uint64_t pb, int64_t pt, uint64_t mb, int64_t mt, uint64_t hb, int64_t ht);
extern "C" uint64_t jit_math_root(void* xsPtr, void* ysPtr);
extern "C" void* jit_math_fft(void* rePtr, void* imPtr);
extern "C" void* jit_math_ifft(void* rePtr, void* imPtr);
extern "C" char* jit_simd_detect();
extern "C" int64_t jit_simd_level();
extern "C" void* jit_simd_add(void* aPtr, void* bPtr);
extern "C" void* jit_simd_sub(void* aPtr, void* bPtr);
extern "C" void* jit_simd_mul(void* aPtr, void* bPtr);
extern "C" uint64_t jit_simd_dot(void* aPtr, void* bPtr);
extern "C" uint64_t jit_simd_sum(void* arrPtr);
extern "C" void* jit_simd_scale(void* arrPtr, uint64_t scalarBits, int64_t scalarType);
extern "C" int64_t jit_simd_sum_loop(int64_t n);
extern "C" void* jit_simd_mul_add(void* arrayPtr, int64_t mulValue, int64_t mulType,
                                  int64_t addValue, int64_t addType);
extern "C" void* jit_map_reserve(void* entriesPtr, int64_t expected, int64_t expectedType);
extern "C" void* jit_simd_add_scalar(void* arrayPtr, int64_t value, int64_t type);
extern "C" void* jit_array_sort(void* arrayPtr);
extern "C" void* jit_csv_parse_file(const char* path);
extern "C" void* jit_json_parse_file(const char* path, int64_t* typePtr);
extern "C" void* jit_json_parse_string(const char* content, int64_t* typePtr);
extern "C" void* jit_csv_parse_string(const char* csvContent);
extern "C" void* jit_io_read_file(const char* path);
extern "C" int64_t jit_io_write_file(const char* path, const char* content);
extern "C" int64_t jit_io_append_file(const char* path, const char* content);
extern "C" int64_t jit_io_write_file_atomic(const char* path, const char* content);
extern "C" int64_t jit_fs_path_exists(const char* path);
extern "C" void* jit_io_read_line();
extern "C" void* jit_io_read_stdin();
extern "C" void* jit_io_input(const char* prompt);
extern "C" void* jit_json_stringify_typed(int64_t val, int64_t explicitType);
extern "C" void* jit_json_stringify_pretty(int64_t val, int64_t explicitType, int64_t indentVal);
extern "C" void* jit_json_stringify_compact(int64_t val, int64_t explicitType);
extern "C" void* jit_json_stringify(int64_t val);
JITValueResult jitJsonParseStringDirect(const char* data, size_t length);
extern "C" int64_t jit_json_is_valid(void* strPtr);
extern "C" void* jit_json_last_error();
extern "C" void* jit_json_scan_token(void* strPtr, int64_t offset);
extern "C" void* jit_json_tokenize(void* strPtr);
extern "C" JITValueResult jit_json_pointer_get(int64_t val, int64_t explicitType,
                                               int64_t pointerVal, int64_t pointerType);
extern "C" JITValueResult jit_json_merge_patch(int64_t targetVal, int64_t targetType,
                                               int64_t patchVal, int64_t patchType);
extern "C" int64_t jit_json_stream_create();
extern "C" int64_t jit_json_stream_free(int64_t handle);
extern "C" int64_t jit_json_stream_reset(int64_t handle);
extern "C" int64_t jit_json_stream_feed(int64_t handle, void* chunkPtr);
extern "C" int64_t jit_json_stream_finish(int64_t handle);
extern "C" int64_t jit_json_stream_status(int64_t handle);
extern "C" int64_t jit_json_stream_token_count(int64_t handle);
extern "C" void* jit_json_stream_error(int64_t handle);
extern "C" void* jit_json_stream_value(int64_t handle, int64_t* typePtr);
extern "C" int64_t jit_csv_write_file(const char* path, void* arrayPtr);
extern "C" void* jit_ai_zeros(int64_t r, int64_t c);
extern "C" void* jit_ai_ones(int64_t r, int64_t c);
extern "C" void* jit_ai_full(int64_t r, int64_t c, uint64_t valBits);
extern "C" void* jit_ai_randn(int64_t r, int64_t c);
extern "C" void* jit_ai_randu(int64_t r, int64_t c);
extern "C" void* jit_ai_add(void* aPtr, void* bPtr);
extern "C" void* jit_ai_sub(void* aPtr, void* bPtr);
extern "C" void* jit_ai_mul(void* aPtr, void* bPtr);
extern "C" void* jit_ai_div(void* aPtr, void* bPtr);
extern "C" void* jit_ai_scale(void* aPtr, uint64_t scalarBits);
extern "C" uint64_t jit_ai_sum(void* aPtr);
extern "C" uint64_t jit_ai_mean(void* aPtr);
extern "C" uint64_t jit_ai_max(void* aPtr);
extern "C" uint64_t jit_ai_min(void* aPtr);
extern "C" int64_t jit_ai_argmax(void* aPtr);
extern "C" int64_t jit_ai_argmin(void* aPtr);
extern "C" uint64_t jit_ai_dot(void* aPtr, void* bPtr);
extern "C" void* jit_ai_matmul(void* aPtr, void* bPtr, int64_t m, int64_t k, int64_t n);
extern "C" void* jit_ai_transpose(void* aPtr, int64_t rows, int64_t cols);
extern "C" void* jit_ai_relu(void* aPtr);
extern "C" void* jit_ai_sigmoid(void* aPtr);
extern "C" void* jit_ai_tanh(void* aPtr);
extern "C" void* jit_ai_softmax(void* aPtr);
extern "C" int64_t jit_ai_load_model(const char* path);
extern "C" int64_t jit_ai_save_model(int64_t modelId, const char* path);
extern "C" void* jit_ai_get_model_info(int64_t modelId);
extern "C" int64_t jit_ai_model_num_layers(int64_t modelId);
extern "C" void* jit_ai_predict(int64_t modelId, void* inputPtr);
extern "C" int64_t jit_ai_sequential(void* layersArrPtr);
extern "C" uint64_t jit_ai_train(int64_t modelId, void* xDataPtr, void* yDataPtr, void* configPtr);
extern "C" void* jit_ai_leaky_relu(void* aPtr, uint64_t alphaBits);
extern "C" void* jit_ai_gelu(void* aPtr);
extern "C" void* jit_ai_silu(void* aPtr);
extern "C" uint64_t jit_ai_mse_loss(void* predPtr, void* targetPtr);
extern "C" uint64_t jit_ai_l1_loss(void* predPtr, void* targetPtr);
extern "C" uint64_t jit_ai_bce_loss(void* predPtr, void* targetPtr);
extern "C" uint64_t jit_ai_cross_entropy_loss(void* predPtr, void* targetPtrOrIdx);
extern "C" uint64_t jit_ai_huber_loss(void* predPtr, void* targetPtr, uint64_t deltaBits);
extern "C" void* jit_ai_layer(const char* typeStr, int64_t inSize, int64_t outSize, uint64_t paramBits);
extern "C" void* jit_ai_linear(int64_t inSize, int64_t outSize);
extern "C" void* jit_ai_dropout(uint64_t paramBits);
extern "C" void* jit_ai_layer_norm(void* xPtr, void* gammaPtr, void* betaPtr, uint64_t epsBits);
extern "C" void* jit_ai_one_hot(int64_t idx, int64_t numClasses);
extern "C" int64_t jit_ai_shape(void* arrPtr);
extern "C" void* jit_ai_flatten(void* arrPtr);
extern "C" int64_t jit_ai_sample_token(void* logitsPtr, uint64_t tempBits);
extern "C" void* jit_ai_embedding(void* tablePtr, int64_t tokenIdx, int64_t embedDim);
extern "C" void* jit_ai_top_k(void* logitsPtr, int64_t k);
extern "C" void* jit_ai_xavier_init(int64_t fanIn, int64_t fanOut);
extern "C" void* jit_ai_he_init(int64_t fanIn, int64_t fanOut);
extern "C" void* jit_ai_sgd_update(void* wPtr, void* gPtr, uint64_t lrBits);
extern "C" void* jit_ai_adam_update(void* wPtr, void* gPtr, void* mPtr, void* vPtr, uint64_t lrBits, uint64_t b1Bits, uint64_t b2Bits, int64_t t, uint64_t epsBits);
extern "C" void* jit_ai_clip_grad_norm(void* gPtr, uint64_t maxNormBits);
extern "C" int64_t jit_http_server_create(int64_t port);
extern "C" int64_t jit_http_tls_connect(void* hostPtr, int64_t port, void* caPtr, void* serverNamePtr, void* alpnPtr);
extern "C" int64_t jit_http_tls_listen(int64_t port, void* certPtr, void* keyPtr, void* alpnPtr, void* bindPtr);
extern "C" int64_t jit_http_tls_accept(int64_t serverHandle);
extern "C" void* jit_http_tls_read(int64_t handle, int64_t maxBytes);
extern "C" int64_t jit_http_tls_write(int64_t handle, void* dataPtr);
extern "C" int64_t jit_http_tls_close(int64_t handle);
extern "C" void* jit_http_tls_alpn(int64_t handle);
extern "C" void* jit_http_tls_last_error();
extern "C" void* jit_http_h2_get(void* urlPtr, void* caPtr, int64_t timeoutMs);
extern "C" int64_t jit_http_h2_serve(int64_t port, void* certPtr, void* keyPtr, void* bodyPtr, int64_t maxRequests, void* bindPtr);
extern "C" void* jit_http_h2_last_error();
extern "C" int64_t jit_http_ws_client(void* hostPtr, int64_t port, void* pathPtr, int64_t timeoutMs);
extern "C" int64_t jit_http_ws_listen(int64_t port, void* bindPtr, int64_t timeoutMs);
extern "C" int64_t jit_http_ws_accept(int64_t serverHandle);
extern "C" int64_t jit_http_ws_send(int64_t handle, void* dataPtr);
extern "C" int64_t jit_http_ws_send_binary(int64_t handle, void* dataPtr);
extern "C" void* jit_http_ws_recv(int64_t handle, int64_t maxBytes);
extern "C" int64_t jit_http_ws_ping(int64_t handle, void* dataPtr);
extern "C" int64_t jit_http_ws_close(int64_t handle, int64_t code, void* reasonPtr);
extern "C" int64_t jit_http_ws_close_handle(int64_t handle);
extern "C" int64_t jit_http_ws_last_opcode(int64_t handle);
extern "C" void* jit_http_ws_last_error();
extern "C" int64_t jit_http_server_route(int64_t serverId, const char* method, const char* path, int64_t handlerVal, int64_t handlerType);
extern "C" int64_t jit_http_server_listen(int64_t serverId);
extern "C" int64_t jit_http_server_listen_async(int64_t serverId);
extern "C" int64_t jit_http_server_port(int64_t serverId);
extern "C" int64_t jit_http_server_stop(int64_t serverId);
extern "C" int64_t jit_http_route(const char* method, const char* path, int64_t handlerVal, int64_t handlerType);
extern "C" int64_t jit_http_serve(int64_t port);
extern "C" void* jit_http_parse(const char* jsonStr);
extern "C" void* jit_http_stringify(void* mapPtr);
extern "C" void* jit_http_get(void* urlPtr);
extern "C" void* jit_http_post(void* urlPtr, void* bodyPtr, void* contentTypePtr);
extern "C" void* jit_http_server_stats(int64_t serverId);
extern "C" void* jit_http_response(int64_t status, void* headersPtr, int64_t bodyVal, int64_t bodyType);
extern "C" void* jit_http_request(void* methodPtr, void* urlPtr, void* headersPtr, void* bodyPtr, int64_t timeoutMs);
extern "C" int64_t jit_http_unix_server(const char* path);
extern "C" int64_t jit_http_use(int64_t serverId, int64_t handlerVal, int64_t handlerType);
extern "C" int64_t jit_http_stream_start(int64_t status, void* headersPtr);
extern "C" int64_t jit_http_stream_write(int64_t handle, const char* data);
extern "C" int64_t jit_http_stream_event(int64_t handle, const char* event, const char* data, const char* id);
extern "C" int64_t jit_http_stream_end(int64_t handle);
extern "C" int64_t jit_http_next();
extern "C" void* jit_http_cookie_parse(const char* header);
extern "C" void* jit_http_cookie_serialize(const char* name, const char* value, void* attrsPtr);
extern "C" void* jit_http_parse_multipart(const char* body, const char* contentType);
extern "C" int64_t jit_regex_is_valid(const char* pattern);
extern "C" int64_t jit_regex_is_match(const char* pattern, const char* text);
extern "C" int64_t jit_regex_full_match(const char* pattern, const char* text);
extern "C" void* jit_regex_find(const char* pattern, const char* text);
extern "C" void* jit_regex_find_all(const char* pattern, const char* text);
extern "C" void* jit_regex_split(const char* pattern, const char* text);
extern "C" void* jit_regex_replace_all(const char* pattern, const char* text, const char* replacement);

extern "C" int64_t jit_sys_file_open(const char* path, int64_t mode);
extern "C" void* jit_sys_file_read(int64_t handle, int64_t count);
extern "C" int64_t jit_sys_file_write(int64_t handle, const char* data);
extern "C" int64_t jit_sys_file_seek(int64_t handle, int64_t offset, int64_t whence);
extern "C" int64_t jit_sys_file_close(int64_t handle);
extern "C" int64_t jit_sys_file_flush(int64_t handle);
extern "C" int64_t jit_sys_file_size(const char* path);
extern "C" int64_t jit_sys_file_exists(const char* path);
extern "C" int64_t jit_sys_is_dir(const char* path);
extern "C" int64_t jit_sys_is_file(const char* path);
extern "C" void* jit_sys_list_dir(const char* path);
extern "C" int64_t jit_sys_mkdir(const char* path);
extern "C" int64_t jit_sys_mkdir_all(const char* path);
extern "C" int64_t jit_sys_remove(const char* path);
extern "C" int64_t jit_sys_remove_all(const char* path);
extern "C" int64_t jit_sys_rename(const char* oldPath, const char* newPath);
extern "C" void* jit_sys_cwd();
extern "C" int64_t jit_sys_chdir(const char* path);
extern "C" void* jit_sys_args();
extern "C" void* jit_sys_env(const char* name);
extern "C" void* jit_sys_which(const char* program);
extern "C" int64_t jit_sys_set_env(const char* name, const char* value);
extern "C" int64_t jit_sys_pid();
extern "C" int64_t jit_sys_wait_signal(int64_t timeoutMs);
extern "C" void jit_sys_exit(int64_t code);
extern "C" void* jit_sys_run_process(const char* program, void* argsPtr, const char* input, int64_t timeoutMs);
extern "C" void* jit_sys_path_join(const char* base, const char* child);
extern "C" void* jit_sys_path_dirname(const char* path);
extern "C" void* jit_sys_path_basename(const char* path);
extern "C" void* jit_sys_path_ext(const char* path);
extern "C" void* jit_sys_path_normalize(const char* path);
extern "C" void* jit_sys_path_abs(const char* path);
extern "C" int64_t jit_sys_copy(const char* src, const char* dst);
extern "C" int64_t jit_sys_move(const char* src, const char* dst);
extern "C" void* jit_sys_temp_dir();
extern "C" void* jit_sys_temp_file(const char* prefix);
extern "C" void* jit_sys_read_lines(const char* path);
extern "C" int64_t jit_sys_write_atomic(const char* path, const char* content);
extern "C" void* jit_sys_walk(const char* root);
extern "C" void* jit_sys_glob(const char* pattern);
extern "C" void* jit_sys_parse_args(void* argsPtr);
extern "C" void* jit_sys_parse_command(void* argsPtr, void* specsPtr);
extern "C" void* jit_sys_format_help(const char* appName, const char* description, void* specsPtr);
extern "C" void* jit_sys_capture(const char* program, void* argsPtr, int64_t timeoutMs);

extern "C" int64_t jit_bm_mmap(int64_t size, int64_t protFlags);
extern "C" int64_t jit_bm_munmap(int64_t handle);
extern "C" int64_t jit_bm_mprotect(int64_t handle, int64_t protFlags);
extern "C" int64_t jit_bm_mmap_exec(int64_t size);
extern "C" int64_t jit_bm_protect_rx(int64_t handle);
extern "C" int64_t jit_bm_protect_rw(int64_t handle);
extern "C" int64_t jit_bm_munmap_exec(int64_t handle);
extern "C" int64_t jit_bm_call_fn0(int64_t handle);
extern "C" int64_t jit_bm_call_fn1(int64_t handle, int64_t a0);
extern "C" int64_t jit_bm_call_fn2(int64_t handle, int64_t a0, int64_t a1);
extern "C" int64_t jit_bm_call_fn3(int64_t handle, int64_t a0, int64_t a1, int64_t a2);
extern "C" int64_t jit_bm_call_fn4(int64_t handle, int64_t a0, int64_t a1, int64_t a2, int64_t a3);
extern "C" int64_t jit_bm_madvise(int64_t handle, int64_t advice);
extern "C" int64_t jit_bm_memfd_create(const char* name);
extern "C" int64_t jit_bm_region_size(int64_t handle);
extern "C" int64_t jit_bm_read_byte(int64_t handle, int64_t offset);
extern "C" int64_t jit_bm_write_byte(int64_t handle, int64_t offset, int64_t value);
extern "C" int64_t jit_bm_read_i32(int64_t handle, int64_t offset);
extern "C" int64_t jit_bm_write_i32(int64_t handle, int64_t offset, int64_t value);
extern "C" int64_t jit_bm_read_u32(int64_t handle, int64_t offset);
extern "C" int64_t jit_bm_write_u32(int64_t handle, int64_t offset, int64_t value);
extern "C" int64_t jit_bm_read_u64(int64_t handle, int64_t offset);
extern "C" int64_t jit_bm_write_u64(int64_t handle, int64_t offset, int64_t value);
extern "C" int64_t jit_bm_read_f32_bits(int64_t handle, int64_t offset);
extern "C" int64_t jit_bm_write_f32_bits(int64_t handle, int64_t offset, int64_t bits);
extern "C" int64_t jit_bm_page_size();
extern "C" int64_t jit_bm_cpu_count();
extern "C" int64_t jit_bm_numa_nodes();
extern "C" void* jit_bm_get_affinity();
extern "C" int64_t jit_bm_set_affinity(void* cpusPtr);
extern "C" int64_t jit_bm_monotonic_ns();
extern "C" int64_t jit_bm_monotonic_raw_ns();
extern "C" void* jit_bm_get_rlimit(int64_t resource);
extern "C" int64_t jit_bm_set_rlimit(int64_t resource, int64_t soft, int64_t hard);
extern "C" int64_t jit_bm_eventfd(int64_t initial, int64_t flags);
extern "C" int64_t jit_bm_eventfd_write(int64_t handle, int64_t value);
extern "C" int64_t jit_bm_eventfd_read(int64_t handle);
extern "C" int64_t jit_bm_timerfd(int64_t intervalMs);
extern "C" int64_t jit_bm_timerfd_drain(int64_t handle);
extern "C" int64_t jit_bm_signalfd(int64_t sigNum);
extern "C" int64_t jit_bm_epoll_create();
extern "C" int64_t jit_bm_epoll_ctl(int64_t epHandle, int64_t op, int64_t fdHandle, int64_t events);
extern "C" void* jit_bm_epoll_wait(int64_t epHandle, int64_t timeoutMs);
extern "C" void* jit_bm_pipe_pair();
extern "C" int64_t jit_bm_write_fd(int64_t handle, const char* data);
extern "C" void* jit_bm_read_fd(int64_t handle, int64_t maxBytes);
extern "C" int64_t jit_bm_sendfile(int64_t outHandle, int64_t inHandle, int64_t count);
extern "C" int64_t jit_bm_splice(int64_t inHandle, int64_t outHandle, int64_t count);
extern "C" int64_t jit_bm_close_fd(int64_t handle);
extern "C" int64_t jit_bm_active_regions();
extern "C" int64_t jit_bm_active_fds();
extern "C" int64_t jit_bm_read_i64(int64_t handle, int64_t offset);
extern "C" int64_t jit_bm_write_i64(int64_t handle, int64_t offset, int64_t value);
extern "C" int64_t jit_bm_read_f64_bits(int64_t handle, int64_t offset);
extern "C" int64_t jit_bm_write_f64_bits(int64_t handle, int64_t offset, int64_t bits);
extern "C" int64_t jit_bm_zero_region(int64_t handle);
extern "C" int64_t jit_bm_fill_region(int64_t handle, int64_t offset, int64_t length, int64_t byteValue);
extern "C" int64_t jit_bm_copy_region(int64_t dstHandle, int64_t dstOffset, int64_t srcHandle, int64_t srcOffset, int64_t length);
extern "C" int64_t jit_bm_write_bytes(int64_t handle, int64_t offset, const char* data);
extern "C" void* jit_bm_read_bytes(int64_t handle, int64_t offset, int64_t length);
extern "C" int64_t jit_bm_cpu_cache_line();
extern "C" int64_t jit_bm_yield_cpu();
extern "C" int64_t jit_bm_realtime_ns();
extern "C" int64_t jit_bm_sleep_ns(int64_t durationNs);
extern "C" int64_t jit_bm_last_errno();
extern "C" void* jit_bm_errno_name(int64_t code);
extern "C" int64_t jit_bm_ftruncate_fd(int64_t handle, int64_t length);
extern "C" int64_t jit_bm_lseek_fd(int64_t handle, int64_t offset, int64_t whence);

extern "C" int64_t jit_net_tcp_listen(const char* host, int64_t port);
extern "C" int64_t jit_net_tcp_connect(const char* host, int64_t port);
extern "C" int64_t jit_net_tcp_accept(int64_t listenerHandle);
extern "C" int64_t jit_net_unix_listen(const char* path);
extern "C" int64_t jit_net_unix_connect(const char* path);
extern "C" int64_t jit_net_unix_accept(int64_t listenerHandle);
extern "C" int64_t jit_net_send(int64_t handle, const char* data);
extern "C" void* jit_net_recv(int64_t handle, int64_t maxBytes);
extern "C" int64_t jit_net_close(int64_t handle);
extern "C" int64_t jit_net_local_port(int64_t handle);
extern "C" int64_t jit_net_set_timeout(int64_t handle, int64_t timeoutMs);
extern "C" int64_t jit_net_udp_bind(const char* host, int64_t port);
extern "C" int64_t jit_net_udp_send_to(int64_t handle, const char* host, int64_t port, const char* data);
extern "C" void* jit_net_udp_recv_from(int64_t handle, int64_t maxBytes);

extern "C" int64_t jit_sync_mutex_create();
extern "C" int64_t jit_sync_mutex_lock(int64_t handle);
extern "C" int64_t jit_sync_mutex_unlock(int64_t handle);
extern "C" int64_t jit_sync_mutex_free(int64_t handle);
extern "C" int64_t jit_sync_mutex_is_locked(int64_t handle);
extern "C" int64_t jit_sync_sem_create(int64_t initial);
extern "C" int64_t jit_sync_sem_wait(int64_t handle);
extern "C" int64_t jit_sync_sem_post(int64_t handle);
extern "C" int64_t jit_sync_sem_free(int64_t handle);
extern "C" int64_t jit_sync_channel_create(int64_t capacity);
extern "C" int64_t jit_sync_channel_send(int64_t handle, int64_t value);
extern "C" int64_t jit_sync_channel_recv(int64_t handle);
extern "C" int64_t jit_sync_channel_try_recv(int64_t handle);
extern "C" int64_t jit_sync_channel_close(int64_t handle);
extern "C" int64_t jit_sync_channel_free(int64_t handle);
extern "C" int64_t jit_sync_channel_size(int64_t handle);
extern "C" int64_t jit_sync_cancel_create();
extern "C" int64_t jit_sync_cancel_set(int64_t handle);
extern "C" int64_t jit_sync_cancel_is_set(int64_t handle);
extern "C" int64_t jit_sync_cancel_free(int64_t handle);
extern "C" int64_t jit_sync_atomic_create(int64_t initial);
extern "C" int64_t jit_sync_atomic_add(int64_t handle, int64_t delta);
extern "C" int64_t jit_sync_atomic_get(int64_t handle);
extern "C" int64_t jit_sync_atomic_set(int64_t handle, int64_t value);
extern "C" int64_t jit_sync_atomic_cas(int64_t handle, int64_t expected, int64_t desired);
extern "C" int64_t jit_sync_rwlock_create();
extern "C" int64_t jit_sync_rwlock_lock_read(int64_t handle);
extern "C" int64_t jit_sync_rwlock_lock_write(int64_t handle);
extern "C" int64_t jit_sync_rwlock_unlock_read(int64_t handle);
extern "C" int64_t jit_sync_rwlock_unlock_write(int64_t handle);
extern "C" int64_t jit_sync_rwlock_free(int64_t handle);
extern "C" int64_t jit_sync_rwlock_is_locked(int64_t handle);
extern "C" int64_t jit_sync_waitgroup_create();
extern "C" int64_t jit_sync_waitgroup_add(int64_t handle, int64_t delta);
extern "C" int64_t jit_sync_waitgroup_done(int64_t handle);
extern "C" int64_t jit_sync_waitgroup_wait(int64_t handle);
extern "C" int64_t jit_sync_waitgroup_count(int64_t handle);
extern "C" int64_t jit_sync_waitgroup_free(int64_t handle);

extern "C" int64_t jit_orch_create(const char* program, void* argsPtr);
extern "C" int64_t jit_orch_set_cwd(int64_t handle, const char* path);
extern "C" int64_t jit_orch_set_env(int64_t handle, const char* name, const char* value);
extern "C" int64_t jit_orch_set_capabilities(int64_t handle, int64_t mask);
extern "C" int64_t jit_orch_set_timeout(int64_t handle, int64_t timeoutMs);
extern "C" int64_t jit_orch_set_max_output(int64_t handle, int64_t maxBytes);
extern "C" int64_t jit_orch_set_cancel_token(int64_t handle, int64_t tokenHandle);
extern "C" int64_t jit_orch_start(int64_t handle);
extern "C" void* jit_orch_status(int64_t handle);
extern "C" void* jit_orch_wait(int64_t handle, int64_t timeoutMs);
extern "C" void* jit_orch_read_stdout(int64_t handle, int64_t maxBytes);
extern "C" void* jit_orch_read_stderr(int64_t handle, int64_t maxBytes);
extern "C" int64_t jit_orch_write_stdin(int64_t handle, const char* data);
extern "C" int64_t jit_orch_close_stdin(int64_t handle);
extern "C" int64_t jit_orch_signal(int64_t handle, int64_t signalNumber);
extern "C" void* jit_orch_cancel(int64_t handle, int64_t graceMs);
extern "C" int64_t jit_orch_close(int64_t handle);
extern "C" int64_t jit_orch_active_count();
extern "C" void* jit_orch_health();

extern "C" void* jit_edit_replace_exact(const char* path, const char* target, const char* replacement);
extern "C" void* jit_edit_replace_unique(const char* path, const char* target, const char* replacement);
extern "C" void* jit_edit_preview_replace(const char* path, const char* target, const char* replacement);
extern "C" void* jit_edit_replace_regex(const char* path, const char* pattern, const char* replacement);
extern "C" void* jit_edit_replace_range(const char* path, int64_t startLine, int64_t endLine, const char* replacement);
extern "C" void* jit_edit_insert_lines(const char* path, int64_t afterLine, const char* text);
extern "C" void* jit_edit_delete_range(const char* path, int64_t startLine, int64_t endLine);
extern "C" void* jit_edit_read_lines(const char* path, int64_t startLine, int64_t endLine);
extern "C" void* jit_edit_diff_text(const char* oldText, const char* newText, const char* label);
extern "C" void* jit_edit_diff_file(const char* path, const char* newText);
extern "C" void* jit_edit_replace_first(const char* path, const char* target, const char* replacement);
extern "C" void* jit_edit_replace_last(const char* path, const char* target, const char* replacement);
extern "C" void* jit_edit_replace_nth(const char* path, const char* target, const char* replacement, int64_t n);
extern "C" void* jit_edit_replace_in_range(const char* path, int64_t startLine, int64_t endLine, const char* target, const char* replacement);
extern "C" void* jit_edit_replace_batch(const char* path, void* targetsPtr, void* replacementsPtr);
extern "C" int64_t jit_edit_count_lines(const char* path);
extern "C" void* jit_edit_find_lines(const char* path, const char* needle);
extern "C" void* jit_edit_find_regex_lines(const char* path, const char* pattern);

extern "C" void* jit_codegen_languages();
extern "C" int64_t jit_codegen_has_language(const char* lang);
extern "C" void* jit_codegen_presets();
extern "C" void* jit_codegen_module(const char* lang, void* specPtr);
extern "C" void* jit_codegen_class(const char* lang, void* specPtr);
extern "C" void* jit_codegen_fn(const char* lang, void* specPtr);
extern "C" void* jit_codegen_if_else(const char* lang, void* specPtr);
extern "C" void* jit_codegen_match(const char* lang, void* specPtr);
extern "C" void* jit_codegen_loop(const char* lang, void* specPtr);
extern "C" void* jit_codegen_try_catch(const char* lang, void* specPtr);
extern "C" void* jit_codegen_html(void* nodePtr);
extern "C" void* jit_codegen_css(void* specPtr);
extern "C" void* jit_codegen_project(const char* preset, void* specPtr);
extern "C" void* jit_codegen_tree(const char* rootDir, void* manifestPtr, void* optsPtr);
extern "C" void* jit_codegen_remove(const char* rootDir, void* targetsPtr, void* optsPtr);
extern "C" void* jit_codegen_ephemeral(const char* rootDir, void* manifestPtr, int64_t ttlMs, void* optsPtr);
extern "C" void* jit_codegen_sweep(const char* rootDir, void* ledgerPtr, void* optsPtr);
extern "C" void* jit_codegen_plan(const char* rootDir, void* manifestPtr, void* optsPtr);
extern "C" void* jit_codegen_rollback(const char* rootDir, void* ledgerPtr, void* optsPtr);
extern "C" void* jit_codegen_inject(const char* path, void* specPtr, void* optsPtr);
extern "C" void* jit_codegen_crud(const char* stack, const char* entity, const char* fields, void* optsPtr);

extern "C" [[noreturn]] void jit_throw_arithmetic_error(int64_t isOverflow);

namespace nevaarize {

inline void emitXorReg(CodeBuffer& buf, X64Reg reg) {
    uint8_t r = static_cast<uint8_t>(reg);
    bool high = r >= 8;
    buf.emit8(0x48 | (high ? 0x05 : 0));
    buf.emit8(0x31);
    buf.emit8(0xC0 | ((r & 0x7) << 3) | (r & 0x7));
}

inline void emitMovImm64(CodeBuffer& buf, X64Reg reg, uint64_t imm) {
    uint8_t r = static_cast<uint8_t>(reg);
    bool high = r >= 8;
    buf.emit8(0x48 | (high ? 0x01 : 0));
    buf.emit8(0xB8 + (r & 0x7));
    buf.emit64(imm);
}

inline void emitCmpRegReg64Raw(CodeBuffer& buf, X64Reg a, X64Reg b) {
    bool ah = static_cast<uint8_t>(a) >= 8;
    bool bh = static_cast<uint8_t>(b) >= 8;
    buf.emit8(0x48 | (bh ? 0x04 : 0) | (ah ? 0x01 : 0));
    buf.emit8(0x39);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(b) & 0x7) << 3) | (static_cast<uint8_t>(a) & 0x7));
}

inline void emitSubRegRegRaw(CodeBuffer& buf, X64Reg dst, X64Reg src) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (sh ? 0x04 : 0) | (dh ? 0x01 : 0));
    buf.emit8(0x29);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
}

inline void emitTestReg64Raw(CodeBuffer& buf, X64Reg reg) {
    bool h = static_cast<uint8_t>(reg) >= 8;
    buf.emit8(0x48 | (h ? 0x05 : 0));
    buf.emit8(0x85);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(reg) & 0x7) << 3) | (static_cast<uint8_t>(reg) & 0x7));
}

inline void emitCmpRegImm32Raw(CodeBuffer& buf, X64Reg reg, int32_t imm) {
    bool h = static_cast<uint8_t>(reg) >= 8;
    buf.emit8(0x48 | (h ? 0x01 : 0));
    buf.emit8(0x81);
    buf.emit8(static_cast<uint8_t>(0xF8 | (static_cast<uint8_t>(reg) & 0x7)));
    buf.emit32(static_cast<uint32_t>(imm));
}

inline void emitAddRegImm32Raw(CodeBuffer& buf, X64Reg reg, int32_t imm) {
    bool h = static_cast<uint8_t>(reg) >= 8;
    buf.emit8(0x48 | (h ? 0x01 : 0));
    buf.emit8(0x81);
    buf.emit8(static_cast<uint8_t>(0xC0 | (static_cast<uint8_t>(reg) & 0x7)));
    buf.emit32(static_cast<uint32_t>(imm));
}

inline void emitMovsxdReg32Raw(CodeBuffer& buf, X64Reg dst, X64Reg src) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (dh ? 0x04 : 0) | (sh ? 0x01 : 0));
    buf.emit8(0x63);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(src) & 0x7));
}

inline void emitLoadDisp8_32Raw(CodeBuffer& buf, X64Reg dst, X64Reg base, int8_t disp) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    buf.emit8(0x40 | (dh ? 0x04 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x40 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(base) & 0x7));
    buf.emit8(static_cast<uint8_t>(disp));
}

inline void emitStoreIndexed64Raw(CodeBuffer& buf, X64Reg base, X64Reg index, X64Reg src) {
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    uint8_t i = static_cast<uint8_t>(index) & 0x7;
    uint8_t s = static_cast<uint8_t>(src) & 0x7;
    bool bh = static_cast<uint8_t>(base) >= 8;
    bool ih = static_cast<uint8_t>(index) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (sh ? 0x04 : 0) | (ih ? 0x02 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x89);
    bool needDisp = (b == 5);
    buf.emit8((needDisp ? 0x44 : 0x04) | (s << 3));
    buf.emit8(static_cast<uint8_t>(0xC0 | (i << 3) | b));
    if (needDisp) buf.emit8(0x00);
}

inline void emitStoreIndexed32Raw(CodeBuffer& buf, X64Reg base, X64Reg index, X64Reg src) {
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    uint8_t i = static_cast<uint8_t>(index) & 0x7;
    uint8_t s = static_cast<uint8_t>(src) & 0x7;
    bool bh = static_cast<uint8_t>(base) >= 8;
    bool ih = static_cast<uint8_t>(index) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    if (bh || ih || sh) buf.emit8(0x40 | (sh ? 0x04 : 0) | (ih ? 0x02 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x89);
    if (b == 5) {
        buf.emit8(0x44 | (s << 3));
        buf.emit8(static_cast<uint8_t>(0x80 | (i << 3) | b));
        buf.emit8(0x00);
    } else {
        buf.emit8(0x04 | (s << 3));
        buf.emit8(static_cast<uint8_t>(0x80 | (i << 3) | b));
    }
}

inline void emitLoadDisp32Raw(CodeBuffer& buf, X64Reg dst, X64Reg base, int32_t disp) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    buf.emit8(0x48 | (dh ? 0x04 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x80 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(base) & 0x7));
    buf.emit32(static_cast<uint32_t>(disp));
}

inline void emitStoreDisp32ImmZero(CodeBuffer& buf, int32_t disp) {
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(disp));
    buf.emit32(0);
}

inline void emitStoreDisp32Raw(CodeBuffer& buf, X64Reg base, int32_t disp, X64Reg src) {
    bool sh = static_cast<uint8_t>(src) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    buf.emit8(0x48 | (sh ? 0x04 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x89);
    buf.emit8(0x80 | ((static_cast<uint8_t>(src) & 0x7) << 3) | (static_cast<uint8_t>(base) & 0x7));
    buf.emit32(static_cast<uint32_t>(disp));
}

inline void emitMulRegReg64Raw(CodeBuffer& buf, X64Reg dst, X64Reg src) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (dh ? 0x04 : 0) | (sh ? 0x01 : 0));
    buf.emit8(0x0F); buf.emit8(0xAF);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(src) & 0x7));
}

inline void emitImulRegRegImm8Raw(CodeBuffer& buf, X64Reg dst, X64Reg src, int8_t imm) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (dh ? 0x04 : 0) | (sh ? 0x01 : 0));
    buf.emit8(0x6B);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(src) & 0x7));
    buf.emit8(static_cast<uint8_t>(imm));
}

inline void emitAndRegReg64Raw(CodeBuffer& buf, X64Reg dst, X64Reg src) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (sh ? 0x04 : 0) | (dh ? 0x01 : 0));
    buf.emit8(0x21);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
}

inline void emitAddRegReg64Raw(CodeBuffer& buf, X64Reg dst, X64Reg src) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool sh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (sh ? 0x04 : 0) | (dh ? 0x01 : 0));
    buf.emit8(0x01);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
}

inline void emitCmpMemReg64Raw(CodeBuffer& buf, X64Reg base, int32_t disp, X64Reg reg) {
    bool bh = static_cast<uint8_t>(base) >= 8;
    bool rh = static_cast<uint8_t>(reg) >= 8;
    buf.emit8(0x48 | (rh ? 0x04 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x39);
    buf.emit8(0x80 | ((static_cast<uint8_t>(reg) & 0x7) << 3) | (static_cast<uint8_t>(base) & 0x7));
    if ((static_cast<uint8_t>(base) & 0x7) == 4) buf.emit8(0x24);
    buf.emit32(static_cast<uint32_t>(disp));
}

inline void emitCmpMemImm8Raw(CodeBuffer& buf, X64Reg base, int32_t disp, uint8_t imm) {
    bool bh = static_cast<uint8_t>(base) >= 8;
    if (bh) buf.emit8(0x41);
    buf.emit8(0x80);
    bool shortDisp = disp >= -128 && disp <= 127;
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    buf.emit8((shortDisp ? 0x40 : 0x80) | (0x07 << 3) | b);
    if (b == 4) buf.emit8(0x24);
    if (shortDisp) buf.emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
    else buf.emit32(static_cast<uint32_t>(disp));
    buf.emit8(imm);
}

inline void emitMovzxMem8Raw(CodeBuffer& buf, X64Reg dst, X64Reg base, int32_t disp) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    if (dh || bh) buf.emit8(0x40 | (dh ? 0x04 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x0F); buf.emit8(0xB6);
    bool shortDisp = disp >= -128 && disp <= 127;
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    uint8_t d = static_cast<uint8_t>(dst) & 0x7;
    buf.emit8((shortDisp ? 0x40 : 0x80) | (d << 3) | b);
    if (b == 4) buf.emit8(0x24);
    if (shortDisp) buf.emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
    else buf.emit32(static_cast<uint32_t>(disp));
}

inline void emitStoreMemImm8Raw(CodeBuffer& buf, X64Reg base, int32_t disp, uint8_t imm) {
    bool bh = static_cast<uint8_t>(base) >= 8;
    if (bh) buf.emit8(0x41);
    buf.emit8(0xC6);
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    bool shortDisp = disp >= -128 && disp <= 127;
    buf.emit8((shortDisp ? 0x40 : 0x80) | b);
    if (b == 4) buf.emit8(0x24);
    if (shortDisp) buf.emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
    else buf.emit32(static_cast<uint32_t>(disp));
    buf.emit8(imm);
}

inline void emitCmpMemImm32Raw(CodeBuffer& buf, X64Reg base, int32_t disp, int32_t imm) {
    bool bh = static_cast<uint8_t>(base) >= 8;
    if (bh) buf.emit8(0x41);
    buf.emit8(0x81);
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    bool shortDisp = disp >= -128 && disp <= 127;
    buf.emit8((shortDisp ? 0x40 : 0x80) | 0x38 | b);
    if (b == 4) buf.emit8(0x24);
    if (shortDisp) buf.emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
    else buf.emit32(static_cast<uint32_t>(disp));
    buf.emit32(static_cast<uint32_t>(imm));
}
inline void emitStoreMemImm32Raw(CodeBuffer& buf, X64Reg base, int32_t disp, uint32_t imm) {
    bool bh = static_cast<uint8_t>(base) >= 8;
    if (bh) buf.emit8(0x41);
    buf.emit8(0xC7);
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    bool shortDisp = disp >= -128 && disp <= 127;
    buf.emit8((shortDisp ? 0x40 : 0x80) | b);
    if (b == 4) buf.emit8(0x24);
    if (shortDisp) buf.emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
    else buf.emit32(static_cast<uint32_t>(disp));
    buf.emit32(imm);
}
inline void emitAddMemImm32Raw(CodeBuffer& buf, X64Reg base, int32_t disp, int32_t imm) {
    bool bh = static_cast<uint8_t>(base) >= 8;
    buf.emit8(0x48 | (bh ? 0x01 : 0));
    buf.emit8(0x81);
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    buf.emit8(0x80 | b);
    if (b == 4) buf.emit8(0x24);
    buf.emit32(static_cast<uint32_t>(disp));
    buf.emit32(static_cast<uint32_t>(imm));
}

inline void emitLoadIndexedSizedRaw(CodeBuffer& buf, X64Reg dst, X64Reg base, X64Reg index,
                                     int scaleShift, bool signExtend32) {
    uint8_t d = static_cast<uint8_t>(dst) & 0x7;
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    uint8_t i = static_cast<uint8_t>(index) & 0x7;
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    bool ih = static_cast<uint8_t>(index) >= 8;
    buf.emit8(0x48 | (dh ? 0x04 : 0) | (ih ? 0x02 : 0) | (bh ? 0x01 : 0));
    buf.emit8(signExtend32 ? 0x63 : 0x8B);
    if (b == 5) {
        buf.emit8(0x44 | (d << 3));
        buf.emit8(static_cast<uint8_t>((scaleShift << 6) | (i << 3) | b));
        buf.emit8(0x00);
    } else {
        buf.emit8(0x04 | (d << 3));
        buf.emit8(static_cast<uint8_t>((scaleShift << 6) | (i << 3) | b));
    }
}

inline void emitLoadIndexedByteRaw(CodeBuffer& buf, X64Reg dst, X64Reg base, X64Reg index) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    bool ih = static_cast<uint8_t>(index) >= 8;
    buf.emit8(0x40 | (dh ? 0x04 : 0) | (ih ? 0x02 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x0F); buf.emit8(0xB6);
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    uint8_t d = static_cast<uint8_t>(dst) & 0x7;
    uint8_t i = static_cast<uint8_t>(index) & 0x7;
    if (b == 5) {
        buf.emit8(0x44 | (d << 3));
        buf.emit8(static_cast<uint8_t>((i << 3) | b));
        buf.emit8(0x00);
    } else {
        buf.emit8(0x04 | (d << 3));
        buf.emit8(static_cast<uint8_t>((i << 3) | b));
    }
}

inline void emitFloatComparison(CodeBuffer& buf, BinaryOp op, X64Reg dstReg) {
    bool dstHi = static_cast<uint8_t>(dstReg) >= 8;
    uint8_t dstCode = static_cast<uint8_t>(dstReg) & 0x7;

    if (op == BinaryOp::LT || op == BinaryOp::LTE) {
        buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC8);
        uint8_t setcc = (op == BinaryOp::LT) ? 0x97 : 0x93;
        buf.emit8(0x40 | (dstHi ? 0x01 : 0));
        buf.emit8(0x0F); buf.emit8(setcc); buf.emit8(0xC0 | dstCode);
    } else if (op == BinaryOp::GT || op == BinaryOp::GTE) {
        buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
        uint8_t setcc = (op == BinaryOp::GT) ? 0x97 : 0x93;
        buf.emit8(0x40 | (dstHi ? 0x01 : 0));
        buf.emit8(0x0F); buf.emit8(setcc); buf.emit8(0xC0 | dstCode);
    } else {
        X64Reg tmpReg = (dstReg == X64Reg::RAX) ? X64Reg::RCX : X64Reg::RAX;
        uint8_t tmpCode = static_cast<uint8_t>(tmpReg);
        buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
        buf.emit8(0x50 + tmpCode);
        if (op == BinaryOp::EQ) {
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x0F); buf.emit8(0x94); buf.emit8(0xC0 | dstCode);
            buf.emit8(0x40);
            buf.emit8(0x0F); buf.emit8(0x9B); buf.emit8(0xC0 | tmpCode);
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x20); buf.emit8(0xC0 | (tmpCode << 3) | dstCode);
        } else {
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x0F); buf.emit8(0x95); buf.emit8(0xC0 | dstCode);
            buf.emit8(0x40);
            buf.emit8(0x0F); buf.emit8(0x9A); buf.emit8(0xC0 | tmpCode);
            buf.emit8(0x40 | (dstHi ? 0x01 : 0));
            buf.emit8(0x08); buf.emit8(0xC0 | (tmpCode << 3) | dstCode);
        }
        buf.emit8(0x58 + tmpCode);
    }

    buf.emit8(0x48 | (dstHi ? 0x05 : 0));
    buf.emit8(0x0F); buf.emit8(0xB6);
    buf.emit8(0xC0 | (dstCode << 3) | dstCode);
}

inline void emitCheckedIntDivMod(CodeBuffer& buf, X64Reg lhsReg, X64Reg rhsReg,
                                 bool isMod, const bool regInUse[16],
                                 bool divisorPositive = false, bool sumQuotRem = false) {
    if (divisorPositive) {
        X64Reg divReg = rhsReg;
        std::vector<X64Reg> saved;
        auto pushSaved = [&](X64Reg reg) {
            bool high = static_cast<uint8_t>(reg) >= 8;
            if (high) buf.emit8(0x41);
            buf.emit8(static_cast<uint8_t>(0x50 + (static_cast<uint8_t>(reg) & 7)));
            saved.push_back(reg);
        };
        if (rhsReg == X64Reg::RAX || rhsReg == X64Reg::RDX) {
            const X64Reg candidates[] = {X64Reg::RCX, X64Reg::R8, X64Reg::R9,
                                         X64Reg::R10, X64Reg::R11, X64Reg::RSI,
                                         X64Reg::RDI, X64Reg::RBX};
            bool found = false;
            for (X64Reg cand : candidates) {
                if (cand == lhsReg) continue;
                if (!regInUse[static_cast<int>(cand)]) {
                    divReg = cand;
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (X64Reg cand : candidates) {
                    if (cand == lhsReg) continue;
                    divReg = cand;
                    pushSaved(cand);
                    found = true;
                    break;
                }
            }
            if (!found) {
                divReg = X64Reg::RCX;
            }
            bool rhsHi = static_cast<uint8_t>(rhsReg) >= 8;
            bool divHi = static_cast<uint8_t>(divReg) >= 8;
            buf.emit8(0x48 | (rhsHi ? 0x04 : 0) | (divHi ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rhsReg) & 7) << 3) |
                       (static_cast<uint8_t>(divReg) & 7));
        }
        if (lhsReg != X64Reg::RAX && rhsReg != X64Reg::RAX &&
            regInUse[static_cast<int>(X64Reg::RAX)]) {
            pushSaved(X64Reg::RAX);
        }
        if (lhsReg != X64Reg::RDX && rhsReg != X64Reg::RDX &&
            regInUse[static_cast<int>(X64Reg::RDX)]) {
            pushSaved(X64Reg::RDX);
        }
        if (lhsReg != X64Reg::RAX) {
            bool hi = static_cast<uint8_t>(lhsReg) >= 8;
            buf.emit8(0x48 | (hi ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lhsReg) & 7) << 3) | 0);
        }
        buf.emit8(0x48); buf.emit8(0x99);
        bool divHi = static_cast<uint8_t>(divReg) >= 8;
        buf.emit8(divHi ? 0x49 : 0x48);
        buf.emit8(0xF7);
        buf.emit8(0xF8 | (static_cast<uint8_t>(divReg) & 7));
        if (sumQuotRem) {
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xD0); // add rax, rdx
        }
        X64Reg srcReg = sumQuotRem ? X64Reg::RAX : (isMod ? X64Reg::RDX : X64Reg::RAX);
        if (lhsReg != srcReg) {
            bool dstHi = static_cast<uint8_t>(lhsReg) >= 8;
            bool srcHi = static_cast<uint8_t>(srcReg) >= 8;
            buf.emit8(0x48 | (srcHi ? 0x04 : 0) | (dstHi ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(srcReg) & 7) << 3) |
                       (static_cast<uint8_t>(lhsReg) & 7));
        }
        for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
            bool high = static_cast<uint8_t>(*it) >= 8;
            if (high) buf.emit8(0x41);
            buf.emit8(static_cast<uint8_t>(0x58 + (static_cast<uint8_t>(*it) & 7)));
        }
        return;
    }
    bool saveRax = regInUse[static_cast<int>(X64Reg::RAX)] && lhsReg != X64Reg::RAX;
    bool saveRdx = regInUse[static_cast<int>(X64Reg::RDX)] && lhsReg != X64Reg::RDX;
    bool saveRcx = regInUse[static_cast<int>(X64Reg::RCX)] && lhsReg != X64Reg::RCX;

    if (saveRax) buf.emit8(0x50);
    if (saveRdx) buf.emit8(0x52);
    if (saveRcx) buf.emit8(0x51);

    if (static_cast<uint8_t>(rhsReg) >= 8) buf.emit8(0x41);
    buf.emit8(0x50 | (static_cast<uint8_t>(rhsReg) & 0x7));
    if (static_cast<uint8_t>(lhsReg) >= 8) buf.emit8(0x41);
    buf.emit8(0x50 | (static_cast<uint8_t>(lhsReg) & 0x7));
    buf.emit8(0x58);
    buf.emit8(0x59);

    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9);
    buf.emit8(0x75); size_t jnzZero = buf.getOffset(); buf.emit8(0);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
    buf.emit8(0x31); buf.emit8(0xFF);
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_throw_arithmetic_error));
    buf.emit8(0xFF); buf.emit8(0xD0);
    buf.patch8(jnzZero, static_cast<uint8_t>(buf.getOffset() - (jnzZero + 1)));

    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF9); buf.emit8(0xFF);
    buf.emit8(0x75); size_t jneNotNegOne = buf.getOffset(); buf.emit8(0);
    emitMovImm64(buf, X64Reg::RDX, 0x8000000000000000ULL);
    buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD0);
    buf.emit8(0x75); size_t jneNotMinInt = buf.getOffset(); buf.emit8(0);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
    buf.emit8(0xBF); buf.emit32(1);
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_throw_arithmetic_error));
    buf.emit8(0xFF); buf.emit8(0xD0);
    size_t okOvTarget = buf.getOffset();
    buf.patch8(jneNotNegOne, static_cast<uint8_t>(okOvTarget - (jneNotNegOne + 1)));
    buf.patch8(jneNotMinInt, static_cast<uint8_t>(okOvTarget - (jneNotMinInt + 1)));

    buf.emit8(0x48); buf.emit8(0x99);
    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF9);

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

inline void emitLoadDisp32(CodeBuffer& buf, X64Reg dst, X64Reg base, int32_t disp) {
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

inline void emitStoreDisp32(CodeBuffer& buf, X64Reg base, int32_t disp, X64Reg src) {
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

extern JIT* g_activeLazyJit;

} // namespace nevaarize

std::string jitTakeRecoveredExceptionMessage();

#endif // NEVAARIZE_JIT_INTERNAL_HPP
