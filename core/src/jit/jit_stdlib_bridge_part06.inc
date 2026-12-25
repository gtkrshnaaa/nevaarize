extern "C" int64_t jit_json_stream_create() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamCreate();
}

extern "C" int64_t jit_json_stream_free(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamFree(handle);
}

extern "C" int64_t jit_json_stream_reset(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamReset(handle);
}

extern "C" int64_t jit_json_stream_feed(int64_t handle, void* chunkPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(chunkPtr, data, length);
    return nevaarize::stdlib::jsonStreamFeed(handle, std::string(data, length));
}

extern "C" int64_t jit_json_stream_finish(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamFinish(handle);
}

extern "C" int64_t jit_json_stream_status(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamStatus(handle);
}

extern "C" int64_t jit_json_stream_token_count(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::jsonStreamTokenCount(handle);
}

extern "C" void* jit_json_stream_error(int64_t handle) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string error = nevaarize::stdlib::jsonStreamError(handle);
        result = jit_try_alloc_string_copy(error.data(), error.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void* jit_json_stream_value(int64_t handle, int64_t* typePtr) {
    JITExecutionGuard guard;
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        nevaarize::Value value = nevaarize::stdlib::jsonStreamValue(handle);
        res = jit_value_to_result_try(value, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON stream value");
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

extern "C" void* jit_json_scan_token(void* strPtr, int64_t offset) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    JITValueResult res;
    bool failed = false;
    {
        std::string source(data, length);
        size_t start = offset < 0 ? 0 : static_cast<size_t>(offset);
        nevaarize::Value token = nevaarize::stdlib::scanJSONToken(source, start);
        res = jit_value_to_result_try(token, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON token");
    return res.ptr;
}

extern "C" void* jit_json_tokenize(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    JITValueResult res;
    bool failed = false;
    {
        std::string source(data, length);
        nevaarize::Value tokens = nevaarize::stdlib::tokenizeJSON(source);
        res = jit_value_to_result_try(tokens, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON tokens");
    return res.ptr;
}

static void jsonCopyErrorMessage(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) return;
    size_t pos = 0;
    while (source && *source && pos + 1 < capacity) {
        destination[pos++] = *source++;
    }
    destination[pos] = '\0';
}

static nevaarize::Value jsonJitValueToValue(int64_t val, int64_t explicitType,
                                             std::unordered_set<const void*>& active) {
    int64_t type = (explicitType >= 0) ? explicitType : jit_detect_type(val);
    switch (type) {
        case 0:
            return nevaarize::Value::fromInt(val);
        case 1: {
            double number = 0.0;
            std::memcpy(&number, &val, sizeof(number));
            return nevaarize::Value::fromFloat(number);
        }
        case 2:
            return nevaarize::Value::fromBool(val != 0);
        case 3:
            return nevaarize::Value::nil();
        case 4: {
            JITString* str = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(val) - offsetof(JITString, data));
            return nevaarize::Value::fromString(
                std::string(str->data, static_cast<size_t>(str->length)));
        }
        case 5: {
            JITArray* arr = jitRequireArray(reinterpret_cast<void*>(val));
            const void* identity = static_cast<const void*>(arr);
            if (!active.insert(identity).second) {
                throw std::invalid_argument("JSON Merge Patch detected a cyclic container");
            }
            std::vector<nevaarize::Value> items;
            items.reserve(static_cast<size_t>(arr->size));
            for (int64_t i = 0; i < arr->size; ++i) {
                items.push_back(jsonJitValueToValue(
                    jit_array_load_value(arr, i),
                    static_cast<int64_t>(jit_array_elem_type(arr, i)), active));
            }
            active.erase(identity);
            return nevaarize::Value::fromArray(std::move(items));
        }
        case 6: {
            JITMap* map = jitRequireMap(reinterpret_cast<void*>(val));
            const void* identity = static_cast<const void*>(map);
            if (!active.insert(identity).second) {
                throw std::invalid_argument("JSON Merge Patch detected a cyclic container");
            }
            auto mapInst = std::make_shared<nevaarize::MapInstance>();
            for (int64_t i = 0; i < map->capacity; ++i) {
                if (map->entries[i].state != 1) continue;
                nevaarize::Value key = jsonJitValueToValue(
                    map->entries[i].key, static_cast<int64_t>(map->entries[i].keyType), active);
                nevaarize::Value item = jsonJitValueToValue(
                    map->entries[i].value, static_cast<int64_t>(map->entries[i].valType), active);
                mapInst->entries[key] = item;
            }
            active.erase(identity);
            return nevaarize::Value::fromMap(std::move(mapInst));
        }
        default:
            return nevaarize::Value::nil();
    }
}

template <typename Fn>
static JITValueResult jsonBridgeValueInvoke(Fn&& fn) {
    JITValueResult result{nullptr, 3};
    bool outOfMemory = false;
    char error[160];
    error[0] = '\0';
    try {
        nevaarize::Value value = fn();
        result = jit_value_to_result_try(value, outOfMemory);
    } catch (const std::exception& e) {
        jsonCopyErrorMessage(error, sizeof(error), e.what());
    } catch (...) {
        jsonCopyErrorMessage(error, sizeof(error), "JSON runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    if (outOfMemory) jit_raise_runtime_error("Out of memory converting JSON value");
    return result;
}

extern "C" JITValueResult jit_json_pointer_get(int64_t val, int64_t explicitType,
                                                int64_t pointerVal, int64_t pointerType) {
    JITExecutionGuard guard;
    return jsonBridgeValueInvoke([&]() -> nevaarize::Value {
        std::unordered_set<const void*> active;
        nevaarize::Value document = jsonJitValueToValue(val, explicitType, active);
        active.clear();
        nevaarize::Value pointer = jsonJitValueToValue(pointerVal, pointerType, active);
        if (!pointer.isString() || !pointer.stringVal) {
            nevaarize::stdlib::clearJSONError();
            nevaarize::stdlib::setJSONError(0, "JSON pointer must be a string");
            return nevaarize::Value::nil();
        }
        return nevaarize::stdlib::jsonPointerGet(document, *pointer.stringVal);
    });
}

extern "C" JITValueResult jit_json_merge_patch(int64_t targetVal, int64_t targetType,
                                               int64_t patchVal, int64_t patchType) {
    JITExecutionGuard guard;
    return jsonBridgeValueInvoke([&]() -> nevaarize::Value {
        std::unordered_set<const void*> active;
        nevaarize::Value target = jsonJitValueToValue(targetVal, targetType, active);
        active.clear();
        nevaarize::Value patch = jsonJitValueToValue(patchVal, patchType, active);
        return nevaarize::stdlib::jsonMergePatch(target, patch);
    });
}

static inline bool sByteSearch(const char* data, size_t length, char needle) {
    for (size_t i = 0; i < length; ++i) {
        if (data[i] == needle) return true;
    }
    return false;
}

extern "C" int64_t jit_csv_write_file(const char* path, void* arrayPtr) {
    JITExecutionGuard guard;
    if (!path || !arrayPtr) return 0;
    JITArray* rows = jitRequireArray(arrayPtr);
    std::string pathStr(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        pathStr = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
    }
    std::string output;
    for (int64_t r = 0; r < rows->size; ++r) {
        void* rowPtr = reinterpret_cast<void*>(jit_array_load_value(rows, r));
        if (rowPtr) {
            JITArray* row = jit_array_from_data_checked(rowPtr);
            if (!row) continue;
            for (int64_t c = 0; c < row->size; ++c) {
                if (c > 0) output.push_back(',');
                int64_t cellVal = jit_array_load_value(row, c);
                JITString* cellStr = jit_array_elem_type(row, c) == 4
                    ? jit_string_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(cellVal)))
                    : nullptr;
                if (cellStr) {
                    bool needQuote = sByteSearch(cellStr->data, static_cast<size_t>(cellStr->length), ',') ||
                                     sByteSearch(cellStr->data, static_cast<size_t>(cellStr->length), '"') ||
                                     sByteSearch(cellStr->data, static_cast<size_t>(cellStr->length), '\n');
                    if (needQuote) output.push_back('"');
                    for (int64_t ci = 0; ci < cellStr->length; ++ci) {
                        char ch = cellStr->data[ci];
                        if (ch == '"') output += "\"\"";
                        else output.push_back(ch);
                    }
                    if (needQuote) output.push_back('"');
                }
            }
        }
        output.push_back('\n');
    }
    return nevaarize::stdio_io::writeFile(pathStr, output, false) ? 1 : 0;
}

// --- AI Module Bridges ---
static std::unordered_map<int64_t, std::shared_ptr<nevaarize::Model>> jit_ai_models;
static int64_t jit_ai_next_model_id = 1;

static double jit_get_array_num(JITArray* arr, size_t i) {
    return jit_array_num_at(arr, static_cast<int64_t>(i));
}

static void jit_set_array_float(JITArray* arr, size_t i, double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, sizeof(double));
    arr->data[i] = static_cast<int64_t>(bits);
}

static int64_t jit_ai_tensor_total(int64_t r, int64_t c) {
    if (r < 0 || c < 0) jit_raise_runtime_error("Tensor dimensions cannot be negative");
    if (r == 0) return 0;
    if (c == 0) return r;
    if (r > (1ll << 40) / c) jit_raise_runtime_error("Tensor shape overflows addressable memory");
    return r * c;
}

extern "C" void* jit_ai_zeros(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, 0.0);
    return ptr;
}

extern "C" void* jit_ai_ones(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, 1.0);
    return ptr;
}

extern "C" void* jit_ai_full(int64_t r, int64_t c, uint64_t valBits) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    double val;
    std::memcpy(&val, &valBits, sizeof(double));
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, val);
    return ptr;
}

extern "C" void* jit_ai_randn(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    static std::mt19937 gen(1337);
    std::normal_distribution<double> dist(0.0, 1.0);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, dist(gen));
    return ptr;
}

extern "C" void* jit_ai_randu(int64_t r, int64_t c) {
    JITExecutionGuard guard;
    int64_t total = jit_ai_tensor_total(r, c);
    static std::mt19937 gen(1337);
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    void* ptr = jit_alloc_typed_array(total, 1);
    JITArray* arr = jitRequireArray(ptr);
    for (int64_t i = 0; i < total; ++i) jit_set_array_float(arr, i, dist(gen));
    return ptr;
}

struct JITAIBinaryView {
    JITArray* a = nullptr;
    JITArray* b = nullptr;
    int64_t size = 0;
};

[[noreturn]] static void jit_ai_raise_shape_mismatch(const char* opName) {
    char message[96];
    size_t pos = 0;
    auto append = [&](const char* text) {
        while (text && *text && pos + 1 < sizeof(message)) {
            message[pos++] = *text++;
        }
    };
    append("Tensor shape mismatch in ");
    append(opName ? opName : "tensor operation");
    message[pos] = '\0';
    jit_raise_runtime_error(message);
}

static JITAIBinaryView jit_ai_binary_view(void* aPtr, void* bPtr, const char* opName) {
    if (!aPtr || !bPtr) jit_raise_runtime_error("Tensor operation requires two arrays");
    JITArray* a = jitRequireArray(aPtr);
    JITArray* b = jitRequireArray(bPtr);
    if (a->size == 0 || b->size == 0) {
        if (a->size == b->size) return {a, b, 0};
        jit_ai_raise_shape_mismatch(opName);
    }
    if (a->size == b->size) return {a, b, a->size};
    if (a->size > b->size && a->size % b->size == 0) return {a, b, a->size};
    if (b->size > a->size && b->size % a->size == 0) return {a, b, b->size};
    jit_ai_raise_shape_mismatch(opName);
}

static inline double jit_ai_binary_element(JITArray* arr, int64_t index, int64_t total) {
    if (arr->size == total) return jit_get_array_num(arr, index);
    return jit_get_array_num(arr, index % arr->size);
}

extern "C" void* jit_ai_add(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Add");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_ai_binary_element(view.a, i, sz) + jit_ai_binary_element(view.b, i, sz));
    }
    return resPtr;
}

extern "C" void* jit_ai_sub(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Sub");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_ai_binary_element(view.a, i, sz) - jit_ai_binary_element(view.b, i, sz));
    }
    return resPtr;
}

extern "C" void* jit_ai_mul(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Mul");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, jit_ai_binary_element(view.a, i, sz) * jit_ai_binary_element(view.b, i, sz));
    }
    return resPtr;
}

extern "C" void* jit_ai_div(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    JITAIBinaryView view = jit_ai_binary_view(aPtr, bPtr, "nn.Div");
    int64_t sz = view.size;
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        double d = jit_ai_binary_element(view.b, i, sz);
        double n = jit_ai_binary_element(view.a, i, sz);
        jit_set_array_float(res, i, d != 0.0 ? (n / d) : 0.0);
    }
    return resPtr;
}

extern "C" void* jit_ai_scale(void* aPtr, uint64_t scalarBits) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    double scalar;
    std::memcpy(&scalar, &scalarBits, sizeof(double));
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(a, i) * scalar);
    }
    return resPtr;
}

extern "C" uint64_t jit_ai_sum(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = jitRequireArray(aPtr);
    double sum = 0.0;
    for (int64_t i = 0; i < a->size; ++i) sum += jit_get_array_num(a, i);
    uint64_t bits;
    std::memcpy(&bits, &sum, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_mean(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return 0;
    JITArray* a = jitRequireArray(aPtr);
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
    JITArray* a = jitRequireArray(aPtr);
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
    JITArray* a = jitRequireArray(aPtr);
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
    JITArray* a = jitRequireArray(aPtr);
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
    JITArray* a = jitRequireArray(aPtr);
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
    JITArray* a = jitRequireArray(aPtr);
    JITArray* b = jitRequireArray(bPtr);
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
    JITArray* a = jitRequireArray(aPtr);
    JITArray* b = jitRequireArray(bPtr);
    if (m <= 0 || k <= 0 || n <= 0) {
        int64_t sz = std::min(a->size, b->size);
        int64_t dim = static_cast<int64_t>(std::sqrt(sz));
        if (dim * dim == sz && dim > 0) {
            m = dim; k = dim; n = dim;
        } else {
            m = 1; k = sz; n = 1;
        }
    }
    if (m <= 0 || k <= 0 || n <= 0) jit_raise_runtime_error("Tensor matmul requires positive dimensions");
    if (m > (1ll << 30) / k || k > (1ll << 30) / n || m > (1ll << 30) / n) {
        jit_raise_runtime_error("Tensor matmul dimensions exceed addressable memory");
    }
    if (a->size < m * k || b->size < k * n) {
        jit_raise_runtime_error("Tensor matmul input shape mismatch");
    }
    void* resPtr = jit_alloc_typed_array_uninit(m * n, 1);
    JITArray* res = reinterpret_cast<JITArray*>(
        static_cast<char*>(resPtr) - offsetof(JITArray, data));
    bool aPacked = a->elemType == JIT_ARRAY_PACKED_INT;
    bool bPacked = b->elemType == JIT_ARRAY_PACKED_INT;
    bool aInt = aPacked || a->elemType == 0;
    bool bInt = bPacked || b->elemType == 0;
    if (aInt && bInt) {
        constexpr int64_t kStackAcc = 128;
        int64_t stackAcc[kStackAcc];
        std::vector<int64_t> heapAcc;
        int64_t* acc = stackAcc;
        if (n > kStackAcc) {
            heapAcc.resize(static_cast<size_t>(n));
            acc = heapAcc.data();
        }
        const int32_t* a32 = reinterpret_cast<const int32_t*>(a->data);
        const int32_t* b32 = reinterpret_cast<const int32_t*>(b->data);
        if (aPacked && bPacked) {
            for (int64_t r = 0; r < m; ++r) {
                std::fill(acc, acc + n, 0);
                const int32_t* arow = a32 + r * k;
                for (int64_t p = 0; p < k; ++p) {
                    int64_t av = static_cast<int64_t>(arow[p]);
                    const int32_t* brow = b32 + p * n;
                    int64_t c = 0;
                    for (; c + 7 < n; c += 8) {
                        acc[c] += av * static_cast<int64_t>(brow[c]);
                        acc[c + 1] += av * static_cast<int64_t>(brow[c + 1]);
                        acc[c + 2] += av * static_cast<int64_t>(brow[c + 2]);
                        acc[c + 3] += av * static_cast<int64_t>(brow[c + 3]);
                        acc[c + 4] += av * static_cast<int64_t>(brow[c + 4]);
                        acc[c + 5] += av * static_cast<int64_t>(brow[c + 5]);
                        acc[c + 6] += av * static_cast<int64_t>(brow[c + 6]);
                        acc[c + 7] += av * static_cast<int64_t>(brow[c + 7]);
                    }
                    for (; c < n; ++c) acc[c] += av * static_cast<int64_t>(brow[c]);
                }
                for (int64_t c = 0; c < n; ++c) {
                    double value = static_cast<double>(acc[c]);
                    uint64_t bits = 0;
                    std::memcpy(&bits, &value, sizeof(bits));
                    res->data[r * n + c] = static_cast<int64_t>(bits);
                }
            }
            return resPtr;
        }
        for (int64_t r = 0; r < m; ++r) {
            std::fill(acc, acc + n, 0);
            for (int64_t p = 0; p < k; ++p) {
                int64_t av = aPacked ? static_cast<int64_t>(a32[r * k + p]) : a->data[r * k + p];
                if (bPacked) {
                    const int32_t* brow = b32 + p * n;
                    for (int64_t c = 0; c < n; ++c) acc[c] += av * brow[c];
                } else {
                    const int64_t* brow = b->data + p * n;
                    for (int64_t c = 0; c < n; ++c) acc[c] += av * brow[c];
                }
            }
            for (int64_t c = 0; c < n; ++c) {
                double value = static_cast<double>(acc[c]);
                uint64_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                res->data[r * n + c] = static_cast<int64_t>(bits);
            }
        }
        return resPtr;
    }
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
    JITArray* a = jitRequireArray(aPtr);
    if (rows <= 0 || cols <= 0) {
        int64_t dim = static_cast<int64_t>(std::sqrt(a->size));
        if (dim * dim == a->size && dim > 0) {
            rows = dim; cols = dim;
        } else {
            rows = 1; cols = a->size;
        }
    }
    if (rows <= 0 || cols <= 0) jit_raise_runtime_error("Tensor transpose requires positive dimensions");
    if (rows > (1ll << 40) / cols || a->size < rows * cols) {
        jit_raise_runtime_error("Tensor transpose shape mismatch");
    }
    void* resPtr = jit_alloc_typed_array(rows * cols, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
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
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, v > 0.0 ? v : 0.0);
    }
    return resPtr;
}

extern "C" void* jit_ai_sigmoid(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, 1.0 / (1.0 + std::exp(-v)));
    }
    return resPtr;
}

extern "C" void* jit_ai_tanh(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        jit_set_array_float(res, i, std::tanh(jit_get_array_num(a, i)));
    }
    return resPtr;
}

extern "C" void* jit_ai_softmax(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    if (a->size == 0) return jit_alloc_typed_array(0, 1);
    double maxVal = jit_get_array_num(a, 0);
    for (int64_t i = 1; i < a->size; ++i) maxVal = std::max(maxVal, jit_get_array_num(a, i));
    double sum = 0.0;
    void* resPtr = nullptr;
    {
        std::vector<double> exps(a->size);
        for (int64_t i = 0; i < a->size; ++i) {
            exps[i] = std::exp(jit_get_array_num(a, i) - maxVal);
            sum += exps[i];
        }
        resPtr = jit_try_alloc_typed_array(a->size, 1);
        if (resPtr) {
            JITArray* res = jit_array_from_data_checked(resPtr);
            for (int64_t i = 0; i < a->size; ++i) {
                jit_set_array_float(res, i, sum > 0.0 ? (exps[i] / sum) : 0.0);
            }
        }
    }
    if (!resPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return resPtr;
}

