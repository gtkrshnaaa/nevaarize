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

