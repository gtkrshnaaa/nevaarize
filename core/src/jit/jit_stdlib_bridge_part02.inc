extern "C" void* jit_string_join(void* arrayPtr, void* delimPtr) {
    JITExecutionGuard guard;
    if (!arrayPtr || !delimPtr) return jit_alloc_string("");
    JITArray* arr = jitRequireArray(arrayPtr);
    if (!arr) jit_raise_runtime_error("join requires an array receiver");
    JITString* delim = jitRequireString(delimPtr, "String join delimiter must be a string value");
    nevaarize::RootHandle arrInputRoot(jitGC, arrayPtr);
    nevaarize::RootHandle delimRoot(jitGC, delimPtr);
    const char* delimData = delim->data;
    size_t delimLen = static_cast<size_t>(delim->length);
    const bool homogeneousInts = arr->elemType == 0 || arr->elemType == JIT_ARRAY_PACKED_INT;
    if (homogeneousInts) {
        const bool packed = arr->elemType == JIT_ARRAY_PACKED_INT;
        const int32_t* packedData = reinterpret_cast<const int32_t*>(arr->data);
        size_t upperBound = arr->size > 0 ? static_cast<size_t>(arr->size) * (22 + delimLen) : 0;
        if (upperBound <= 8192) {
            char temp[8192];
            size_t pos = 0;
            for (int64_t i = 0; i < arr->size; ++i) {
                if (i > 0 && delimLen > 0) {
                    std::memcpy(temp + pos, delimData, delimLen);
                    pos += delimLen;
                }
                int64_t value = packed ? static_cast<int64_t>(packedData[i]) : arr->data[i];
                char digits[24];
                size_t len = 0;
                if (value < 0) {
                    temp[pos++] = '-';
                    uint64_t mag = static_cast<uint64_t>(-(value + 1)) + 1u;
                    do { digits[len++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
                } else {
                    uint64_t mag = static_cast<uint64_t>(value);
                    do { digits[len++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
                }
                while (len > 0) temp[pos++] = digits[--len];
            }
            size_t totalLen = pos;
            size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(totalLen));
            void* mem = jitGC.allocateDeferredNoZero(totalBytes);
            if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
            JITString* res = static_cast<JITString*>(mem);
            res->magic = JIT_STRING_MAGIC;
            res->padding = 0;
            res->capacity = static_cast<int64_t>(totalLen);
            res->length = static_cast<int64_t>(totalLen);
            if (totalLen > 0) std::memcpy(res->data, temp, totalLen);
            res->data[totalLen] = '\0';
            return static_cast<void*>(res->data);
        }
        size_t totalLen = arr->size > 1 ? static_cast<size_t>(arr->size - 1) * delimLen : 0;
        char numbers[32];
        for (int64_t i = 0; i < arr->size; ++i) {
            int64_t value = packed ? static_cast<int64_t>(packedData[i]) : arr->data[i];
            int len = 0;
            uint64_t mag = 0;
            if (value < 0) {
                numbers[len++] = '-';
                mag = static_cast<uint64_t>(-(value + 1)) + 1u;
            } else {
                mag = static_cast<uint64_t>(value);
            }
            char digits[24];
            int d = 0;
            do { digits[d++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
            while (d > 0) numbers[len++] = digits[--d];
            totalLen += static_cast<size_t>(len);
        }
        size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(totalLen));
        void* mem = jitGC.allocateDeferredNoZero(totalBytes);
        if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
        JITString* res = static_cast<JITString*>(mem);
        res->magic = JIT_STRING_MAGIC;
        res->padding = 0;
        res->capacity = static_cast<int64_t>(totalLen);
        res->length = static_cast<int64_t>(totalLen);
        char* dst = res->data;
        size_t pos = 0;
        for (int64_t i = 0; i < arr->size; ++i) {
            if (i > 0 && delimLen > 0) {
                std::memcpy(dst + pos, delimData, delimLen);
                pos += delimLen;
            }
            int64_t value = packed ? static_cast<int64_t>(packedData[i]) : arr->data[i];
            int len = 0;
            uint64_t mag = 0;
            if (value < 0) {
                numbers[len++] = '-';
                mag = static_cast<uint64_t>(-(value + 1)) + 1u;
            } else {
                mag = static_cast<uint64_t>(value);
            }
            char digits[24];
            int d = 0;
            do { digits[d++] = static_cast<char>('0' + (mag % 10)); mag /= 10; } while (mag != 0);
            while (d > 0) numbers[len++] = digits[--d];
            std::memcpy(dst + pos, numbers, static_cast<size_t>(len));
            pos += static_cast<size_t>(len);
        }
        dst[pos] = '\0';
        return static_cast<void*>(dst);
    }
    size_t estimated = 0;
    const bool homogeneousStrings = arr->elemType == 4;
    auto elemString = [&](int64_t i) -> JITString* {
        int64_t elemVal = 0;
        if (homogeneousStrings) {
            elemVal = arr->data[i];
        } else {
            if (jit_array_elem_type(arr, i) != 4) return nullptr;
            elemVal = jit_array_load_value(arr, i);
        }
        if (elemVal == 0) return nullptr;
        JITString* part = reinterpret_cast<JITString*>(
            static_cast<char*>(reinterpret_cast<void*>(static_cast<intptr_t>(elemVal))) -
            offsetof(JITString, data));
        if (part->magic != JIT_STRING_MAGIC || part->length < 0) return nullptr;
        return part;
    };
    if (arr->size > 0) estimated = static_cast<size_t>(arr->size - 1) * delimLen;
    for (int64_t i = 0; i < arr->size; ++i) {
        JITString* part = elemString(i);
        if (part) estimated += static_cast<size_t>(part->length);
    }
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(estimated));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
    JITString* res = static_cast<JITString*>(mem);
    res->magic = JIT_STRING_MAGIC;
    res->padding = 0;
    res->capacity = static_cast<int64_t>(estimated);
    res->length = static_cast<int64_t>(estimated);
    char* dst = res->data;
    size_t pos = 0;
    for (int64_t i = 0; i < arr->size; ++i) {
        if (i > 0 && delimLen > 0) {
            std::memcpy(dst + pos, delimData, delimLen);
            pos += delimLen;
        }
        JITString* part = elemString(i);
        if (part && part->length > 0) {
            size_t len = static_cast<size_t>(part->length);
            std::memcpy(dst + pos, part->data, len);
            pos += len;
        }
    }
    dst[pos] = '\0';
    return static_cast<void*>(dst);
}

extern "C" void* jit_string_repeat(void* strPtr, int64_t count) {
    JITExecutionGuard guard;
    if (!strPtr) return jit_alloc_string("");
    JITString* str = jitRequireString(strPtr, "repeat requires a string receiver");
    if (count <= 0) return jit_alloc_string("");
    nevaarize::RootHandle srcRoot(jitGC, strPtr);
    const size_t unit = static_cast<size_t>(str->length);
    if (unit > 0 && static_cast<size_t>(count) > (std::numeric_limits<size_t>::max() / 2) / unit) {
        jit_raise_runtime_error("String repetition length overflow");
    }
    size_t total = unit * static_cast<size_t>(count);
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(total));
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_raise_runtime_error("Out of memory while allocating string");
    JITString* repeated = static_cast<JITString*>(mem);
    repeated->magic = JIT_STRING_MAGIC;
    repeated->padding = 0;
    repeated->capacity = static_cast<int64_t>(total);
    repeated->length = static_cast<int64_t>(total);
    void* result = repeated->data;
    char* dst = static_cast<char*>(result);
    if (unit == 1) {
        if (total > 0) std::memset(dst, str->data[0], total);
    } else if (unit > 0) {
        size_t filled = std::min(unit, total);
        std::memcpy(dst, str->data, filled);
        while (filled < total) {
            size_t chunk = std::min(filled, total - filled);
            std::memcpy(dst + filled, dst, chunk);
            filled += chunk;
        }
    }
    dst[total] = '\0';
    return result;
}

static bool isValidUtf8Bytes(const unsigned char* data, size_t len) {
    size_t i = 0;
    while (i < len) {
        unsigned char c = data[i];
        if (c <= 0x7F) {
            i += 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= len || (data[i + 1] & 0xC0) != 0x80) return false;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= len) return false;
            unsigned char c1 = data[i + 1];
            unsigned char c2 = data[i + 2];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 >= 0xA0) return false;
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= len) return false;
            unsigned char c1 = data[i + 1];
            unsigned char c2 = data[i + 2];
            unsigned char c3 = data[i + 3];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 >= 0x90) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

extern "C" int64_t jit_string_is_valid_utf8(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return 0;
    JITString* str = jitRequireString(strPtr, "isValidUtf8 requires a string receiver");
    return isValidUtf8Bytes(reinterpret_cast<const unsigned char*>(str->data),
                            static_cast<size_t>(str->length)) ? 1 : 0;
}

static int jitDecodeUtf8(const unsigned char* data, size_t len, size_t pos, uint32_t& cp) {
    if (pos >= len) return 0;
    unsigned char c = data[pos];
    if (c <= 0x7F) { cp = c; return 1; }
    if (c >= 0xC2 && c <= 0xDF) {
        if (pos + 1 >= len || (data[pos + 1] & 0xC0) != 0x80) return -1;
        cp = ((c & 0x1F) << 6) | (data[pos + 1] & 0x3F);
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        if (pos + 2 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return -1;
        if (c == 0xE0 && c1 < 0xA0) return -1;
        if (c == 0xED && c1 >= 0xA0) return -1;
        cp = ((c & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (pos + 3 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2], c3 = data[pos + 3];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return -1;
        if (c == 0xF0 && c1 < 0x90) return -1;
        if (c == 0xF4 && c1 >= 0x90) return -1;
        cp = ((c & 0x07) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
        return 4;
    }
    return -1;
}

extern "C" int64_t jit_string_codepoint_count(void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return 0;
    JITString* str = jitRequireString(strPtr, "codePointCount requires a string receiver");
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(str->data);
    size_t length = static_cast<size_t>(str->length);
    int64_t count = 0;
    size_t pos = 0;
    while (pos < length) {
        uint32_t cp = 0;
        int step = jitDecodeUtf8(bytes, length, pos, cp);
        pos += step > 0 ? static_cast<size_t>(step) : 1;
        ++count;
    }
    return count;
}

extern "C" int64_t jit_string_codepoint_at(void* strPtr, int64_t byteOffset) {
    JITExecutionGuard guard;
    if (!strPtr) return -1;
    JITString* str = jitRequireString(strPtr, "codePointAt requires a string receiver");
    const char* data = str->data;
    size_t length = static_cast<size_t>(str->length);
    if (byteOffset < 0 || static_cast<size_t>(byteOffset) >= length) return -1;
    uint32_t cp = 0;
    int step = jitDecodeUtf8(reinterpret_cast<const unsigned char*>(data), length,
                             static_cast<size_t>(byteOffset), cp);
    return step > 0 ? static_cast<int64_t>(cp) : -1;
}

extern "C" void* jit_string_from_codepoint(int64_t codepoint) {
    JITExecutionGuard guard;
    if (codepoint < 0 || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
        jit_raise_runtime_error("Invalid Unicode code point");
    }
    uint32_t cp = static_cast<uint32_t>(codepoint);
    char encoded[4];
    size_t length = 0;
    if (cp <= 0x7F) {
        encoded[0] = static_cast<char>(cp);
        length = 1;
    } else if (cp <= 0x7FF) {
        encoded[0] = static_cast<char>(0xC0 | (cp >> 6));
        encoded[1] = static_cast<char>(0x80 | (cp & 0x3F));
        length = 2;
    } else if (cp <= 0xFFFF) {
        encoded[0] = static_cast<char>(0xE0 | (cp >> 12));
        encoded[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        encoded[2] = static_cast<char>(0x80 | (cp & 0x3F));
        length = 3;
    } else {
        encoded[0] = static_cast<char>(0xF0 | (cp >> 18));
        encoded[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        encoded[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        encoded[3] = static_cast<char>(0x80 | (cp & 0x3F));
        length = 4;
    }
    return jit_alloc_string_n(encoded, static_cast<int64_t>(length));
}

static bool jitExtractString(void* strPtr, const char*& data, size_t& length);
static JITValueResult jit_value_to_result_try(const nevaarize::Value& val, bool& failed);

extern "C" int64_t jit_string_view_root(void* strPtr) {
    JITExecutionGuard guard;
    JITString* str = jitRequireString(strPtr, "viewRoot requires a string value");
    return nevaarize::stdlib::TextViewManager::instance().root(std::string(str->data, static_cast<size_t>(str->length)));
}

extern "C" int64_t jit_string_view_slice(int64_t handle, int64_t start, int64_t length) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().slice(handle, start, length);
}

extern "C" int64_t jit_string_view_length(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().length(handle);
}

extern "C" int64_t jit_string_view_byte_at(int64_t handle, int64_t index) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().byteAt(handle, index);
}

extern "C" void* jit_string_view_to_string(int64_t handle) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string out;
        if (!nevaarize::stdlib::TextViewManager::instance().materialize(handle, out)) {
            result = jit_try_alloc_string_copy("", 0);
        } else {
            result = jit_try_alloc_string_copy(out.data(), out.size());
        }
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_string_view_free(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().release(handle);
}

extern "C" int64_t jit_string_view_active_count() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::TextViewManager::instance().activeCount();
}

extern "C" int64_t jit_buffer_create(int64_t initialCapacity) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().create(initialCapacity);
}

extern "C" int64_t jit_buffer_free(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().release(handle);
}

extern "C" int64_t jit_buffer_clear(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().clear(handle);
}

extern "C" int64_t jit_buffer_reserve(int64_t handle, int64_t capacity) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().reserve(handle, capacity);
}

extern "C" int64_t jit_buffer_append(int64_t handle, void* strPtr) {
    JITExecutionGuard guard;
    if (!strPtr) return -1;
    JITString* str = jit_string_from_data_checked(strPtr);
    if (!str) return -1;
    return nevaarize::stdlib::BufferManager::instance().appendBytes(
        handle, str->data, static_cast<size_t>(str->length));
}

extern "C" int64_t jit_buffer_appendInt(int64_t handle, int64_t value) {
    JITExecutionGuard guard;
    std::string text = nevaarize::formatDecimal(value);
    return nevaarize::stdlib::BufferManager::instance().appendBytes(handle, text.data(), text.size());
}

extern "C" int64_t jit_buffer_appendChar(int64_t handle, int64_t codepoint) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().appendChar(handle, codepoint);
}

extern "C" int64_t jit_buffer_appendLine(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().appendLine(handle);
}

extern "C" int64_t jit_buffer_appendSpaces(int64_t handle, int64_t count) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().appendSpaces(handle, count);
}

extern "C" int64_t jit_buffer_length(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().length(handle);
}

extern "C" int64_t jit_buffer_capacity(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().capacity(handle);
}

extern "C" int64_t jit_buffer_getByte(int64_t handle, int64_t index) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().getByte(handle, index);
}

extern "C" void* jit_buffer_toString(int64_t handle) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string text;
        if (!nevaarize::stdlib::BufferManager::instance().copyToString(handle, text)) {
            result = jit_try_alloc_string_copy("", 0);
        } else {
            result = jit_try_alloc_string_copy(text.data(), text.size());
        }
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_buffer_activeCount() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::BufferManager::instance().activeCount();
}

static NEVAARIZE_HOT_CODE bool jitExtractString(void* strPtr, const char*& data, size_t& length) {
    if (!strPtr) {
        data = "";
        length = 0;
        return false;
    }
    jit_extract_string_view(strPtr, data, length);
    return true;
}

extern "C" NEVAARIZE_HOT_CODE void* jit_harness_read_line() {
    JITExecutionGuard guard;
    auto& runtime = nevaarize::stdlib::HarnessRuntime::instance();
    const char* direct = nullptr;
    size_t directLen = 0;
    int directStatus = runtime.tryReadLineDirect(direct, directLen);
    if (directStatus == 1) {
        void* result = jit_alloc_string_len(static_cast<int64_t>(directLen));
        if (result) {
            if (directLen > 0) std::memcpy(result, direct, directLen);
            static_cast<char*>(result)[directLen] = '\0';
        }
        return result;
    }
    if (directStatus < 0) {
        return jit_alloc_immortal_string("");
    }
    static thread_local std::string line;
    if (!runtime.readLine(line)) {
        return jit_alloc_immortal_string("");
    }
    void* result = jit_alloc_string_len(static_cast<int64_t>(line.size()));
    if (result) {
        if (!line.empty()) std::memcpy(result, line.data(), line.size());
        static_cast<char*>(result)[line.size()] = '\0';
    }
    return result;
}

extern "C" int64_t jit_harness_eof() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().eof() ? 1 : 0;
}

extern "C" int64_t jit_harness_last_line_truncated() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().lastLineTruncated() ? 1 : 0;
}

extern "C" NEVAARIZE_HOT_CODE int64_t jit_harness_write_line(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return nevaarize::stdlib::HarnessRuntime::instance().writeLine(data, length);
}

extern "C" int64_t jit_harness_write(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return nevaarize::stdlib::HarnessRuntime::instance().writeRaw(data, length);
}

extern "C" int64_t jit_harness_flush() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().flushStreams();
}

extern "C" int64_t jit_harness_log(void* strPtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return nevaarize::stdlib::HarnessRuntime::instance().logLine(data, length);
}

static std::string jitHttpJsonEscape(const std::string& input);

static std::string jitHarnessExtractString(void* ptr) {
    if (!ptr) return "";
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(ptr, data, length);
    return std::string(data ? data : "", length);
}

extern "C" int64_t jit_harness_logEvent(void* levelPtr, void* messagePtr, int64_t fieldsVal) {
    JITExecutionGuard guard;
    void* jsonPtr = nullptr;
    if (fieldsVal != 0) {
        if (jit_detect_type(fieldsVal) != 6) {
            return -1;
        }
        jsonPtr = jit_json_stringify(fieldsVal);
    }
    std::string level = jitHarnessExtractString(levelPtr);
    std::string message = jitHarnessExtractString(messagePtr);
    std::string fieldsJson = "{}";
    if (jsonPtr) fieldsJson = jitHarnessExtractString(jsonPtr);
    return nevaarize::stdlib::HarnessRuntime::instance().logEvent(level, message, fieldsJson);
}

extern "C" int64_t jit_harness_metricAdd(void* namePtr, int64_t delta) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricAdd(
        jitHarnessExtractString(namePtr), delta);
}

extern "C" int64_t jit_harness_metricSet(void* namePtr, int64_t value) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricSet(
        jitHarnessExtractString(namePtr), value);
}

extern "C" int64_t jit_harness_metricGet(void* namePtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricGet(
        jitHarnessExtractString(namePtr));
}

extern "C" void* jit_harness_metricRender() {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string rendered = nevaarize::stdlib::HarnessRuntime::instance().metricRender();
        result = jit_try_alloc_string_copy(rendered.data(), rendered.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_harness_metricReset() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().metricReset();
}

extern "C" void* jit_harness_traceStart(void* namePtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    std::string id = nevaarize::stdlib::HarnessRuntime::instance().traceStart(
        jitHarnessExtractString(namePtr));
    result = jit_try_alloc_string_copy(id.data(), id.size());
    if (!result) jit_raise_runtime_error("Out of memory while allocating trace id");
    return result;
}

extern "C" int64_t jit_harness_traceEnd(void* spanPtr, void* statusPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().traceEnd(
        jitHarnessExtractString(spanPtr), jitHarnessExtractString(statusPtr));
}

extern "C" int64_t jit_harness_traceParent(void* headerPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().traceParent(
        jitHarnessExtractString(headerPtr));
}

extern "C" void* jit_harness_traceCurrent() {
    JITExecutionGuard guard;
    void* result = nullptr;
    std::string value = nevaarize::stdlib::HarnessRuntime::instance().traceCurrent();
    result = jit_try_alloc_string_copy(value.data(), value.size());
    if (!result) jit_raise_runtime_error("Out of memory while allocating trace context");
    return result;
}

extern "C" void* jit_harness_traceRender() {
    JITExecutionGuard guard;
    void* result = nullptr;
    std::string value = nevaarize::stdlib::HarnessRuntime::instance().traceRender();
    result = jit_try_alloc_string_copy(value.data(), value.size());
    if (!result) jit_raise_runtime_error("Out of memory while allocating trace render");
    return result;
}

extern "C" int64_t jit_harness_traceReset() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().traceReset();
}

extern "C" int64_t jit_harness_bytesRead() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().bytesRead();
}

extern "C" int64_t jit_harness_bytesWritten() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().bytesWritten();
}

extern "C" int64_t jit_harness_linesRead() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().linesRead();
}

extern "C" int64_t jit_harness_resetMetrics() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().resetMetrics();
}

static std::string jitExtractStringValue(void* strPtr) {
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(strPtr, data, length);
    return std::string(data ? data : "", length);
}

static std::string jitStringArg(const char* ptr) {
    return jitExtractStringValue(const_cast<char*>(ptr));
}

extern "C" int64_t jit_harness_listenUnix(void* pathPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().listenUnix(jitExtractStringValue(pathPtr));
}

extern "C" int64_t jit_harness_acceptUnix() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().acceptUnix();
}

extern "C" int64_t jit_harness_closeUnix() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().closeUnix();
}

extern "C" void* jit_harness_env(void* namePtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string value = nevaarize::stdlib::HarnessRuntime::instance().env(jitExtractStringValue(namePtr));
        result = jit_try_alloc_string_copy(value.data(), value.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_harness_setCapabilities(int64_t mask) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().setCapabilities(mask);
}

extern "C" int64_t jit_harness_capabilities() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().capabilities();
}

extern "C" int64_t jit_harness_jobOpen(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobOpen(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobClose(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobClose(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobCancel(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobCancel(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobIsCancelled(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobIsCancelled(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_jobActiveCount() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().jobActiveCount();
}

extern "C" int64_t jit_harness_setMaxJobs(int64_t maxJobs) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().setMaxJobs(maxJobs);
}

extern "C" int64_t jit_harness_sessionOpen(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionOpen(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_sessionClose(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionClose(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_sessionExists(void* idPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionExists(jitExtractStringValue(idPtr));
}

extern "C" int64_t jit_harness_sessionCount() {
    JITExecutionGuard guard;
    return nevaarize::stdlib::HarnessRuntime::instance().sessionCount();
}

extern "C" int64_t jit_harness_jobStoreInit(void* directoryPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::JobStore::instance().init(
        jitExtractStringValue(directoryPtr));
}

extern "C" void* jit_harness_jobStoreSubmit(void* scriptPtr, void* idempotencyKeyPtr,
                                            int64_t timeoutMs) {
    JITExecutionGuard guard;
    void* packed = nullptr;
    {
        std::string result = nevaarize::stdlib::JobStore::instance().submit(
            jitExtractStringValue(scriptPtr),
            jitExtractStringValue(idempotencyKeyPtr),
            timeoutMs);
        packed = jit_try_alloc_string_copy(result.data(), result.size());
    }
    if (!packed) jit_raise_runtime_error("Out of memory while allocating string");
    return packed;
}

