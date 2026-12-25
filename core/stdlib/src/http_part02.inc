size_t HTTPResponse::buildIntoRaw(char* out, size_t capacity, bool keepAlive) const {
    if (!out) return 0;
    const bool defaultOk = statusCode == 200 &&
        (statusText.empty() || (statusText.size() == 2 && statusText[0] == 'O' && statusText[1] == 'K'));
    if (defaultOk && headers.size() == 1) {
        const HTTPHeaderView entry = headers.at(0);
        const size_t nameSize = entry.name.size();
        if (nameSize != 14 && nameSize != 10 && nameSize != 17) {
            const size_t bodySize = body.size();
            const size_t digits = decimalDigitCount(static_cast<unsigned long long>(bodySize));
            const size_t total = 17 + nameSize + 2 + entry.value.size() + 2 +
                16 + digits + (keepAlive ? 28 : 23) + bodySize;
            if (total > capacity) return 0;
            char* cursor = out;
            cursor = writeLiteralBytes(cursor, "HTTP/1.1 200 OK\r\n");
            httpCopyBytes(cursor, entry.name.data(), nameSize);
            cursor += nameSize;
            cursor = writeLiteralBytes(cursor, ": ");
            httpCopyBytes(cursor, entry.value.data(), entry.value.size());
            cursor += entry.value.size();
            cursor = writeLiteralBytes(cursor, "\r\nContent-Length: ");
            cursor = writeDecimal(cursor, static_cast<unsigned long long>(bodySize));
            if (keepAlive) {
                cursor = writeLiteralBytes(cursor, "\r\nConnection: keep-alive\r\n\r\n");
            } else {
                cursor = writeLiteralBytes(cursor, "\r\nConnection: close\r\n\r\n");
            }
            if (bodySize != 0) {
                httpCopyBytes(cursor, body.data(), bodySize);
                cursor += bodySize;
            }
            return static_cast<size_t>(cursor - out);
        }
    }
    int code = (statusCode >= 100 && statusCode <= 599) ? statusCode : 500;
    const char* defaultReason = defaultStatusText(code);
    std::string_view reason = statusText.empty()
        ? std::string_view(defaultReason) : std::string_view(statusText);
    for (char ch : reason) {
        if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7F) {
            reason = defaultReason;
            break;
        }
    }
    size_t headerBytes = 15 + reason.size() + 16 + 20 + (keepAlive ? 28 : 23);
    for (size_t i = 0; i < headers.size(); ++i) {
        const HTTPHeaderView entry = headers.at(i);
        if (equalsLowerAscii<"content-length">(entry.name) ||
            equalsLowerAscii<"connection">(entry.name) ||
            equalsLowerAscii<"transfer-encoding">(entry.name)) {
            continue;
        }
        headerBytes += entry.name.size() + 2 + entry.value.size() + 2;
    }
    const size_t bodySize = body.size();
    const size_t total = headerBytes + bodySize;
    if (total > capacity) return 0;
    char* cursor = out;
    cursor = writeLiteralBytes(cursor, "HTTP/1.1 ");
    cursor = writeDecimal(cursor, static_cast<unsigned long long>(code));
    *cursor++ = ' ';
    if (!reason.empty()) {
        httpCopyBytes(cursor, reason.data(), reason.size());
        cursor += reason.size();
    }
    cursor = writeLiteralBytes(cursor, "\r\n");
    for (size_t i = 0; i < headers.size(); ++i) {
        const HTTPHeaderView entry = headers.at(i);
        if (equalsLowerAscii<"content-length">(entry.name) ||
            equalsLowerAscii<"connection">(entry.name) ||
            equalsLowerAscii<"transfer-encoding">(entry.name)) {
            continue;
        }
        httpCopyBytes(cursor, entry.name.data(), entry.name.size());
        cursor += entry.name.size();
        cursor = writeLiteralBytes(cursor, ": ");
        httpCopyBytes(cursor, entry.value.data(), entry.value.size());
        cursor += entry.value.size();
        cursor = writeLiteralBytes(cursor, "\r\n");
    }
    cursor = writeLiteralBytes(cursor, "Content-Length: ");
    cursor = writeDecimal(cursor, static_cast<unsigned long long>(bodySize));
    if (keepAlive) {
        cursor = writeLiteralBytes(cursor, "\r\nConnection: keep-alive\r\n\r\n");
    } else {
        cursor = writeLiteralBytes(cursor, "\r\nConnection: close\r\n\r\n");
    }
    if (bodySize != 0) {
        httpCopyBytes(cursor, body.data(), bodySize);
        cursor += bodySize;
    }
    return static_cast<size_t>(cursor - out);
}

std::string HTTPResponse::build(bool keepAlive) const {
    std::string out;
    buildInto(out, keepAlive);
    return out;
}

// ============================================================================
// HTTPServer implementation
// ============================================================================

namespace {

size_t resolveHTTPWorkerCount() {
    size_t configured = nevaarize::httpWorkerCountLimit();
    if (configured != 0) return std::min<size_t>(256, std::max<size_t>(1, configured));
    return std::min<size_t>(256, nevaarize::ResourceBudget::instance().httpWorkers());
}

class BodyByteReservation {
public:
    explicit BodyByteReservation(std::atomic<int64_t>& counter) : counter_(counter) {}
    ~BodyByteReservation() {
        if (reserved_ > 0) counter_.fetch_sub(reserved_, std::memory_order_acq_rel);
    }
    bool tryAcquire(size_t bytes) {
        if (bytes == 0) return true;
        const int64_t maxValue = std::numeric_limits<int64_t>::max();
        if (bytes > static_cast<size_t>(maxValue)) return false;
        int64_t amount = static_cast<int64_t>(bytes);
        size_t budget = nevaarize::httpActiveBodyBudgetBytes();
        if (budget == 0) {
            counter_.fetch_add(amount, std::memory_order_acq_rel);
            reserved_ += amount;
            return true;
        }
        int64_t limit = budget > static_cast<size_t>(maxValue)
            ? maxValue : static_cast<int64_t>(budget);
        int64_t current = counter_.load(std::memory_order_acquire);
        while (true) {
            if (current > limit - amount) return false;
            if (counter_.compare_exchange_weak(current, current + amount,
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                reserved_ += amount;
                return true;
            }
        }
    }

private:
    std::atomic<int64_t>& counter_;
    int64_t reserved_ = 0;
};

} // namespace

namespace {
std::atomic<uint64_t> g_httpServerInstanceCounter{1};
}

HTTPServer::HTTPServer(int port)
    : port_(port)
    , serverSocket_(-1)
    , bindAddress_(nevaarize::httpBindAddress())
    , maxHeaderBytes_(nevaarize::httpMaxHeaderBytesLimit())
    , keepAliveMaxRequests_(nevaarize::httpKeepAliveMaxRequestsLimit())
    , readTimeoutMs_(nevaarize::httpReadTimeoutMs())
    , writeTimeoutMs_(nevaarize::httpWriteTimeoutMs())
    , workerCount_(resolveHTTPWorkerCount())
    , instanceId_(g_httpServerInstanceCounter.fetch_add(1, std::memory_order_relaxed))
    , running_(false) {}

HTTPServer::HTTPServer(const std::string& unixPath)
    : port_(0)
    , serverSocket_(-1)
    , bindAddress_()
    , unixPath_(unixPath)
    , maxHeaderBytes_(nevaarize::httpMaxHeaderBytesLimit())
    , keepAliveMaxRequests_(nevaarize::httpKeepAliveMaxRequestsLimit())
    , readTimeoutMs_(nevaarize::httpReadTimeoutMs())
    , writeTimeoutMs_(nevaarize::httpWriteTimeoutMs())
    , workerCount_(resolveHTTPWorkerCount())
    , instanceId_(g_httpServerInstanceCounter.fetch_add(1, std::memory_order_relaxed))
    , running_(false) {}

HTTPServer::~HTTPServer() {
    stop();
    if (!unixPath_.empty()) {
        ::unlink(unixPath_.c_str());
    }
}

void HTTPServer::use(HTTPHandler middleware) {
    std::lock_guard<std::mutex> lock(routesMutex_);
    auto next = std::make_shared<std::vector<HTTPHandler>>(*middlewares_);
    next->push_back(std::move(middleware));
    middlewares_ = std::move(next);
}

HTTPStats HTTPServer::stats() const {
    HTTPStats snapshot;
    snapshot.accepted = acceptedClients_.load();
    snapshot.active = activeClients_.load();
    snapshot.completed = fallbackCompletedRequests_.load();
    snapshot.rejected = rejectedRequests_.load();
    snapshot.parseErrors = parseErrorCount_.load();
    snapshot.handlerErrors = handlerErrorCount_.load();
    snapshot.bytesIn = fallbackBytesIn_.load();
    snapshot.bytesOut = fallbackBytesOut_.load();
    for (const auto& counters : workerCounters_) {
        if (!counters) continue;
        snapshot.completed += counters->completed.load(std::memory_order_relaxed);
        snapshot.bytesIn += counters->bytesIn.load(std::memory_order_relaxed);
        snapshot.bytesOut += counters->bytesOut.load(std::memory_order_relaxed);
    }
    nevaarize::ResourceBudgetStatus budget = nevaarize::ResourceBudget::instance().status();
    snapshot.maxConnections = static_cast<int64_t>(budget.httpMaxConnections);
    snapshot.maxHeaderBytes = static_cast<int64_t>(maxHeaderBytes_);
    snapshot.maxBodyBytes = static_cast<int64_t>(budget.httpMaxBodyBytes);
    snapshot.maxResponseBytes = static_cast<int64_t>(budget.httpMaxResponseBytes);
    snapshot.activeBodyBytes = activeBodyBytes_.load(std::memory_order_acquire);
    snapshot.activeBodyBudget = static_cast<int64_t>(budget.httpActiveBodyBytes);
    snapshot.workers = static_cast<int64_t>(workerCount_);
    snapshot.readTimeoutMs = readTimeoutMs_;
    snapshot.writeTimeoutMs = writeTimeoutMs_;
    snapshot.memoryBudgetBytes = static_cast<int64_t>(
        budget.gcHeapBytes > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.gcHeapBytes));
    snapshot.bufferMaxBytes = static_cast<int64_t>(
        budget.bufferMaxBytes > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.bufferMaxBytes));
    snapshot.bufferMaxTotalBytes = static_cast<int64_t>(
        budget.bufferMaxTotalBytes > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.bufferMaxTotalBytes));
    snapshot.asyncQueueLimit = static_cast<int64_t>(
        budget.asyncQueueLimit > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.asyncQueueLimit));
    snapshot.maxHandles = static_cast<int64_t>(
        budget.maxHandleLimit > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.maxHandleLimit));
    snapshot.smartLimits = budget.smartEnabled ? 1 : 0;
    snapshot.budgetSource = static_cast<int64_t>(budget.source);
    snapshot.staleBudget = budget.stale ? 1 : 0;
    snapshot.memoryPressure10 = budget.memoryPressure10;
    snapshot.cpuPressure10 = budget.cpuPressure10;
    return snapshot;
}

void HTTPServer::get(const std::string& path, HTTPHandler handler) {
    registerRoute("GET", path, std::move(handler));
}

void HTTPServer::post(const std::string& path, HTTPHandler handler) {
    registerRoute("POST", path, std::move(handler));
}

void HTTPServer::registerRoute(const std::string& method, const std::string& path,
                               HTTPHandler handler, uint8_t requestFieldMask) {
    std::string upperMethod = method.empty() ? "GET" : method;
    for (char& ch : upperMethod) ch = asciiUpperChar(ch);
    std::string normalizedPath = path.empty() ? "/" : path;
    std::lock_guard<std::mutex> lock(routesMutex_);
    RouteEntry entry;
    entry.handler = std::move(handler);
    entry.requestFieldMask = requestFieldMask;
    routes_[upperMethod][normalizedPath] = std::move(entry);
    routeVersion_.fetch_add(1, std::memory_order_release);
}

void HTTPServer::registerStaticRoute(const std::string& method, const std::string& path,
                                     const std::string& body) {
    std::string upperMethod = method.empty() ? "GET" : method;
    for (char& ch : upperMethod) ch = asciiUpperChar(ch);
    std::string normalizedPath = path.empty() ? "/" : path;
    HTTPResponse response;
    if (!body.empty() && (body[0] == '{' || body[0] == '[')) {
        response.setJSON(body);
    } else {
        response.setText(body);
    }
    RouteEntry entry;
    entry.requestFieldMask = 0;
    entry.isStatic = true;
    entry.staticKeepAliveResponse = response.build(true);
    entry.staticCloseResponse = response.build(false);
    std::lock_guard<std::mutex> lock(routesMutex_);
    routes_[upperMethod][normalizedPath] = std::move(entry);
    routeVersion_.fetch_add(1, std::memory_order_release);
}

[[gnu::always_inline]] static inline uint64_t routeTextMask(size_t length) {
    return length >= 8 ? ~0ULL : ((1ULL << (length * 8)) - 1ULL);
}

[[gnu::always_inline]] static inline bool sameRouteText(const std::string& cached,
                                                         size_t cachedLength,
                                                         uint64_t cachedMask,
                                                         std::string_view incoming) {
    const size_t length = incoming.size();
    if (cachedLength != length) return false;
    if (length == 0) return true;
    if (length <= 8) {
        uint64_t a = 0;
        uint64_t b = 0;
        std::memcpy(&a, cached.data(), 8);
        std::memcpy(&b, incoming.data(), 8);
        return ((a ^ b) & cachedMask) == 0;
    }
    return std::memcmp(cached.data(), incoming.data(), length) == 0;
}

void HTTPServer::resolveRoute(std::string_view method, std::string_view path,
                             ResolvedRoute& route, HTTPRequest* requestOut) const {
    struct RouteCacheEntry {
        const HTTPServer* server = nullptr;
        uint64_t instanceId = 0;
        uint64_t version = 0;
        size_t methodLength = 0;
        size_t pathLength = 0;
        uint64_t methodMask = 0;
        uint64_t pathMask = 0;
        std::string method;
        std::string path;
        HTTPHandler handler;
        uint8_t requestMask = 0;
        bool isStatic = false;
        bool hasParams = false;
        std::string pattern;
        std::string staticKeepAlive;
        std::string staticClose;
    };
    thread_local RouteCacheEntry cache;
    if (requestOut) requestOut->params.clear();
    auto applyParams = [&](const std::string& pattern, std::string_view concrete) {
        if (!requestOut) return;
        std::vector<std::pair<std::string, std::string>> params;
        if (httpMatchRoutePattern(pattern, std::string(concrete), params)) {
            requestOut->params = std::move(params);
        }
    };
    const uint64_t currentVersion = routeVersion_.load(std::memory_order_acquire);
    if (!(cache.server == this && cache.instanceId == instanceId_ &&
          cache.version == currentVersion &&
          sameRouteText(cache.method, cache.methodLength, cache.methodMask, method) &&
          sameRouteText(cache.path, cache.pathLength, cache.pathMask, path))) {
        std::string methodKey(method);
        std::string pathKey(path);
        std::lock_guard<std::mutex> lock(routesMutex_);
        cache.hasParams = false;
        cache.pattern.clear();
        auto methodIt = routes_.find(methodKey);
        if (methodIt != routes_.end()) {
            auto pathIt = methodIt->second.find(pathKey);
            const std::string* matchedPattern = nullptr;
            if (pathIt == methodIt->second.end()) {
                const std::string* bestWildcard = nullptr;
                for (const auto& routeEntry : methodIt->second) {
                    const std::string& pattern = routeEntry.first;
                    if (pattern.empty() || pattern.back() != '*') continue;
                    size_t prefixLength = pattern.size() - 1;
                    if (path.size() < prefixLength) continue;
                    if (path.compare(0, prefixLength, pattern.data(), prefixLength) != 0) continue;
                    if (!bestWildcard || pattern.size() > bestWildcard->size()) {
                        bestWildcard = &pattern;
                    }
                }
                if (bestWildcard) {
                    pathIt = methodIt->second.find(*bestWildcard);
                }
            }
            if (pathIt == methodIt->second.end()) {
                const std::string* paramRoute = nullptr;
                for (const auto& routeEntry : methodIt->second) {
                    const std::string& pattern = routeEntry.first;
                    if (pattern.find(':') == std::string::npos) continue;
                    std::vector<std::pair<std::string, std::string>> ignored;
                    if (httpMatchRoutePattern(pattern, pathKey, ignored)) {
                        paramRoute = &pattern;
                        break;
                    }
                }
                if (paramRoute) {
                    pathIt = methodIt->second.find(*paramRoute);
                    matchedPattern = paramRoute;
                }
            }
            if (pathIt != methodIt->second.end()) {
                cache.handler = pathIt->second.handler;
                cache.requestMask = pathIt->second.requestFieldMask;
                cache.isStatic = pathIt->second.isStatic;
                cache.staticKeepAlive = pathIt->second.staticKeepAliveResponse;
                cache.staticClose = pathIt->second.staticCloseResponse;
                if (matchedPattern && matchedPattern->find(':') != std::string::npos) {
                    cache.hasParams = true;
                    cache.pattern = *matchedPattern;
                }
            } else {
                cache.handler = nullptr;
                cache.requestMask = 0x3F;
                cache.isStatic = false;
                cache.staticKeepAlive.clear();
                cache.staticClose.clear();
            }
        } else {
            cache.handler = nullptr;
            cache.requestMask = 0x3F;
            cache.isStatic = false;
            cache.staticKeepAlive.clear();
            cache.staticClose.clear();
        }
        cache.server = this;
        cache.instanceId = instanceId_;
        cache.version = currentVersion;
        cache.method = std::move(methodKey);
        cache.path = std::move(pathKey);
        cache.methodLength = cache.method.size();
        cache.pathLength = cache.path.size();
        cache.methodMask = routeTextMask(cache.methodLength);
        cache.pathMask = routeTextMask(cache.pathLength);
    }
    route.requestFieldMask = cache.requestMask;
    if (cache.isStatic) {
        route.handler = nullptr;
        route.staticKeepAliveResponse = &cache.staticKeepAlive;
        route.staticCloseResponse = &cache.staticClose;
    } else {
        route.handler = cache.handler ? &cache.handler : nullptr;
        route.staticKeepAliveResponse = nullptr;
        route.staticCloseResponse = nullptr;
        if (cache.hasParams) applyParams(cache.pattern, path);
    }
}

[[gnu::always_inline]] static inline void assignStringBytes(std::string& target, const char* data, size_t length) {
    target.assign(data, length);
}

[[gnu::always_inline]] static inline void assignBodyBytes(HTTPBody& target, const char* data, size_t length) {
    target.assign(data, length);
}

[[gnu::always_inline]] static inline size_t findByteFast(const char* data, size_t length,
                                                           unsigned char needle) {
    if (length == 0) return std::string_view::npos;
#if defined(__x86_64__)
    if (length < 64) {
        const __m128i target = _mm_set1_epi8(static_cast<char>(needle));
        size_t i = 0;
        while (i + 16 <= length) {
            const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, target)));
            if (mask != 0) return i + static_cast<size_t>(__builtin_ctz(mask));
            i += 16;
        }
        if (i < length && length >= 16) {
            const size_t tailStart = length - 16;
            const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + tailStart));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, target)));
            mask &= ~((1u << (i - tailStart)) - 1u);
            if (mask != 0) return tailStart + static_cast<size_t>(__builtin_ctz(mask));
            return std::string_view::npos;
        }
        while (i + 8 <= length) {
            const __m128i block = _mm_loadl_epi64(
                reinterpret_cast<const __m128i*>(data + i));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, target))) & 0xFFu;
            if (mask != 0) return i + static_cast<size_t>(__builtin_ctz(mask));
            i += 8;
        }
        for (; i < length; ++i) {
            if (static_cast<unsigned char>(data[i]) == needle) return i;
        }
        return std::string_view::npos;
    }
#endif
    const void* found = std::memchr(data, needle, length);
    if (!found) return std::string_view::npos;
    return static_cast<size_t>(static_cast<const char*>(found) - data);
}

[[gnu::always_inline]] static inline size_t findChar(std::string_view text, char ch, size_t start = 0) {
    if (start >= text.size()) return std::string_view::npos;
    size_t found = findByteFast(text.data() + start, text.size() - start,
                                static_cast<unsigned char>(ch));
    return found == std::string_view::npos ? found : found + start;
}

[[gnu::always_inline]] static inline size_t findCRLFFrom(const char* data, size_t size,
                                                           size_t start) {
    if (start + 1 >= size) return std::string_view::npos;
    const size_t limit = size - 1;
    size_t pos = start;
#if defined(__x86_64__)
    const __m128i lf = _mm_set1_epi8('\n');
    while (pos + 16 <= size) {
        const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + pos));
        uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, lf)));
        while (mask != 0) {
            size_t index = pos + static_cast<size_t>(__builtin_ctz(mask));
            if (index > start && index <= limit && data[index - 1] == '\r') return index - 1;
            mask &= mask - 1;
        }
        pos += 16;
    }
    if (pos < size && size >= 16) {
        const size_t tailStart = size - 16;
        const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + tailStart));
        uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, lf)));
        const size_t skip = pos - tailStart;
        if (skip < 32) mask &= ~((1u << skip) - 1u);
        while (mask != 0) {
            size_t index = tailStart + static_cast<size_t>(__builtin_ctz(mask));
            if (index > start && index <= limit && data[index - 1] == '\r') return index - 1;
            mask &= mask - 1;
        }
        return std::string_view::npos;
    }
#endif
    while (pos < limit) {
        const void* found = std::memchr(data + pos, '\r', limit - pos);
        if (!found) return std::string_view::npos;
        size_t index = static_cast<size_t>(static_cast<const char*>(found) - data);
        if (data[index + 1] == '\n') return index;
        pos = index + 1;
    }
    return std::string_view::npos;
}

[[gnu::always_inline]] static inline size_t findCRLF(std::string_view text, size_t start = 0) {
    return findCRLFFrom(text.data(), text.size(), start);
}

[[gnu::always_inline]] static inline void scanHeaderLine(const char* data, size_t size,
                                                             size_t start, size_t& lineEndOut,
                                                             size_t& colonOut,
                                                             size_t& nextCursorOut) {
    size_t pos = start;
    size_t lineEnd = size;
    size_t colon = std::string_view::npos;
    bool foundEnd = false;
#if defined(__x86_64__)
    const __m128i colonVec = _mm_set1_epi8(':');
    const __m128i crVec = _mm_set1_epi8('\r');
    while (pos + 16 <= size) {
        const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + pos));
        uint32_t colonMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, colonVec)));
        uint32_t crMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, crVec)));
        if (colon == std::string_view::npos && colonMask != 0) {
            colon = pos + static_cast<size_t>(__builtin_ctz(colonMask));
        }
        while (crMask != 0) {
            size_t index = pos + static_cast<size_t>(__builtin_ctz(crMask));
            if (index + 1 < size && data[index + 1] == '\n') {
                lineEnd = index;
                foundEnd = true;
                break;
            }
            crMask &= crMask - 1;
        }
        if (foundEnd) break;
        pos += 16;
    }
    if (!foundEnd && pos < size && size >= 16) {
        const size_t tailStart = size - 16;
        const __m128i block = _mm_loadu_si128(
            reinterpret_cast<const __m128i*>(data + tailStart));
        uint32_t colonMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, colonVec)));
        uint32_t crMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, crVec)));
        size_t skip = pos > tailStart ? pos - tailStart : 0;
        if (skip >= 16) {
            colonMask = 0;
            crMask = 0;
        } else if (skip > 0) {
            uint32_t keep = ~0u << skip;
            colonMask &= keep;
            crMask &= keep;
        }
        if (colon == std::string_view::npos && colonMask != 0) {
            colon = tailStart + static_cast<size_t>(__builtin_ctz(colonMask));
        }
        while (crMask != 0) {
            size_t index = tailStart + static_cast<size_t>(__builtin_ctz(crMask));
            if (index + 1 < size && data[index + 1] == '\n') {
                lineEnd = index;
                foundEnd = true;
                break;
            }
            crMask &= crMask - 1;
        }
    }
    if (!foundEnd && pos < size && size < 16) {
        for (size_t index = pos; index < size; ++index) {
            char c = data[index];
            if (colon == std::string_view::npos && c == ':') colon = index;
            if (c == '\r' && index + 1 < size && data[index + 1] == '\n') {
                lineEnd = index;
                foundEnd = true;
                break;
            }
        }
    }
#else
    for (size_t index = pos; index < size; ++index) {
        char c = data[index];
        if (colon == std::string_view::npos && c == ':') colon = index;
        if (c == '\r' && index + 1 < size && data[index + 1] == '\n') {
            lineEnd = index;
            foundEnd = true;
            break;
        }
    }
#endif
    if (foundEnd && colon != std::string_view::npos && colon > lineEnd) {
        colon = std::string_view::npos;
    }
    lineEndOut = lineEnd;
    colonOut = colon;
    nextCursorOut = foundEnd ? lineEnd + 2 : size;
}

[[gnu::noinline]] static size_t parseQueryInto(std::string_view queryStr, HTTPRequest& req) {
    size_t queryCount = 0;
    size_t pairStart = 0;
    while (pairStart <= queryStr.size()) {
        size_t amp = findChar(queryStr, '&', pairStart);
        std::string_view pair = amp == std::string_view::npos
            ? queryStr.substr(pairStart)
            : queryStr.substr(pairStart, amp - pairStart);
        if (!pair.empty()) {
            size_t eqPos = findChar(pair, '=');
            std::string key;
            std::string value;
            if (eqPos != std::string_view::npos) {
                key = decodeQueryComponent(pair.substr(0, eqPos));
                value = decodeQueryComponent(pair.substr(eqPos + 1));
            } else {
                key = decodeQueryComponent(pair);
            }
            bool updated = false;
            for (size_t idx = 0; idx < queryCount; ++idx) {
                auto& entry = req.query[idx];
                if (entry.first == key) {
                    entry.second = std::move(value);
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                if (queryCount < req.query.size()) {
                    req.query[queryCount].first = std::move(key);
                    req.query[queryCount].second = std::move(value);
                } else {
                    req.query.emplace_back(std::move(key), std::move(value));
                }
                ++queryCount;
            }
        }
        if (amp == std::string_view::npos) break;
        pairStart = amp + 1;
    }
    return queryCount;
}

HTTPServer::RequestHeadResult HTTPServer::parseRequestHead(
    std::string_view raw, HTTPRequest& req, HTTPRequestHead& head, int& errorStatus,
    ResolvedRoute& routeOut, size_t& bodyStartOut) const {
    head = HTTPRequestHead{};
    const size_t rawSize = raw.size();
    if (rawSize == 0) return RequestHeadResult::Incomplete;
    const char* rawData = raw.data();
    size_t lineEnd = findCRLF(raw);
    if (lineEnd == std::string_view::npos) return RequestHeadResult::Incomplete;
    std::string_view requestLine = raw.substr(0, lineEnd);
    size_t firstSpace = findChar(requestLine, ' ');
    size_t secondSpace = firstSpace == std::string_view::npos
        ? std::string_view::npos : findChar(requestLine, ' ', firstSpace + 1);
    if (firstSpace == std::string_view::npos || secondSpace == std::string_view::npos ||
        firstSpace == 0 || secondSpace == firstSpace + 1 ||
        secondSpace + 1 >= requestLine.size()) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    std::string_view methodView = requestLine.substr(0, firstSpace);
    std::string_view target = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    std::string_view version = requestLine.substr(secondSpace + 1);
    if (!isValidToken(methodView) || methodView.size() > 32) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    if (target.empty() || target.size() > 8192 || (target[0] != '/' && target != "*")) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    bool http11 = version.size() == 8 && std::memcmp(version.data(), "HTTP/1.1", 8) == 0;
    bool http10 = version.size() == 8 && std::memcmp(version.data(), "HTTP/1.0", 8) == 0;
    if (!http11 && !http10) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    head.http11 = http11;
    size_t cursor = lineEnd + 2;

    size_t queryPos = std::string_view::npos;
    if (target.size() <= 16) {
        static constexpr uint64_t kOnes = 0x0101010101010101ULL;
        static constexpr uint64_t kHighBits = 0x8080808080808080ULL;
        static constexpr uint64_t kQuestion = 0x3f3f3f3f3f3f3f3fULL;
        const char* targetData = target.data();
        auto hasQuestion = [&](uint64_t word) {
            uint64_t masked = word ^ kQuestion;
            return (masked - kOnes) & ~masked & kHighBits;
        };
        if (target.size() <= 8) {
            uint64_t word = 0;
            std::memcpy(&word, targetData, 8);
            uint64_t validMask = target.size() == 8
                ? ~0ULL : ((1ULL << (target.size() * 8)) - 1ULL);
            uint64_t hits = hasQuestion(word) & validMask;
            if (hits != 0) queryPos = static_cast<size_t>(__builtin_ctzll(hits) >> 3);
        } else {
            uint64_t first = 0;
            uint64_t last = 0;
            std::memcpy(&first, targetData, 8);
            std::memcpy(&last, targetData + target.size() - 8, 8);
            uint64_t hits = hasQuestion(first);
            if (hits != 0) {
                queryPos = static_cast<size_t>(__builtin_ctzll(hits) >> 3);
            } else {
                hits = hasQuestion(last);
                if (hits != 0) {
                    queryPos = target.size() - 8 + static_cast<size_t>(__builtin_ctzll(hits) >> 3);
                }
            }
        }
    } else {
        queryPos = findChar(target, '?');
    }
    std::string_view pathView = queryPos == std::string_view::npos
        ? target : target.substr(0, queryPos);
    req.params.clear();
    resolveRoute(methodView, pathView, routeOut, &req);
    const bool storeHeaders = (routeOut.requestFieldMask & 8) != 0;

