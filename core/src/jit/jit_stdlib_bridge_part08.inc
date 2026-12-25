NEVAARIZE_HOT_CODE void jit_shutdown_http_servers() {
    if (!g_httpRegistryUsed.load(std::memory_order_acquire)) return;
    std::vector<std::shared_ptr<nevaarize::HTTPServer>> toStop;
    {
        std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
        for (auto& [id, srv] : g_httpServers) {
            toStop.push_back(srv);
        }
        g_httpServers.clear();
        g_defaultHttpServerId = 0;
        g_httpRegistryUsed.store(false, std::memory_order_release);
    }
    for (auto& srv : toStop) {
        if (srv) srv->stop();
    }
}

static std::shared_ptr<nevaarize::HTTPServer> getOrCreateDefaultHTTPServer(int portIfCreate = 8080) {
    g_httpRegistryUsed.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
    if (g_defaultHttpServerId != 0) {
        auto it = g_httpServers.find(g_defaultHttpServerId);
        if (it != g_httpServers.end()) return it->second;
    }
    auto srv = std::make_shared<nevaarize::HTTPServer>(portIfCreate);
    int64_t id = g_nextHttpServerId++;
    g_httpServers.emplace(id, srv);
    g_defaultHttpServerId = id;
    return srv;
}

static std::shared_ptr<nevaarize::HTTPServer> lookupHTTPServer(int64_t serverId) {
    std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
    auto it = g_httpServers.find(serverId);
    return it != g_httpServers.end() ? it->second : nullptr;
}

static void jit_fail_runtime(const char* message) {
    jit_raise_runtime_error(message ? message : "Runtime error");
}

constexpr char jitAsciiLowerChar(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}



[[gnu::always_inline]] static inline uint8_t jitHttpTokenChar(unsigned char ch) {
    return kJitAsciiTables.token[ch];
}

[[gnu::always_inline]] static inline bool jitHttpHeaderNameValid(std::string_view name) {
    const size_t length = name.size();
    if (length == 0) return false;
    const unsigned char* data = reinterpret_cast<const unsigned char*>(name.data());
    size_t i = 0;
    for (; i + 4 <= length; i += 4) {
        if (!(jitHttpTokenChar(data[i]) & jitHttpTokenChar(data[i + 1]) &
              jitHttpTokenChar(data[i + 2]) & jitHttpTokenChar(data[i + 3]))) return false;
    }
    for (; i < length; ++i) {
        if (!jitHttpTokenChar(data[i])) return false;
    }
    return true;
}

[[gnu::always_inline]] static inline bool jitHttpHeaderValueValid(std::string_view value) {
    const unsigned char* data = reinterpret_cast<const unsigned char*>(value.data());
    const size_t length = value.size();
    size_t i = 0;
    for (; i + 4 <= length; i += 4) {
        if (!(kJitAsciiTables.headerValue[data[i]] &
              kJitAsciiTables.headerValue[data[i + 1]] &
              kJitAsciiTables.headerValue[data[i + 2]] &
              kJitAsciiTables.headerValue[data[i + 3]])) return false;
    }
    for (; i < length; ++i) {
        if (!kJitAsciiTables.headerValue[data[i]]) return false;
    }
    return true;
}

static std::string jitHttpJsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    const char* hex = "0123456789abcdef";
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[(ch >> 4) & 0xF]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

static uint32_t jitHttpHashBytes(const char* data, size_t length) {
    return jitHashBytes32(data, length);
}

static uint32_t jitHttpStringHash(const JITString* s) {
    uint32_t cached = __atomic_load_n(const_cast<uint32_t*>(&s->padding), __ATOMIC_RELAXED);
    if (cached == 0) {
        cached = jitHttpHashBytes(s->data, static_cast<size_t>(s->length));
        __atomic_store_n(const_cast<uint32_t*>(&s->padding), cached, __ATOMIC_RELAXED);
    }
    return cached;
}

struct JitHttpKeyCache {
    struct CachedHeaderName {
        void* key;
        uint32_t hash;
        const char* name;
        size_t length;
    };

    static constexpr size_t RESPONSE_MAP_CAPACITY = 4;
    static constexpr size_t RESPONSE_MAP_BYTES =
        sizeof(JITMap) + (RESPONSE_MAP_CAPACITY - 1) * sizeof(JITMapEntry);
    alignas(8) unsigned char responseTemplate[RESPONSE_MAP_BYTES];

    void* method;
    void* path;
    void* body;
    void* headers;
    void* query;
    void* params;
    void* responseMarker;
    void* status;
    void* contentTypeKey;
    void* emptyString;
    void* methodGet;
    void* methodPost;
    void* methodPut;
    void* methodDelete;
    void* methodPatch;
    void* methodHead;
    uint32_t methodKeyHash;
    uint32_t pathKeyHash;
    uint32_t bodyKeyHash;
    uint32_t headersKeyHash;
    uint32_t queryKeyHash;
    uint32_t paramsKeyHash;
    uint32_t responseMarkerKeyHash;
    uint32_t statusKeyHash;
    uint32_t contentTypeKeyHash;
    uint32_t responseMarkerSlot;
    uint32_t statusSlot;
    uint32_t headersSlot;
    uint32_t bodySlot;
    CachedHeaderName commonHeaders[12];
    size_t commonHeaderCount;

    void initKey(void*& slot, uint32_t& hashSlot, const char* text) {
        slot = jit_alloc_immortal_string(text);
        const JITString* s = reinterpret_cast<const JITString*>(
            static_cast<const char*>(slot) - offsetof(JITString, data));
        hashSlot = jitHttpStringHash(s);
    }

    void addHeader(const char* text, size_t length) {
        commonHeaders[commonHeaderCount].name = text;
        commonHeaders[commonHeaderCount].length = length;
        initKey(commonHeaders[commonHeaderCount].key,
                commonHeaders[commonHeaderCount].hash, text);
        commonHeaderCount++;
    }

    JitHttpKeyCache() {
        initKey(method, methodKeyHash, "method");
        initKey(path, pathKeyHash, "path");
        initKey(body, bodyKeyHash, "body");
        initKey(headers, headersKeyHash, "headers");
        initKey(query, queryKeyHash, "query");
        initKey(params, paramsKeyHash, "params");
        initKey(responseMarker, responseMarkerKeyHash, "__nva_http_response");
        initKey(status, statusKeyHash, "status");
        initKey(contentTypeKey, contentTypeKeyHash, "Content-Type");
        uint8_t occupied[4] = {};
        auto reserveSlot = [&](uint32_t hash) {
            uint32_t slot = hash & 3u;
            while (occupied[slot]) slot = (slot + 1u) & 3u;
            occupied[slot] = 1;
            return slot;
        };
        responseMarkerSlot = reserveSlot(responseMarkerKeyHash);
        statusSlot = reserveSlot(statusKeyHash);
        headersSlot = reserveSlot(headersKeyHash);
        bodySlot = reserveSlot(bodyKeyHash);
        emptyString = jit_alloc_immortal_string("");
        methodGet = jit_alloc_immortal_string("GET");
        methodPost = jit_alloc_immortal_string("POST");
        methodPut = jit_alloc_immortal_string("PUT");
        methodDelete = jit_alloc_immortal_string("DELETE");
        methodPatch = jit_alloc_immortal_string("PATCH");
        methodHead = jit_alloc_immortal_string("HEAD");
        commonHeaderCount = 0;
        addHeader("host", 4);
        addHeader("content-type", 12);
        addHeader("content-length", 14);
        addHeader("connection", 10);
        addHeader("accept", 6);
        addHeader("user-agent", 10);
        addHeader("accept-encoding", 15);
        addHeader("content-encoding", 16);
        addHeader("authorization", 13);
        addHeader("cookie", 6);
        addHeader("origin", 6);
        addHeader("referer", 7);
        std::memset(responseTemplate, 0, sizeof(responseTemplate));
        JITMap* templ = reinterpret_cast<JITMap*>(responseTemplate);
        templ->magic = JIT_MAP_MAGIC;
        templ->padding = JIT_MAP_IMMUTABLE_FLAG | JIT_MAP_REF_FLAG;
        templ->capacity = static_cast<int64_t>(RESPONSE_MAP_CAPACITY);
        templ->size = 4;
        JITMapEntry* entries = reinterpret_cast<JITMapEntry*>(
            responseTemplate + offsetof(JITMap, entries));
        auto setEntry = [&](uint32_t slot, void* key, int64_t value, int8_t valueType) {
            JITMapEntry& entry = entries[slot];
            entry.key = reinterpret_cast<int64_t>(key);
            entry.value = value;
            entry.state = 1;
            entry.keyType = 4;
            entry.valType = valueType;
        };
        setEntry(responseMarkerSlot, responseMarker, 1, 0);
        setEntry(statusSlot, status, 200, 0);
        setEntry(headersSlot, headers, 0, 6);
        setEntry(bodySlot, body, 0, 3);
    }
};

static thread_local JitHttpKeyCache g_jitHttpKeys;

[[gnu::always_inline]] static inline void* jitHttpAllocStringRaw(const char* data, size_t length, uint32_t* hashOut = nullptr) {
    size_t totalBytes = offsetof(JITString, data) + length + 1;
    void* mem = jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_fail_runtime("Out of memory while allocating HTTP request string");
    JITString* str = reinterpret_cast<JITString*>(mem);
    str->magic = JIT_STRING_MAGIC;
    str->capacity = static_cast<int64_t>(length);
    str->length = static_cast<int64_t>(length);
    if (length > 0) nevaarize::httpCopyBytes(str->data, data, length);
    str->data[length] = '\0';
    if (hashOut) {
        *hashOut = jitHttpHashBytes(str->data, length);
        str->padding = *hashOut;
    } else {
        str->padding = 0;
    }
    return static_cast<void*>(str->data);
}

[[gnu::always_inline]] static inline void* jitHttpAllocMapRaw(int64_t expectedEntries, bool zeroPayload = true) {
    uint64_t desired = static_cast<uint64_t>(expectedEntries <= 1 ? 1 : expectedEntries);
    int64_t cap = desired <= 1 ? 1 : static_cast<int64_t>(1ULL << (64 - __builtin_clzll(desired - 1)));
    size_t totalBytes = sizeof(JITMap) + static_cast<size_t>(cap - 1) * sizeof(JITMapEntry);
    void* mem = zeroPayload ? jitGC.allocateDeferred(totalBytes)
                            : jitGC.allocateDeferredNoZero(totalBytes);
    if (!mem) jit_fail_runtime("Out of memory while allocating HTTP request map");
    JITMap* map = reinterpret_cast<JITMap*>(mem);
    map->magic = JIT_MAP_MAGIC;
    map->padding = 0;
    map->capacity = cap;
    map->size = 0;
    return static_cast<void*>(map->entries);
}

static inline bool jitHttpKeyEquals(int64_t a, int64_t b) {
    if (a == b) return true;
    const JITString* sa = reinterpret_cast<const JITString*>(
        static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(a))) - offsetof(JITString, data));
    const JITString* sb = reinterpret_cast<const JITString*>(
        static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(b))) - offsetof(JITString, data));
    if (sa->length != sb->length) return false;
    return std::memcmp(sa->data, sb->data, static_cast<size_t>(sa->length)) == 0;
}

static void* jitHttpMapInsertStringKeyRaw(void* entriesPtr, int64_t key, uint32_t keyHash,
                                          int64_t value, int64_t valueType) {
    JITMap* map = reinterpret_cast<JITMap*>(
        static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    if (map->size >= map->capacity) {
        return jit_map_set_typed(entriesPtr, key, value, 4, valueType);
    }
    const int64_t capacity = map->capacity;
    const int64_t start = static_cast<int64_t>(keyHash) & (capacity - 1);
    int64_t index = start;
    while (map->entries[index].state != 0) {
        if (map->entries[index].state == 1 && map->entries[index].keyType == 4 &&
            jitHttpKeyEquals(map->entries[index].key, key)) {
            map->entries[index].value = value;
            map->entries[index].valType = static_cast<int8_t>(valueType);
            return entriesPtr;
        }
        index = (index + 1) & (capacity - 1);
        if (index == start) {
            return jit_map_set_typed(entriesPtr, key, value, 4, valueType);
        }
    }
    map->entries[index].key = key;
    map->entries[index].value = value;
    map->entries[index].state = 1;
    map->entries[index].keyType = 4;
    map->entries[index].valType = static_cast<int8_t>(valueType);
    map->size++;
    return entriesPtr;
}

static void* jitHttpMapSetStringKey(void* map, const char* key, int64_t value, int64_t valueType) {
    return jit_map_set_typed(map, reinterpret_cast<int64_t>(jit_alloc_string(key)),
                             value, 4, valueType);
}

static bool jitHttpLookupMapString(JITMap* map, const char* wanted,
                                   int64_t& value, int64_t& type) {
    if (!map || map->magic != JIT_MAP_MAGIC || !wanted) return false;
    const size_t wantedLen = std::strlen(wanted);
    for (int64_t i = 0; i < map->capacity; ++i) {
        const JITMapEntry& entry = map->entries[i];
        if (entry.state != 1 || entry.keyType != 4) continue;
        const char* keyData = nullptr;
        size_t keyLen = 0;
        jitExtractString(reinterpret_cast<void*>(entry.key), keyData, keyLen);
        if (keyLen == wantedLen && keyData && std::memcmp(keyData, wanted, keyLen) == 0) {
            value = entry.value;
            type = entry.valType;
            return true;
        }
    }
    return false;
}

static std::string jitHttpExtractString(int64_t value) {
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(reinterpret_cast<void*>(static_cast<intptr_t>(value)), data, length);
    return std::string(data ? data : "", length);
}

static void* jitHttpBuildRequestMap(const nevaarize::HTTPRequest& req, uint8_t fieldMask) {
    JITExecutionGuard guard;
    const JitHttpKeyCache& keys = g_jitHttpKeys;
    if (fieldMask == 4) {
        void* entries = jitHttpAllocMapRaw(1, false);
        JITMap* map = reinterpret_cast<JITMap*>(
            static_cast<char*>(entries) - offsetof(JITMap, entries));
        void* bodyValue = req.body.empty()
            ? keys.emptyString
            : jitHttpAllocStringRaw(req.body.data(), req.body.size());
        JITMapEntry& entry = map->entries[0];
        entry.key = reinterpret_cast<int64_t>(keys.body);
        entry.value = reinterpret_cast<int64_t>(bodyValue);
        entry.state = 1;
        entry.keyType = 4;
        entry.valType = 4;
        map->size = 1;
        return entries;
    }
    int64_t entryCount = 0;
    for (uint8_t bits = fieldMask; bits != 0; bits &= static_cast<uint8_t>(bits - 1)) ++entryCount;
    void* reqMap = jitHttpAllocMapRaw(entryCount);
    if (fieldMask & 1) {
        void* methodValue = keys.emptyString;
        if (req.method == "GET") methodValue = keys.methodGet;
        else if (req.method == "POST") methodValue = keys.methodPost;
        else if (req.method == "PUT") methodValue = keys.methodPut;
        else if (req.method == "DELETE") methodValue = keys.methodDelete;
        else if (req.method == "PATCH") methodValue = keys.methodPatch;
        else if (req.method == "HEAD") methodValue = keys.methodHead;
        if (methodValue == keys.emptyString && !req.method.empty()) {
            methodValue = jitHttpAllocStringRaw(req.method.data(), req.method.size());
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.method),
                                              keys.methodKeyHash,
                                              reinterpret_cast<int64_t>(methodValue), 4);
    }
    if (fieldMask & 2) {
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.path),
                                              keys.pathKeyHash,
                                              reinterpret_cast<int64_t>(jitHttpAllocStringRaw(req.path.data(), req.path.size())), 4);
    }
    if (fieldMask & 4) {
        void* bodyValue = req.body.empty()
            ? keys.emptyString
            : jitHttpAllocStringRaw(req.body.data(), req.body.size());
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.body),
                                              keys.bodyKeyHash,
                                              reinterpret_cast<int64_t>(bodyValue), 4);
    }
    if (fieldMask & 8) {
        void* headersMap = jitHttpAllocMapRaw(static_cast<int64_t>(req.headers.size()));
        for (const auto& [name, value] : req.headers) {
            void* keyPtr = nullptr;
            uint32_t keyHash = 0;
            for (size_t i = 0; i < keys.commonHeaderCount; ++i) {
                const auto& cached = keys.commonHeaders[i];
                if (cached.length == name.size() &&
                    std::memcmp(cached.name, name.data(), cached.length) == 0) {
                    keyPtr = cached.key;
                    keyHash = cached.hash;
                    break;
                }
            }
            if (!keyPtr) {
                keyPtr = jitHttpAllocStringRaw(name.data(), name.size(), &keyHash);
            }
            void* valuePtr = value.empty()
                ? keys.emptyString
                : jitHttpAllocStringRaw(value.data(), value.size());
            headersMap = jitHttpMapInsertStringKeyRaw(headersMap, reinterpret_cast<int64_t>(keyPtr),
                                                      keyHash,
                                                      reinterpret_cast<int64_t>(valuePtr), 4);
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.headers),
                                              keys.headersKeyHash,
                                              reinterpret_cast<int64_t>(headersMap), 6);
    }
    if (fieldMask & 16) {
        void* queryMap = jitHttpAllocMapRaw(static_cast<int64_t>(req.query.size()));
        for (const auto& [name, value] : req.query) {
            uint32_t keyHash = 0;
            void* keyPtr = jitHttpAllocStringRaw(name.data(), name.size(), &keyHash);
            void* valuePtr = value.empty()
                ? keys.emptyString
                : jitHttpAllocStringRaw(value.data(), value.size());
            queryMap = jitHttpMapInsertStringKeyRaw(queryMap, reinterpret_cast<int64_t>(keyPtr),
                                                    keyHash,
                                                    reinterpret_cast<int64_t>(valuePtr), 4);
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.query),
                                              keys.queryKeyHash,
                                              reinterpret_cast<int64_t>(queryMap), 6);
    }
    if (fieldMask & 32) {
        void* paramsMap = jitHttpAllocMapRaw(static_cast<int64_t>(req.params.size()));
        for (const auto& [name, value] : req.params) {
            uint32_t keyHash = 0;
            void* keyPtr = jitHttpAllocStringRaw(name.data(), name.size(), &keyHash);
            void* valuePtr = value.empty()
                ? keys.emptyString
                : jitHttpAllocStringRaw(value.data(), value.size());
            paramsMap = jitHttpMapInsertStringKeyRaw(paramsMap, reinterpret_cast<int64_t>(keyPtr),
                                                     keyHash,
                                                     reinterpret_cast<int64_t>(valuePtr), 4);
        }
        reqMap = jitHttpMapInsertStringKeyRaw(reqMap, reinterpret_cast<int64_t>(keys.params),
                                              keys.paramsKeyHash,
                                              reinterpret_cast<int64_t>(paramsMap), 6);
    }
    return reqMap;
}

template <typename Out>
[[gnu::always_inline]] static inline bool trySerializeTemplateScalarMap(
    Out& out, int64_t value, size_t depthLimit) {
    if (value == 0) return false;
    JITMap* map = reinterpret_cast<JITMap*>(
        static_cast<char*>(reinterpret_cast<void*>(static_cast<intptr_t>(value))) -
        offsetof(JITMap, entries));
    if (map->magic != JIT_MAP_MAGIC || map->padding == 0) return false;
    const JitMapJsonInfo* info = jit_lookup_map_json_info(map->padding);
    if (!info || map->size != static_cast<int64_t>(info->count)) return false;
    const char* keyData = info->keys.data();
    const bool childTooDeep = depthLimit != 0 && depthLimit < 2;
    out.push_back('{');
    for (uint32_t i = 0; i < info->count; ++i) {
        const JitMapJsonField& field = info->fields[i];
        const JITMapEntry& entry = map->entries[field.slot];
        if (entry.state != 1 || entry.keyType != 4 || entry.key != field.key) return false;
        out.append(keyData + field.keyOffset, field.keyLength);
        if (childTooDeep) {
            out.append("null", 4);
            continue;
        }
        const int64_t entryValue = entry.value;
        switch (entry.valType) {
            case 0:
                appendJsonInt(out, entryValue);
                break;
            case 1: {
                double number = 0.0;
                std::memcpy(&number, &entryValue, sizeof(number));
                appendJsonFloat(out, number);
                break;
            }
            case 2:
                out.append(entryValue != 0 ? "true" : "false", entryValue != 0 ? 4 : 5);
                break;
            case 3:
                out.append("null", 4);
                break;
            case 4: {
                const char* data = "";
                size_t length = 0;
                jit_extract_string_view(
                    reinterpret_cast<void*>(static_cast<intptr_t>(entryValue)), data, length);
                appendJsonStringView(out, data ? data : "", length);
                break;
            }
            default:
                return false;
        }
    }
    out.push_back('}');
    return true;
}

static bool jitHttpApplyResponseEnvelope(const JITExceptionValue& ret,
                                         nevaarize::HTTPResponse& res) {
    if (ret.type != 6 || ret.val == 0) return false;
    JITMap* map = jit_map_from_entries_checked(reinterpret_cast<void*>(ret.val));
    if (!map || map->magic != JIT_MAP_MAGIC) return false;
    const JitHttpKeyCache& keys = g_jitHttpKeys;

    int64_t marker = 0;
    int64_t markerType = 0;
    int64_t status = 200;
    int64_t statusType = 0;
    int64_t headersVal = 0;
    int64_t headersType = 0;
    int64_t bodyVal = 0;
    int64_t bodyType = 3;
    bool haveMarker = false;
    bool haveStatus = false;
    bool haveHeaders = false;
    bool haveBody = false;
    const int64_t markerKey = reinterpret_cast<int64_t>(keys.responseMarker);
    const int64_t statusKey = reinterpret_cast<int64_t>(keys.status);
    const int64_t headersKey = reinterpret_cast<int64_t>(keys.headers);
    const int64_t bodyKey = reinterpret_cast<int64_t>(keys.body);
    if ((map->padding & JIT_MAP_IMMUTABLE_FLAG) != 0) {
        marker = 1;
        markerType = 0;
        status = map->entries[keys.statusSlot].value;
        statusType = 0;
        headersVal = map->entries[keys.headersSlot].value;
        headersType = 6;
        bodyVal = map->entries[keys.bodySlot].value;
        bodyType = map->entries[keys.bodySlot].valType;
        haveMarker = haveStatus = haveHeaders = haveBody = true;
        if (status < 100 || status > 599) {
            throw std::runtime_error("http.Response status must be an integer in 100..599");
        }
    } else {
        if (map->capacity == 4) {
            const JITMapEntry& markerEntry = map->entries[keys.responseMarkerSlot];
            const JITMapEntry& statusEntry = map->entries[keys.statusSlot];
            const JITMapEntry& headersEntry = map->entries[keys.headersSlot];
            const JITMapEntry& bodyEntry = map->entries[keys.bodySlot];
            if (markerEntry.state == 1 && markerEntry.key == markerKey &&
                statusEntry.state == 1 && statusEntry.key == statusKey &&
                headersEntry.state == 1 && headersEntry.key == headersKey &&
                bodyEntry.state == 1 && bodyEntry.key == bodyKey) {
                marker = markerEntry.value;
                markerType = markerEntry.valType;
                status = statusEntry.value;
                statusType = statusEntry.valType;
                headersVal = headersEntry.value;
                headersType = headersEntry.valType;
                bodyVal = bodyEntry.value;
                bodyType = bodyEntry.valType;
                haveMarker = haveStatus = haveHeaders = haveBody = true;
            }
        }
        if (!haveMarker) for (int64_t i = 0; i < map->capacity; ++i) {
            const JITMapEntry& entry = map->entries[i];
            if (entry.state != 1) continue;
            if (entry.key == markerKey) {
                marker = entry.value;
                markerType = entry.valType;
                haveMarker = true;
            } else if (entry.key == statusKey) {
                status = entry.value;
                statusType = entry.valType;
                haveStatus = true;
            } else if (entry.key == headersKey) {
                headersVal = entry.value;
                headersType = entry.valType;
                haveHeaders = true;
            } else if (entry.key == bodyKey) {
                bodyVal = entry.value;
                bodyType = entry.valType;
                haveBody = true;
            }
        }
        if (!haveMarker) {
            if (!jitHttpLookupMapString(map, "__nva_http_response", marker, markerType)) return false;
        }
        if (markerType != 0 || marker != 1) return false;
        if (!haveStatus) {
            if (!jitHttpLookupMapString(map, "status", status, statusType)) {
                throw std::runtime_error("http.Response status must be an integer in 100..599");
            }
        }
        if (statusType != 0 || status < 100 || status > 599) {
            throw std::runtime_error("http.Response status must be an integer in 100..599");
        }
        if (!haveHeaders) {
            haveHeaders = jitHttpLookupMapString(map, "headers", headersVal, headersType);
        }
        if (!haveBody) {
            haveBody = jitHttpLookupMapString(map, "body", bodyVal, bodyType);
        }
    }

    bool contentTypeSet = false;
    if (haveHeaders && headersType != 3 && headersVal != 0) {
        if (headersType != 6) {
            throw std::runtime_error("http.Response headers must be a map of strings");
        }
        JITMap* headersMap = jit_map_from_entries_checked(reinterpret_cast<void*>(headersVal));
        if (!headersMap || headersMap->magic != JIT_MAP_MAGIC) {
            throw std::runtime_error("http.Response headers map is invalid");
        }
        bool trustedHeaders = false;
        const JitMapJsonInfo* headerInfo = nullptr;
        if (headersMap->padding != 0) {
            headerInfo = jit_lookup_map_json_info(headersMap->padding);
            if (headerInfo && headerInfo->allConstantStringHeaders &&
                headersMap->size == static_cast<int64_t>(headerInfo->count)) {
                bool matches = true;
                for (const JitMapJsonField& field : headerInfo->fields) {
                    const JITMapEntry& entry = headersMap->entries[field.slot];
                    if (entry.state != 1 || entry.keyType != 4 || entry.key != field.key ||
                        entry.valType != 4 || entry.value != field.constantValue) {
                        matches = false;
                        break;
                    }
                }
                trustedHeaders = matches;
            }
        }
        if (trustedHeaders) {
            if (headerInfo->count == 1) {
                const JitMapJsonField& matched = headerInfo->fields[0];
                const JITString* nameStr = reinterpret_cast<const JITString*>(
                    static_cast<const char*>(reinterpret_cast<const void*>(
                        static_cast<intptr_t>(matched.key))) - offsetof(JITString, data));
                const JITString* valueStr = reinterpret_cast<const JITString*>(
                    static_cast<const char*>(reinterpret_cast<const void*>(
                        static_cast<intptr_t>(matched.constantValue))) - offsetof(JITString, data));
                std::string_view name(nameStr->data, static_cast<size_t>(nameStr->length));
                std::string_view value(valueStr->data, static_cast<size_t>(valueStr->length));
                bool isContentType = matched.key == reinterpret_cast<int64_t>(keys.contentTypeKey);
                if (!isContentType && name.size() == 12) {
                    static constexpr char kContentType[] = "content-type";
                    isContentType = true;
                    for (size_t j = 0; j < 12; ++j) {
                        if (jitAsciiLowerChar(name[j]) != kContentType[j]) {
                            isContentType = false;
                            break;
                        }
                    }
                }
                res.headers.setSingleUnchecked(name, value);
                if (isContentType) contentTypeSet = true;
            } else {
                for (int64_t i = 0; i < headersMap->capacity; ++i) {
                    const JITMapEntry& entry = headersMap->entries[i];
                    if (entry.state != 1) continue;
                    const JitMapJsonField* matched = nullptr;
                    for (const JitMapJsonField& field : headerInfo->fields) {
                        if (field.slot == static_cast<uint32_t>(i)) {
                            matched = &field;
                            break;
                        }
                    }
                    if (!matched) continue;
                    const JITString* nameStr = reinterpret_cast<const JITString*>(
                        static_cast<const char*>(reinterpret_cast<const void*>(
                            static_cast<intptr_t>(matched->key))) - offsetof(JITString, data));
                    const JITString* valueStr = reinterpret_cast<const JITString*>(
                        static_cast<const char*>(reinterpret_cast<const void*>(
                            static_cast<intptr_t>(matched->constantValue))) - offsetof(JITString, data));
                    std::string_view name(nameStr->data, static_cast<size_t>(nameStr->length));
                    std::string_view value(valueStr->data, static_cast<size_t>(valueStr->length));
                    bool isContentType = entry.key == reinterpret_cast<int64_t>(keys.contentTypeKey);
                    if (!isContentType && name.size() == 12) {
                        static constexpr char kContentType[] = "content-type";
                        isContentType = true;
                        for (size_t j = 0; j < 12; ++j) {
                            if (jitAsciiLowerChar(name[j]) != kContentType[j]) {
                                isContentType = false;
                                break;
                            }
                        }
                    }
                    res.headers.setUnchecked(name, value);
                    if (isContentType) contentTypeSet = true;
                }
            }
        } else {
            for (int64_t i = 0; i < headersMap->capacity; ++i) {
                const JITMapEntry& entry = headersMap->entries[i];
                if (entry.state != 1) continue;
                if (entry.keyType != 4 || entry.valType != 4) {
                    throw std::runtime_error("http.Response header names and values must be strings");
                }
                const char* nameData = "";
                size_t nameLength = 0;
                jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                                        nameData, nameLength);
                const char* valueData = "";
                size_t valueLength = 0;
                jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(entry.value)),
                                        valueData, valueLength);
                std::string_view name(nameData ? nameData : "", nameLength);
                std::string_view value(valueData ? valueData : "", valueLength);
                if (!jitHttpHeaderNameValid(name) || !jitHttpHeaderValueValid(value)) {
                    throw std::runtime_error("http.Response contains an invalid header");
                }
                bool isContentType = entry.key == reinterpret_cast<int64_t>(keys.contentTypeKey);
                if (!isContentType && name.size() == 12) {
                    static constexpr char kContentType[] = "content-type";
                    isContentType = true;
                    for (size_t j = 0; j < 12; ++j) {
                        if (jitAsciiLowerChar(name[j]) != kContentType[j]) {
                            isContentType = false;
                            break;
                        }
                    }
                }
                res.headers.setUnchecked(name, value);
                if (isContentType) contentTypeSet = true;
            }
        }
    }

