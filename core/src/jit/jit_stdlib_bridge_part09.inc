    if (haveBody && bodyType == 4) {
        const char* data = "";
        size_t length = 0;
        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(bodyVal)), data, length);
        res.body.assign(data ? data : "", length);
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "text/plain");
    } else if (haveBody && bodyType == 3) {
        res.body = "null";
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "application/json");
    } else if (haveBody) {
        thread_local char fastJsonBuffer[512];
        FastJitJsonOut fastOut;
        fastOut.reset(fastJsonBuffer, sizeof(fastJsonBuffer));
        const size_t depthLimit = jitJsonDepthLimit();
        if (bodyType != 6 || !trySerializeTemplateScalarMap(fastOut, bodyVal, depthLimit)) {
            fastOut.reset(fastJsonBuffer, sizeof(fastJsonBuffer));
            appendJitJsonValue(fastOut, bodyVal, bodyType, 0, depthLimit);
        }
        if (!fastOut.overflow) {
            res.body.assign(fastJsonBuffer, static_cast<size_t>(fastOut.cursor - fastJsonBuffer));
        } else {
            thread_local JitJsonOut jsonOut;
            jsonOut.clear();
            appendJitJsonValue(jsonOut, bodyVal, bodyType, 0, depthLimit);
            res.body.assign(jsonOut.data(), jsonOut.size());
        }
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "application/json");
    } else {
        res.body.clear();
        if (!contentTypeSet) res.headers.setUnchecked("Content-Type", "text/plain");
    }
    if (status != 200) res.setStatus(static_cast<int>(status));
    return true;
}

static nevaarize::HTTPHandler makeNevaarizeHTTPHandler(int64_t handlerVal, int64_t handlerType) {
    auto makeStaticHandler = [](std::string staticBody) -> nevaarize::HTTPHandler {
        return [staticBody = std::move(staticBody)](const nevaarize::HTTPRequest&) -> nevaarize::HTTPResponse {
            nevaarize::HTTPResponse res;
            if (!staticBody.empty() && (staticBody[0] == '{' || staticBody[0] == '[')) {
                res.setJSON(staticBody);
            } else {
                res.setText(staticBody);
            }
            return res;
        };
    };
    if (handlerType == 4 && handlerVal != 0) {
        JITString* s = jit_string_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(handlerVal)));
        std::string staticBody = s ? std::string(s->data, static_cast<size_t>(s->length)) : std::string();
        return makeStaticHandler(std::move(staticBody));
    }

    if (handlerType == 8 && handlerVal != 0) {
        std::string constantBody;
        if (jit_lookup_function_constant_return(static_cast<uint64_t>(handlerVal), constantBody)) {
            return makeStaticHandler(std::move(constantBody));
        }
        auto fn = reinterpret_cast<JITCompiledFunc>(handlerVal);
        uint8_t requestFieldMask = 0x3F;
        jit_lookup_function_request_mask(static_cast<uint64_t>(handlerVal), requestFieldMask);
        return [fn, requestFieldMask](const nevaarize::HTTPRequest& req) -> nevaarize::HTTPResponse {
            AsyncWorkerGCScope workerGc;
            int64_t prevCallDepth = jit_call_depth;
            jit_call_depth = 0;
            void* prevExFrame = current_exception_frame;
            current_exception_frame = nullptr;

            nevaarize::HTTPResponse res;
            jmp_buf env;
            current_async_task_env = &env;
            if (setjmp(env) == 0) {
                try {
                    void* reqMap = nullptr;
                    int64_t requestArgType = 3;
                    if (requestFieldMask != 0) {
                        reqMap = jitHttpBuildRequestMap(req, requestFieldMask);
                        requestArgType = 6;
                    }
                    int64_t argsBuf[2] = {reinterpret_cast<int64_t>(reqMap), requestArgType};
                    JITExceptionValue ret = fn(argsBuf, 1);
                    bool envelopeHandled = false;
                    if (ret.type == 6 && ret.val != 0) {
                        envelopeHandled = jitHttpApplyResponseEnvelope(ret, res);
                    }
                    if (envelopeHandled) {
                        // Response envelope already populated status, headers, and body.
                    } else if (ret.type == 6 && ret.val != 0) {
                        thread_local JitJsonOut mapJsonOut;
                        mapJsonOut.clear();
                        appendJitJsonValue(mapJsonOut, ret.val, 6, 0, jitJsonDepthLimit());
                        res.body.assign(mapJsonOut.data(), mapJsonOut.size());
                        res.headers.setUnchecked("Content-Type", "application/json");
                    } else if (ret.type == 4 && ret.val != 0) {
                        const char* bodyData = "";
                        size_t bodyLength = 0;
                        jit_extract_string_view(reinterpret_cast<void*>(static_cast<intptr_t>(ret.val)),
                                                bodyData, bodyLength);
                        bool jsonBody = bodyLength > 0 && (bodyData[0] == '{' || bodyData[0] == '[');
                        res.body.assign(bodyData ? bodyData : "", bodyLength);
                        res.headers.setUnchecked("Content-Type", jsonBody ? "application/json" : "text/plain");
                    } else if (ret.type == 0) {
                        if (ret.val == -2026) {
                            res.statusCode = -1;
                            return res;
                        }
                        res.setText(nevaarize::formatDecimal(ret.val));
                    } else if (ret.type == 1) {
                        double d = 0.0;
                        std::memcpy(&d, &ret.val, sizeof(double));
                        res.setText(nevaarize::stdio_io::formatDoubleDefault(d));
                    } else if (ret.type == 2) {
                        res.setText(ret.val ? "true" : "false");
                    }
                } catch (const std::exception& e) {
                    res = nevaarize::HTTPResponse{};
                    res.setStatus(500);
                    res.setJSON("{\"error\":\"" + jitHttpJsonEscape(e.what() ? e.what() : "Internal Server Error") + "\"}");
                } catch (...) {
                    res = nevaarize::HTTPResponse{};
                    res.setStatus(500);
                    res.setJSON("{\"error\":\"Internal Server Error\"}");
                }
            } else {
                res = nevaarize::HTTPResponse{};
                res.setStatus(500);
                std::string message = "Handler threw runtime exception";
                if (current_exception_type == 4 && current_exception_val != 0) {
                    message = jitHttpExtractString(current_exception_val);
                }
                res.setJSON("{\"error\":\"" + jitHttpJsonEscape(message) + "\"}");
            }

            current_async_task_env = nullptr;
            current_exception_frame = prevExFrame;
            jit_call_depth = prevCallDepth;
            return res;
        };
    }

    jit_fail_runtime("HTTP route handler must be a compiled function or response string");
    return nullptr;
}

static void jitHttpCopyError(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) return;
    size_t pos = 0;
    while (source && *source && pos + 1 < capacity) destination[pos++] = *source++;
    destination[pos] = '\0';
}

extern "C" int64_t jit_http_server_create(int64_t port) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    if (port < 0 || port > 65535) {
        jit_fail_runtime("HTTP server port out of valid range (0..65535)");
    }
    auto srv = std::make_shared<nevaarize::HTTPServer>(static_cast<int>(port));
    std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
    int64_t id = g_nextHttpServerId++;
    g_httpRegistryUsed.store(true, std::memory_order_release);
    g_httpServers.emplace(id, std::move(srv));
    return id;
}

extern "C" int64_t jit_http_unix_server(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    int64_t id = -1;
    char error[160];
    error[0] = '\0';
    {
        std::string unixPath = jitStringArg(path);
        if (unixPath.empty() || unixPath.size() >= 107 || unixPath.find('\0') != std::string::npos) {
            jitHttpCopyError(error, sizeof(error), "Invalid HTTP Unix socket path");
        } else {
            try {
                auto srv = std::make_shared<nevaarize::HTTPServer>(unixPath);
                std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
                id = g_nextHttpServerId++;
                g_httpRegistryUsed.store(true, std::memory_order_release);
                g_httpServers.emplace(id, std::move(srv));
            } catch (const std::exception& e) {
                jitHttpCopyError(error, sizeof(error), e.what());
            } catch (...) {
                jitHttpCopyError(error, sizeof(error), "HTTP Unix server creation failed");
            }
        }
    }
    if (error[0]) jit_raise_runtime_error(error);
    return id;
}

extern "C" int64_t jit_http_use(int64_t serverId, int64_t handlerVal, int64_t handlerType) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) jit_fail_runtime("Invalid HTTP server handle passed to http.Use");
    auto handler = makeNevaarizeHTTPHandler(handlerVal, handlerType);
    srv->use(std::move(handler));
    return 1;
}

static bool tryExtractStaticBody(int64_t handlerVal, int64_t handlerType, std::string& body) {
    if (handlerType == 4 && handlerVal != 0) {
        JITString* s = jit_string_from_data_checked(reinterpret_cast<void*>(static_cast<intptr_t>(handlerVal)));
        if (!s) return false;
        body = std::string(s->data, static_cast<size_t>(s->length));
        return true;
    }
    if (handlerType == 8 && handlerVal != 0) {
        return jit_lookup_function_constant_return(static_cast<uint64_t>(handlerVal), body);
    }
    return false;
}

extern "C" int64_t jit_http_server_route(int64_t serverId, const char* method, const char* path,
                                         int64_t handlerVal, int64_t handlerType) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Route");
    }
    if (!method || !path) {
        jit_fail_runtime("http.Route requires non-null method and path strings");
    }
    std::string staticBody;
    if (tryExtractStaticBody(handlerVal, handlerType, staticBody)) {
        srv->registerStaticRoute(jitStringArg(method), jitStringArg(path), staticBody);
        return 1;
    }
    uint8_t requestFieldMask = 0x3F;
    if (handlerType == 8 && handlerVal != 0) {
        jit_lookup_function_request_mask(static_cast<uint64_t>(handlerVal), requestFieldMask);
    } else if (handlerType == 4) {
        requestFieldMask = 0;
    }
    auto handler = makeNevaarizeHTTPHandler(handlerVal, handlerType);
    srv->registerRoute(jitStringArg(method), jitStringArg(path), std::move(handler), requestFieldMask);
    return 1;
}

extern "C" int64_t jit_http_server_listen(int64_t serverId) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Listen");
    }
    char error[160];
    error[0] = '\0';
    try {
        srv->run();
    } catch (const std::exception& e) {
        jitHttpCopyError(error, sizeof(error), e.what());
    } catch (...) {
        jitHttpCopyError(error, sizeof(error), "HTTP server listen failed");
    }
    if (error[0]) {
        srv.reset();
        jit_fail_runtime(error);
    }
    return 1;
}

extern "C" int64_t jit_http_server_listen_async(int64_t serverId) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.ListenAsync");
    }
    char error[160];
    error[0] = '\0';
    int64_t resultPort = 0;
    try {
        srv->startAsync();
        resultPort = static_cast<int64_t>(srv->port());
    } catch (const std::exception& e) {
        jitHttpCopyError(error, sizeof(error), e.what());
    } catch (...) {
        jitHttpCopyError(error, sizeof(error), "HTTP server listen failed");
    }
    if (error[0]) {
        srv.reset();
        jit_fail_runtime(error);
    }
    return resultPort;
}

extern "C" int64_t jit_http_server_port(int64_t serverId) {
    JITExecutionGuard guard;
    auto srv = lookupHTTPServer(serverId);
    if (!srv) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Port");
    }
    return static_cast<int64_t>(srv->port());
}

extern "C" int64_t jit_http_server_stop(int64_t serverId) {
    JITExecutionGuard guard;
    std::shared_ptr<nevaarize::HTTPServer> srv;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_httpRegistryMutex);
        auto it = g_httpServers.find(serverId);
        if (it != g_httpServers.end()) {
            srv = it->second;
            g_httpServers.erase(it);
            if (g_defaultHttpServerId == serverId) {
                g_defaultHttpServerId = 0;
            }
            found = true;
        }
    }
    if (!found) {
        jit_fail_runtime("Invalid HTTP server handle passed to http.Stop");
    }
    if (srv) srv->stop();
    return 1;
}

extern "C" void* jit_http_server_stats(int64_t serverId) {
    JITExecutionGuard guard;
    nevaarize::HTTPStats snapshot;
    {
        auto srv = lookupHTTPServer(serverId);
        if (!srv) {
            jit_fail_runtime("Invalid HTTP server handle passed to http.Stats");
        }
        snapshot = srv->stats();
    }
    void* map = jit_alloc_map(25);
    map = jitHttpMapSetStringKey(map, "accepted", snapshot.accepted, 0);
    map = jitHttpMapSetStringKey(map, "active", snapshot.active, 0);
    map = jitHttpMapSetStringKey(map, "completed", snapshot.completed, 0);
    map = jitHttpMapSetStringKey(map, "rejected", snapshot.rejected, 0);
    map = jitHttpMapSetStringKey(map, "parseErrors", snapshot.parseErrors, 0);
    map = jitHttpMapSetStringKey(map, "handlerErrors", snapshot.handlerErrors, 0);
    map = jitHttpMapSetStringKey(map, "bytesIn", snapshot.bytesIn, 0);
    map = jitHttpMapSetStringKey(map, "bytesOut", snapshot.bytesOut, 0);
    map = jitHttpMapSetStringKey(map, "maxConnections", snapshot.maxConnections, 0);
    map = jitHttpMapSetStringKey(map, "maxHeaderBytes", snapshot.maxHeaderBytes, 0);
    map = jitHttpMapSetStringKey(map, "maxBodyBytes", snapshot.maxBodyBytes, 0);
    map = jitHttpMapSetStringKey(map, "maxResponseBytes", snapshot.maxResponseBytes, 0);
    map = jitHttpMapSetStringKey(map, "activeBodyBytes", snapshot.activeBodyBytes, 0);
    map = jitHttpMapSetStringKey(map, "activeBodyBudget", snapshot.activeBodyBudget, 0);
    map = jitHttpMapSetStringKey(map, "workers", snapshot.workers, 0);
    map = jitHttpMapSetStringKey(map, "readTimeoutMs", snapshot.readTimeoutMs, 0);
    map = jitHttpMapSetStringKey(map, "writeTimeoutMs", snapshot.writeTimeoutMs, 0);
    map = jitHttpMapSetStringKey(map, "memoryBudgetBytes", snapshot.memoryBudgetBytes, 0);
    map = jitHttpMapSetStringKey(map, "bufferMaxBytes", snapshot.bufferMaxBytes, 0);
    map = jitHttpMapSetStringKey(map, "bufferMaxTotalBytes", snapshot.bufferMaxTotalBytes, 0);
    map = jitHttpMapSetStringKey(map, "asyncQueueLimit", snapshot.asyncQueueLimit, 0);
    map = jitHttpMapSetStringKey(map, "maxHandles", snapshot.maxHandles, 0);
    map = jitHttpMapSetStringKey(map, "smartLimits", snapshot.smartLimits, 0);
    map = jitHttpMapSetStringKey(map, "budgetSource", snapshot.budgetSource, 0);
    map = jitHttpMapSetStringKey(map, "staleBudget", snapshot.staleBudget, 0);
    return map;
}

extern "C" void* jit_http_response(int64_t status, void* headersPtr,
                                   int64_t bodyVal, int64_t bodyType) {
    JITExecutionGuard guard;
    void* headersMap = headersPtr;
    if (headersMap) {
        JITMap* map = jit_map_from_entries_checked(headersMap);
        if (!map || map->magic != JIT_MAP_MAGIC) {
            jit_fail_runtime("http.Response headers must be a map");
        }
    } else {
        headersMap = jitHttpAllocMapRaw(0);
    }
    const JitHttpKeyCache& cache = g_jitHttpKeys;
    void* entries = jitHttpAllocMapRaw(4, false);
    JITMap* map = reinterpret_cast<JITMap*>(
        static_cast<char*>(entries) - offsetof(JITMap, entries));
    std::memcpy(map, cache.responseTemplate, JitHttpKeyCache::RESPONSE_MAP_BYTES);
    map->entries[cache.statusSlot].value = status;
    map->entries[cache.headersSlot].value = reinterpret_cast<int64_t>(headersMap);
    JITMapEntry& bodyEntry = map->entries[cache.bodySlot];
    bodyEntry.value = bodyVal;
    bodyEntry.valType = static_cast<int8_t>(bodyType);
    return entries;
}

extern "C" int64_t jit_http_route(const char* method, const char* path,
                                  int64_t handlerVal, int64_t handlerType) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    if (!method || !path) {
        jit_fail_runtime("http.route requires non-null method and path strings");
    }
    auto srv = getOrCreateDefaultHTTPServer(8080);
    std::string staticBody;
    if (tryExtractStaticBody(handlerVal, handlerType, staticBody)) {
        srv->registerStaticRoute(jitStringArg(method), jitStringArg(path), staticBody);
        return 1;
    }
    uint8_t requestFieldMask = 0x3F;
    if (handlerType == 8 && handlerVal != 0) {
        jit_lookup_function_request_mask(static_cast<uint64_t>(handlerVal), requestFieldMask);
    } else if (handlerType == 4) {
        requestFieldMask = 0;
    }
    auto handler = makeNevaarizeHTTPHandler(handlerVal, handlerType);
    srv->registerRoute(jitStringArg(method), jitStringArg(path), std::move(handler), requestFieldMask);
    return 1;
}

extern "C" int64_t jit_http_serve(int64_t port) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_fail_runtime("Network capability denied");
    }
    if (port < 0 || port > 65535) {
        jit_fail_runtime("HTTP server port out of valid range (0..65535)");
    }
    auto srv = getOrCreateDefaultHTTPServer(static_cast<int>(port));
    srv->setPort(static_cast<int>(port));
    char error[160];
    error[0] = '\0';
    try {
        srv->run();
    } catch (const std::exception& e) {
        jitHttpCopyError(error, sizeof(error), e.what());
    } catch (...) {
        jitHttpCopyError(error, sizeof(error), "HTTP server listen failed");
    }
    if (error[0]) {
        srv.reset();
        jit_fail_runtime(error);
    }
    return 1;
}

extern "C" void* jit_http_parse(const char* jsonStr) {
    JITExecutionGuard guard;
    if (!jsonStr) return jit_alloc_map(0);
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        std::string text = jitStringArg(jsonStr);
        auto result = nevaarize::stdlib::parseJSONString(text);
        res = jit_value_to_result_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting HTTP request");
    return res.ptr;
}

extern "C" void* jit_http_stringify(void* mapPtr) {
    JITExecutionGuard guard;
    return jit_json_stringify(reinterpret_cast<int64_t>(mapPtr));
}

static void* jitHttpMapSetKeyTry(void* map, const char* key, int64_t value,
                                   int64_t valueType, bool& failed) {
    void* keyPtr = jit_try_alloc_string_copy(key, std::strlen(key));
    if (!keyPtr) {
        failed = true;
        return map;
    }
    return jit_map_set_typed(map, reinterpret_cast<int64_t>(keyPtr), value, 4, valueType);
}

static void* jitHttpMapSetStringTry(void* map, const char* key, const std::string& value,
                                    bool& failed) {
    void* valuePtr = jit_try_alloc_string_copy(value.data(), value.size());
    if (!valuePtr) {
        failed = true;
        return map;
    }
    return jitHttpMapSetKeyTry(map, key, reinterpret_cast<int64_t>(valuePtr), 4, failed);
}

static void* jitHttpClientResponseMapTry(const nevaarize::stdlib::HTTPClientResponse& response,
                                         bool& failed) {
    void* map = jit_try_alloc_map(5);
    if (!map) {
        failed = true;
        return nullptr;
    }
    map = jitHttpMapSetKeyTry(map, "status", response.statusCode, 0, failed);
    if (failed) return map;
    std::string statusText = response.statusText.empty()
        ? std::string(response.statusCode > 0 ? "" : "Error")
        : response.statusText;
    map = jitHttpMapSetStringTry(map, "statusText", statusText, failed);
    if (failed) return map;
    map = jitHttpMapSetStringTry(map, "body", response.body, failed);
    if (failed) return map;
    map = jitHttpMapSetStringTry(map, "error", response.error, failed);
    if (failed) return map;
    void* headersMap = jit_try_alloc_map(static_cast<int64_t>(response.headers.size()));
    if (!headersMap) {
        failed = true;
        return map;
    }
    for (const auto& [name, value] : response.headers) {
        headersMap = jitHttpMapSetStringTry(headersMap, name.c_str(), value, failed);
        if (failed) return map;
    }
    map = jitHttpMapSetKeyTry(map, "headers", reinterpret_cast<int64_t>(headersMap), 6, failed);
    return map;
}

extern "C" void* jit_http_request(void* methodPtr, void* urlPtr, void* headersPtr,
                                  void* bodyPtr, int64_t timeoutMs) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        void* result = nullptr;
        bool failed = false;
        {
            nevaarize::stdlib::HTTPClientResponse denied;
            denied.error = "Network capability denied";
            result = jitHttpClientResponseMapTry(denied, failed);
        }
        if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
        return result;
    }
    JITMap* headersMap = nullptr;
    if (headersPtr) {
        headersMap = jit_map_from_entries_checked(headersPtr);
        if (!headersMap || headersMap->magic != JIT_MAP_MAGIC) {
            jit_fail_runtime("http.Request headers must be a map of strings");
        }
        for (int64_t i = 0; i < headersMap->capacity; ++i) {
            const JITMapEntry& entry = headersMap->entries[i];
            if (entry.state != 1) continue;
            if (entry.keyType != 4 || entry.valType != 4) {
                jit_fail_runtime("http.Request header names and values must be strings");
            }
        }
    }
    void* result = nullptr;
    bool failed = false;
    {
        std::string method = methodPtr ? jitStringArg(static_cast<const char*>(methodPtr)) : "GET";
        std::string url = urlPtr ? jitStringArg(static_cast<const char*>(urlPtr)) : "";
        std::string body = bodyPtr ? jitStringArg(static_cast<const char*>(bodyPtr)) : "";
        std::unordered_map<std::string, std::string> headers;
        if (headersMap) {
            for (int64_t i = 0; i < headersMap->capacity; ++i) {
                const JITMapEntry& entry = headersMap->entries[i];
                if (entry.state != 1) continue;
                headers[jitHttpExtractString(entry.key)] = jitHttpExtractString(entry.value);
            }
        }
        auto response = nevaarize::stdlib::httpClientRequest(method, url, headers, body, timeoutMs);
        result = jitHttpClientResponseMapTry(response, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
    return result;
}

extern "C" void* jit_http_get(void* urlPtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::string url = urlPtr ? jitStringArg(static_cast<const char*>(urlPtr)) : "";
        std::unordered_map<std::string, std::string> headers;
        auto response = nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)
            ? nevaarize::stdlib::httpClientRequest("GET", url, headers, "", 0)
            : nevaarize::stdlib::HTTPClientResponse{};
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
            response.error = "Network capability denied";
        }
        result = jitHttpClientResponseMapTry(response, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
    return result;
}

extern "C" void* jit_http_post(void* urlPtr, void* bodyPtr, void* contentTypePtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    bool failed = false;
    {
        std::string url = urlPtr ? jitStringArg(static_cast<const char*>(urlPtr)) : "";
        std::string body = bodyPtr ? jitStringArg(static_cast<const char*>(bodyPtr)) : "";
        std::string contentType = contentTypePtr ? jitStringArg(static_cast<const char*>(contentTypePtr)) : "application/json";
        std::unordered_map<std::string, std::string> headers;
        if (!contentType.empty()) headers["Content-Type"] = contentType;
        auto response = nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)
            ? nevaarize::stdlib::httpClientRequest("POST", url, headers, body, 0)
            : nevaarize::stdlib::HTTPClientResponse{};
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
            response.error = "Network capability denied";
        }
        result = jitHttpClientResponseMapTry(response, failed);
    }
    if (failed || !result) jit_raise_runtime_error("Out of memory while allocating HTTP response");
    return result;
}
