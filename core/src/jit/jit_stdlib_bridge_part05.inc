extern "C" void* jit_io_read_file(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ) || !path) {
        return jit_alloc_string("");
    }
    {
        JITString* ps = jit_string_from_data_checked(const_cast<char*>(path));
        if (ps && ps->length > 0 && ps->data[0] == '/') {
            int fd = ::open(ps->data, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                char smallBuf[4096];
                ssize_t first = -1;
                do {
                    first = ::read(fd, smallBuf, sizeof(smallBuf));
                } while (first < 0 && errno == EINTR);
                if (first >= 0 && first < static_cast<ssize_t>(sizeof(smallBuf))) {
                    int64_t len = static_cast<int64_t>(first);
                    void* data = jitAllocStringUninitLen(len);
                    char* dst = static_cast<char*>(data);
                    if (len > 0) std::memcpy(dst, smallBuf, static_cast<size_t>(len));
                    ::close(fd);
                    JITString* res = reinterpret_cast<JITString*>(dst - offsetof(JITString, data));
                    res->length = len;
                    dst[len] = '\0';
                    return data;
                }
                if (first > 0) {
                    struct stat st;
                    if (::fstat(fd, &st) == 0 && st.st_size >= first && st.st_size < (1ll << 40)) {
                        int64_t len = static_cast<int64_t>(st.st_size);
                        void* data = jitAllocStringUninitLen(len);
                        char* dst = static_cast<char*>(data);
                        std::memcpy(dst, smallBuf, static_cast<size_t>(first));
                        size_t done = static_cast<size_t>(first);
                        while (done < static_cast<size_t>(len)) {
                            ssize_t got = ::read(fd, dst + done, static_cast<size_t>(len) - done);
                            if (got <= 0) break;
                            done += static_cast<size_t>(got);
                        }
                        ::close(fd);
                        JITString* res = reinterpret_cast<JITString*>(dst - offsetof(JITString, data));
                        res->length = static_cast<int64_t>(done);
                        dst[done] = '\0';
                        return data;
                    }
                }
                ::close(fd);
            }
        }
    }
    bool readOk = false;
    void* result = nullptr;
    {
        std::string pathStr = jitResolveIOPath(path);
        std::string content;
        readOk = nevaarize::stdio_io::readFile(pathStr, content);
        if (readOk) result = jit_try_alloc_string_copy(content.data(), content.size());
    }
    if (!result) {
        if (!readOk) {
            result = jit_try_alloc_string_copy("", 0);
            if (result) return result;
        }
        jit_raise_runtime_error("Out of memory while allocating string");
    }
    return result;
}

extern "C" int64_t jit_io_write_file(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE) || !path || !content) return 0;
    {
        JITString* ps = jit_string_from_data_checked(const_cast<char*>(path));
        JITString* cs = jit_string_from_data_checked(const_cast<char*>(content));
        if (ps && cs && ps->length > 0 && ps->data[0] == '/') {
            int fd = ::open(ps->data, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
            if (fd < 0) return 0;
            const size_t size = static_cast<size_t>(cs->length);
            const char* src = cs->data;
            size_t done = 0;
            bool ok = true;
            while (done < size) {
                ssize_t wrote = ::write(fd, src + done, size - done);
                if (wrote < 0) {
                    if (errno == EINTR) continue;
                    ok = false;
                    break;
                }
                if (wrote == 0) { ok = false; break; }
                done += static_cast<size_t>(wrote);
            }
            if (::close(fd) != 0) ok = false;
            return ok ? 1 : 0;
        }
    }
    std::string pathStr = jitResolveIOPath(path);
    std::string contentStr = jitStringArg(content);
    return nevaarize::stdio_io::writeFile(pathStr, contentStr, false) ? 1 : 0;
}

extern "C" int64_t jit_io_append_file(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE) || !path || !content) return 0;
    std::string pathStr = jitResolveIOPath(path);
    std::string contentStr = jitStringArg(content);
    return nevaarize::stdio_io::writeFile(pathStr, contentStr, true) ? 1 : 0;
}

extern "C" int64_t jit_io_write_file_atomic(const char* path, const char* content) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE) || !path || !content) return 0;
    std::string pathStr = jitResolveIOPath(path);
    std::string contentStr = jitStringArg(content);
    return nevaarize::stdio_io::writeFileAtomic(pathStr, contentStr, 0600) ? 1 : 0;
}

extern "C" int64_t jit_fs_path_exists(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ) || !path) return 0;
    std::string pathStr = jitResolveIOPath(path);
    return nevaarize::path_util::exists(pathStr) ? 1 : 0;
}

extern "C" void* jit_io_read_line() {
    JITExecutionGuard guard;
    bool readOk = false;
    void* result = nullptr;
    {
        std::string line;
        readOk = nevaarize::console::readLine(line);
        if (readOk) result = jit_try_alloc_string_copy(line.data(), line.size());
    }
    if (!result) {
        if (!readOk) {
            result = jit_try_alloc_string_copy("", 0);
            if (result) return result;
        }
        jit_raise_runtime_error("Out of memory while allocating string");
    }
    return result;
}

extern "C" void* jit_io_read_stdin() {
    JITExecutionGuard guard;
    constexpr size_t kMaxStdinBytes = 64ULL * 1024ULL * 1024ULL;
    std::string data;
    char buf[8192];
    for (;;) {
        ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
        if (n > 0) {
            if (data.size() + static_cast<size_t>(n) > kMaxStdinBytes) {
                jit_raise_runtime_error("io.ReadStdin exceeded 64 MiB limit");
            }
            data.append(buf, static_cast<size_t>(n));
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    void* result = jit_try_alloc_string_copy(data.data(), data.size());
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void* jit_io_input(const char* prompt) {
    JITExecutionGuard guard;
    bool readOk = false;
    void* result = nullptr;
    {
        if (prompt) {
            std::string promptStr = jitStringArg(prompt);
            if (!promptStr.empty()) {
                nevaarize::console::out << promptStr;
                nevaarize::console::out.flush();
            }
        }
        std::string line;
        readOk = nevaarize::console::readLine(line);
        if (readOk) result = jit_try_alloc_string_copy(line.data(), line.size());
    }
    if (!result) {
        if (!readOk) {
            result = jit_try_alloc_string_copy("", 0);
            if (result) return result;
        }
        jit_raise_runtime_error("Out of memory while allocating string");
    }
    return result;
}

// --- JSON & CSV Bridges ---
struct JitAsciiTables {
    constexpr JitAsciiTables() {
        for (int c = 'a'; c <= 'z'; ++c) token[c] = true;
        for (int c = 'A'; c <= 'Z'; ++c) token[c] = true;
        for (int c = '0'; c <= '9'; ++c) token[c] = true;
        const char* extra = "!#$%&'*+-.^_`|~";
        for (const char* p = extra; *p; ++p) token[static_cast<unsigned char>(*p)] = true;
        for (int c = 0x20; c <= 0x7E; ++c) headerValue[c] = true;
        for (int c = 0x80; c <= 0xFF; ++c) headerValue[c] = true;
        headerValue[0x7F] = false;
        headerValue['\t'] = true;
        for (int c = 0; c < 256; ++c) jsonSafe[c] = c >= 0x20;
        jsonSafe['"'] = false;
        jsonSafe['\\'] = false;
    }
    uint8_t token[256] = {};
    uint8_t headerValue[256] = {};
    uint8_t jsonSafe[256] = {};
};

inline constexpr JitAsciiTables kJitAsciiTables{};

struct JitJsonOut {
    char inlineBuffer[1024];
    size_t inlineLength = 0;
    bool heapMode = false;
    std::string heap;

    [[gnu::always_inline]] void clear() {
        if (heapMode) heap.clear();
        else inlineLength = 0;
    }

    [[gnu::always_inline]] void ensureHeap() {
        if (heapMode) return;
        heap.assign(inlineBuffer, inlineLength);
        heapMode = true;
        inlineLength = 0;
    }

    [[gnu::always_inline]] void push_back(char ch) {
        if (!heapMode && inlineLength < sizeof(inlineBuffer)) {
            inlineBuffer[inlineLength++] = ch;
            return;
        }
        ensureHeap();
        heap.push_back(ch);
    }

    [[gnu::always_inline]] void append(const char* data, size_t length) {
        if (!heapMode && inlineLength + length <= sizeof(inlineBuffer)) {
            if (length > 0) nevaarize::httpCopyBytes(inlineBuffer + inlineLength, data, length);
            inlineLength += length;
            return;
        }
        ensureHeap();
        heap.append(data, length);
    }

    template <size_t N>
    [[gnu::always_inline]] JitJsonOut& operator+=(const char (&literal)[N]) {
        append(literal, N - 1);
        return *this;
    }

    [[gnu::always_inline]] JitJsonOut& operator+=(const std::string& value) {
        append(value.data(), value.size());
        return *this;
    }

    [[gnu::always_inline]] size_t size() const {
        return heapMode ? heap.size() : inlineLength;
    }

    [[gnu::always_inline]] const char* data() const {
        return heapMode ? heap.data() : inlineBuffer;
    }

    [[gnu::always_inline]] void appendQuotedRaw(const char* text, size_t length) {
        if (!heapMode && inlineLength + length + 2 <= sizeof(inlineBuffer)) {
            char* destination = inlineBuffer + inlineLength;
            destination[0] = '"';
            if (length > 0) nevaarize::httpCopyBytes(destination + 1, text, length);
            destination[length + 1] = '"';
            inlineLength += length + 2;
            return;
        }
        push_back('"');
        append(text, length);
        push_back('"');
    }
};

struct FastJitJsonOut {
    char* cursor = nullptr;
    size_t remaining = 0;
    bool overflow = false;

    void reset(char* begin, size_t capacity) {
        cursor = begin;
        remaining = capacity;
        overflow = false;
    }

    [[gnu::always_inline]] void push_back(char ch) {
        if (remaining != 0) {
            *cursor++ = ch;
            --remaining;
        } else {
            overflow = true;
        }
    }

    [[gnu::always_inline]] void append(const char* data, size_t length) {
        if (length <= remaining) {
            if (length != 0) nevaarize::httpCopyBytes(cursor, data, length);
            cursor += length;
            remaining -= length;
        } else {
            overflow = true;
            remaining = 0;
        }
    }

    template <size_t N>
    [[gnu::always_inline]] FastJitJsonOut& operator+=(const char (&literal)[N]) {
        append(literal, N - 1);
        return *this;
    }

    [[gnu::always_inline]] FastJitJsonOut& operator+=(const std::string& value) {
        append(value.data(), value.size());
        return *this;
    }
};

static void appendJsonStringViewSlow(JitJsonOut& out, const char* text, size_t length) {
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
                    static const char hex[] = "0123456789abcdef";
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

[[gnu::always_inline]] static inline void appendJsonStringView(JitJsonOut& out, const char* text, size_t length) {
    if (!out.heapMode && out.inlineLength + length + 2 <= sizeof(out.inlineBuffer)) {
        char* destination = out.inlineBuffer + out.inlineLength;
        destination[0] = '"';
        for (size_t i = 0; i < length; ++i) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            if (!kJitAsciiTables.jsonSafe[c]) {
                appendJsonStringViewSlow(out, text, length);
                return;
            }
            destination[i + 1] = static_cast<char>(c);
        }
        destination[length + 1] = '"';
        out.inlineLength += length + 2;
        return;
    }
    appendJsonStringViewSlow(out, text, length);
}

template <typename Out>
static void appendJsonStringView(Out& out, const char* text, size_t length) {
    bool needsEscape = false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c < 0x20 || c == '"' || c == '\\') {
            needsEscape = true;
            break;
        }
    }
    if (!needsEscape) {
        out.push_back('"');
        if (length > 0) out.append(text, length);
        out.push_back('"');
        return;
    }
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
                    static const char hex[] = "0123456789abcdef";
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

template <typename Out>
[[gnu::always_inline]] static inline void appendJsonInt(Out& out, int64_t value) {
    if (value >= 0 && value < 100) {
        if (value < 10) {
            char digit = static_cast<char>('0' + value);
            out.append(&digit, 1);
        } else {
            char digits[2] = {static_cast<char>('0' + value / 10),
                              static_cast<char>('0' + value % 10)};
            out.append(digits, 2);
        }
        return;
    }
    char buffer[24];
    char* cursor = buffer + sizeof(buffer);
    uint64_t magnitude = value < 0 ? (0ULL - static_cast<uint64_t>(value)) : static_cast<uint64_t>(value);
    do {
        *--cursor = static_cast<char>('0' + (magnitude % 10));
        magnitude /= 10;
    } while (magnitude != 0);
    if (value < 0) *--cursor = '-';
    out.append(cursor, static_cast<size_t>(buffer + sizeof(buffer) - cursor));
}

template <typename Out>
static void appendJsonFloat(Out& out, double value) {
    if (!std::isfinite(value)) {
        out += "null";
        return;
    }
    std::string numberText = nevaarize::formatDoubleGeneralDecimal(value, 17);
    if (numberText.empty()) {
        out += "null";
        return;
    }
    out += numberText;
    const size_t actualLength = numberText.size();
    bool plain = true;
    for (size_t i = 0; i < actualLength; ++i) {
        if (numberText[i] == '.' || numberText[i] == 'e' || numberText[i] == 'E') {
            plain = false;
            break;
        }
    }
    if (plain) out.append(".0", 2);
}

template <typename Out>
[[gnu::always_inline]] static bool appendJitJsonScalar(Out& out, int64_t val, int64_t type) {
    switch (type) {
        case 0:
            appendJsonInt(out, val);
            return true;
        case 2:
            out.append(val != 0 ? "true" : "false", val != 0 ? 4 : 5);
            return true;
        case 3:
            out.append("null", 4);
            return true;
        case 4: {
            const char* data = "";
            size_t length = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(val)), data, length);
            appendJsonStringView(out, data ? data : "", length);
            return true;
        }
        default:
            return false;
    }
}

[[gnu::always_inline]] static inline size_t jitJsonDepthLimit() {
    static const size_t limit = nevaarize::maxJsonDepthLimit();
    return limit;
}

struct JitJsonMapField {
    const JITMapEntry* entry;
    std::string key;
};

struct JitJsonFastField {
    const JITMapEntry* entry;
    const char* keyData;
    size_t keyLength;
};

template <typename Out>
static void appendJitJsonValue(Out& out, int64_t val, int64_t type,
                               int depth, size_t depthLimit) {
    if (depthLimit != 0 && static_cast<size_t>(depth) > depthLimit) {
        out += "null";
        return;
    }
    switch (type) {
        case 0:
            appendJsonInt(out, val);
            return;
        case 1: {
            double number = 0.0;
            std::memcpy(&number, &val, sizeof(number));
            appendJsonFloat(out, number);
            return;
        }
        case 2:
            out.append(val != 0 ? "true" : "false", val != 0 ? 4 : 5);
            return;
        case 3:
            out.append("null", 4);
            return;
        case 4: {
            const char* data = "";
            size_t length = 0;
            jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(val)), data, length);
            appendJsonStringView(out, data ? data : "", length);
            return;
        }
        case 5: {
            JITArray* arr = jit_array_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(val)));
            out.push_back('[');
            if (arr && arr->magic == JIT_ARRAY_MAGIC) {
                for (int64_t i = 0; i < arr->size; ++i) {
                    if (i > 0) out += ", ";
                    appendJitJsonValue(out, jit_array_load_value(arr, i),
                                       static_cast<int64_t>(jit_array_elem_type(arr, i)),
                                       depth + 1, depthLimit);
                }
            }
            out.push_back(']');
            return;
        }
        case 6: {
            JITMap* map = jit_map_from_entries_checked(reinterpret_cast<void*>(static_cast<intptr_t>(val)));
            out.push_back('{');
            if (map && map->magic == JIT_MAP_MAGIC) {
                if (map->padding != 0) {
                    const JitMapJsonInfo* info = jit_lookup_map_json_info(map->padding);
                    if (info && map->size == static_cast<int64_t>(info->count)) {
                        bool templateMatch = true;
                        for (const JitMapJsonField& field : info->fields) {
                            const JITMapEntry& entry = map->entries[field.slot];
                            if (entry.state != 1 || entry.keyType != 4 || entry.key != field.key) {
                                templateMatch = false;
                                break;
                            }
                        }
                        if (templateMatch) {
                            const char* keyData = info->keys.data();
                            const bool childTooDeep = depthLimit != 0 && static_cast<size_t>(depth + 1) > depthLimit;
                            for (uint32_t i = 0; i < info->count; ++i) {
                                const JitMapJsonField& field = info->fields[i];
                                out.append(keyData + field.keyOffset, field.keyLength);
                                if (childTooDeep) {
                                    out += "null";
                                    continue;
                                }
                                const JITMapEntry& entry = map->entries[field.slot];
                                const int64_t value = entry.value;
                                const int64_t valueType = static_cast<int64_t>(entry.valType);
                                if (!appendJitJsonScalar(out, value, valueType)) {
                                    appendJitJsonValue(out, value, valueType, depth + 1, depthLimit);
                                }
                            }
                            out.push_back('}');
                            return;
                        }
                    }
                }
                bool allStringKeys = true;
                if (map->size > 0 && map->size <= 16) {
                    JitJsonFastField fastFields[16];
                    size_t count = 0;
                    for (int64_t i = 0; i < map->capacity && count < 16; ++i) {
                        const JITMapEntry& entry = map->entries[i];
                        if (entry.state != 1) continue;
                        if (entry.keyType != 4) {
                            allStringKeys = false;
                            break;
                        }
                        const char* keyData = "";
                        size_t keyLength = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                                                keyData, keyLength);
                        fastFields[count++] = {&entry, keyData ? keyData : "", keyLength};
                    }
                    if (allStringKeys) {
                        auto lessField = [](const JitJsonFastField& a, const JitJsonFastField& b) {
                            const size_t common = a.keyLength < b.keyLength ? a.keyLength : b.keyLength;
                            for (size_t i = 0; i < common; ++i) {
                                unsigned char ca = static_cast<unsigned char>(a.keyData[i]);
                                unsigned char cb = static_cast<unsigned char>(b.keyData[i]);
                                if (ca != cb) return ca < cb;
                            }
                            return a.keyLength < b.keyLength;
                        };
                        for (size_t k = 1; k < count; ++k) {
                            JitJsonFastField field = fastFields[k];
                            size_t j = k;
                            while (j > 0 && lessField(field, fastFields[j - 1])) {
                                fastFields[j] = fastFields[j - 1];
                                --j;
                            }
                            fastFields[j] = field;
                        }
                        for (size_t i = 0; i < count; ++i) {
                            if (i > 0) out += ", ";
                            appendJsonStringView(out, fastFields[i].keyData, fastFields[i].keyLength);
                            out += ": ";
                            const int64_t value = fastFields[i].entry->value;
                            const int64_t valueType = static_cast<int64_t>(fastFields[i].entry->valType);
                            if (depthLimit != 0 && static_cast<size_t>(depth + 1) > depthLimit) {
                                out += "null";
                            } else if (!appendJitJsonScalar(out, value, valueType)) {
                                appendJitJsonValue(out, value, valueType, depth + 1, depthLimit);
                            }
                        }
                        out.push_back('}');
                        return;
                    }
                }
                auto sortFields = [&](JitJsonMapField* fields, size_t count) {
                    if (count > 1) {
                        std::sort(fields, fields + count,
                                  [](const JitJsonMapField& a, const JitJsonMapField& b) {
                                      return a.key < b.key;
                                  });
                    }
                    for (size_t i = 0; i < count; ++i) {
                        if (i > 0) out += ", ";
                        appendJsonStringView(out, fields[i].key.data(), fields[i].key.size());
                        out += ": ";
                        appendJitJsonValue(out, fields[i].entry->value,
                                           static_cast<int64_t>(fields[i].entry->valType),
                                           depth + 1, depthLimit);
                    }
                };
                auto fillField = [](JitJsonMapField& field, const JITMapEntry& entry) {
                    field.entry = &entry;
                    if (entry.keyType == 4) {
                        const char* keyData = "";
                        size_t keyLength = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                                                keyData, keyLength);
                        field.key.assign(keyData ? keyData : "", keyLength);
                    } else {
                        field.key = jit_to_value_typed(entry.key, entry.keyType).toString();
                    }
                };
                if (map->size > 0 && map->size <= 16) {
                    JitJsonMapField stackFields[16];
                    size_t count = 0;
                    for (int64_t i = 0; i < map->capacity && count < 16; ++i) {
                        const JITMapEntry& entry = map->entries[i];
                        if (entry.state != 1) continue;
                        fillField(stackFields[count++], entry);
                    }
                    sortFields(stackFields, count);
                } else {
                    std::vector<JitJsonMapField> fields;
                    fields.reserve(static_cast<size_t>(map->size > 0 ? map->size : 0));
                    for (int64_t i = 0; i < map->capacity; ++i) {
                        const JITMapEntry& entry = map->entries[i];
                        if (entry.state != 1) continue;
                        JitJsonMapField field{&entry, {}};
                        fillField(field, entry);
                        fields.push_back(std::move(field));
                    }
                    sortFields(fields.data(), fields.size());
                }
            }
            out.push_back('}');
            return;
        }
        default:
            out += "null";
            return;
    }
}

static std::string value_to_json_string(int64_t val, int64_t type) {
    std::string out;
    out.reserve(64);
    appendJitJsonValue(out, val, type, 0, jitJsonDepthLimit());
    return out;
}

extern "C" void* jit_json_stringify_typed(int64_t val, int64_t explicitType) {
    JITExecutionGuard guard;
    int64_t type = (explicitType >= 0) ? explicitType : jit_detect_type(val);
    void* result = nullptr;
    {
        std::string jsonStr = value_to_json_string(val, type);
        result = jit_try_alloc_string_copy(jsonStr.data(), jsonStr.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void* jit_json_stringify(int64_t val) {
    JITExecutionGuard guard;
    int64_t type = jit_detect_type(val);
    void* result = nullptr;
    {
        std::string jsonStr = value_to_json_string(val, type);
        result = jit_try_alloc_string_copy(jsonStr.data(), jsonStr.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

namespace {

std::string formatJsonPretty(const std::string& compact, int indentWidth) {
    if (indentWidth < 0) indentWidth = 0;
    if (indentWidth > 8) indentWidth = 8;
    std::string out;
    out.reserve(compact.size() + compact.size() / 2);
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    auto writeIndent = [&]() {
        for (int i = 0; i < depth * indentWidth; ++i) out.push_back(' ');
    };
    for (size_t i = 0; i < compact.size(); ++i) {
        char c = compact[i];
        if (inStr) {
            out.push_back(c);
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                inStr = false;
            }
            continue;
        }
        if (c == '"') {
            inStr = true;
            out.push_back(c);
        } else if (c == '{' || c == '[') {
            out.push_back(c);
            size_t next = i + 1;
            while (next < compact.size() && (compact[next] == ' ' || compact[next] == '\t' || compact[next] == '\n' || compact[next] == '\r')) ++next;
            if (next < compact.size() && ((c == '{' && compact[next] == '}') || (c == '[' && compact[next] == ']'))) {
                out.push_back(compact[next]);
                i = next;
            } else {
                ++depth;
                out.push_back('\n');
                writeIndent();
            }
        } else if (c == '}' || c == ']') {
            if (depth > 0) --depth;
            out.push_back('\n');
            writeIndent();
            out.push_back(c);
        } else if (c == ',') {
            out.push_back(',');
            out.push_back('\n');
            writeIndent();
        } else if (c == ':') {
            out.push_back(':');
            out.push_back(' ');
        } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            continue;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

extern "C" void* jit_json_stringify_pretty(int64_t val, int64_t explicitType, int64_t indentVal) {
    JITExecutionGuard guard;
    int64_t type = (explicitType >= 0) ? explicitType : jit_detect_type(val);
    int indent = (indentVal <= 0) ? 2 : static_cast<int>(indentVal);
    std::string compact = value_to_json_string(val, type);
    std::string pretty = formatJsonPretty(compact, indent);
    void* result = jit_try_alloc_string_copy(pretty.data(), pretty.size());
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void* jit_json_stringify_compact(int64_t val, int64_t explicitType) {
    JITExecutionGuard guard;
    int64_t type = (explicitType >= 0) ? explicitType : jit_detect_type(val);
    std::string raw = value_to_json_string(val, type);
    std::string out;
    out.reserve(raw.size());
    bool inStr = false;
    bool esc = false;
    for (char c : raw) {
        if (inStr) {
            out.push_back(c);
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') {
            inStr = true;
            out.push_back(c);
        } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            continue;
        } else {
            out.push_back(c);
        }
    }
    void* result = jit_try_alloc_string_copy(out.data(), out.size());
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" int64_t jit_json_is_valid(void* strPtr) {
    JITExecutionGuard guard;
    std::string text = jitExtractStringValue(strPtr);
    nevaarize::stdlib::parseJSONString(text);
    return nevaarize::stdlib::lastJSONError().empty() ? 1 : 0;
}

extern "C" void* jit_json_last_error() {
    JITExecutionGuard guard;
    void* result = nullptr;
    {
        std::string error = nevaarize::stdlib::lastJSONError();
        if (error.empty()) {
            static thread_local void* cachedEmpty = nullptr;
            if (!cachedEmpty) cachedEmpty = jit_alloc_immortal_string("");
            return cachedEmpty;
        }
        result = jit_try_alloc_string_copy(error.data(), error.size());
    }
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

