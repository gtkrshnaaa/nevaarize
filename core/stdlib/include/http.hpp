/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * HTTP.hpp - Nevaarize HTTP Server
 *
 * High-performance HTTP server for model serving.
 */

#ifndef NEVAARIZE_HTTP_HPP
#define NEVAARIZE_HTTP_HPP

#include <string>
#include <string_view>
#include <cstring>
#include <utility>
#include <unordered_map>
#include <functional>
#include <memory>
#include <thread>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <queue>
#include <vector>
#include <chrono>

namespace nevaarize {

[[gnu::always_inline]] inline void httpCopyBytes(char* destination, const char* source, size_t length) {
    while (length >= 32) {
        std::memcpy(destination, source, 32);
        destination += 32;
        source += 32;
        length -= 32;
    }
    if (length >= 16) {
        std::memcpy(destination, source, 16);
        std::memcpy(destination + length - 16, source + length - 16, 16);
        return;
    }
    if (length >= 8) {
        std::memcpy(destination, source, 8);
        std::memcpy(destination + length - 8, source + length - 8, 8);
        return;
    }
    if (length >= 4) {
        std::memcpy(destination, source, 4);
        std::memcpy(destination + length - 4, source + length - 4, 4);
        return;
    }
    if (length >= 2) {
        std::memcpy(destination, source, 2);
        std::memcpy(destination + length - 2, source + length - 2, 2);
        return;
    }
    if (length != 0) *destination = *source;
}

class HTTPBody {
public:
    static constexpr size_t INLINE_CAPACITY = 128;

    HTTPBody() = default;
    ~HTTPBody() = default;

    HTTPBody(const HTTPBody& other) {
        assign(other.data(), other.size());
    }

    HTTPBody(HTTPBody&& other) noexcept {
        moveFrom(std::move(other));
    }

    HTTPBody& operator=(const HTTPBody& other) {
        if (this != &other) assign(other.data(), other.size());
        return *this;
    }

    HTTPBody& operator=(HTTPBody&& other) noexcept {
        if (this != &other) moveFrom(std::move(other));
        return *this;
    }

    HTTPBody& operator=(const std::string& value) {
        assign(value.data(), value.size());
        return *this;
    }

    HTTPBody& operator=(std::string&& value) {
        if (value.size() <= INLINE_CAPACITY) {
            heapMode = false;
            inlineSize = value.size();
            if (inlineSize > 0) httpCopyBytes(inlineData, value.data(), inlineSize);
        } else {
            heapMode = true;
            inlineSize = 0;
            heapData = std::move(value);
        }
        return *this;
    }

    HTTPBody& operator=(const char* value) {
        assign(value, std::strlen(value));
        return *this;
    }

    [[gnu::always_inline]] size_t size() const { return heapMode ? heapData.size() : inlineSize; }
    bool empty() const { return size() == 0; }
    [[gnu::always_inline]] const char* data() const { return heapMode ? heapData.data() : inlineData; }
    [[gnu::always_inline]] const char* c_str() const { return data(); }

    [[gnu::always_inline]] void clear() {
        if (heapMode) heapData.clear();
        else inlineSize = 0;
    }

    [[gnu::always_inline]] void reserve(size_t capacity) {
        if (heapMode) {
            heapData.reserve(capacity);
            return;
        }
        if (capacity > INLINE_CAPACITY) {
            heapMode = true;
            heapData.clear();
            heapData.reserve(capacity);
            inlineSize = 0;
        }
    }

    [[gnu::always_inline]] void assign(const char* value, size_t length) {
        if (!heapMode && length <= INLINE_CAPACITY) {
            inlineSize = length;
            if (length > 0) httpCopyBytes(inlineData, value, length);
            return;
        }
        heapMode = true;
        inlineSize = 0;
        heapData.assign(value, length);
    }

    void assign(std::string_view value) {
        assign(value.data(), value.size());
    }

    [[gnu::always_inline]] void push_back(char ch) {
        if (heapMode) {
            heapData.push_back(ch);
            return;
        }
        if (inlineSize < INLINE_CAPACITY) {
            inlineData[inlineSize++] = ch;
            return;
        }
        promote();
        heapData.push_back(ch);
    }

    [[gnu::always_inline]] void append(const char* value, size_t length) {
        if (heapMode) {
            heapData.append(value, length);
            return;
        }
        if (inlineSize + length <= INLINE_CAPACITY) {
            if (length > 0) httpCopyBytes(inlineData + inlineSize, value, length);
            inlineSize += length;
            return;
        }
        promote();
        heapData.append(value, length);
    }

    [[gnu::always_inline]] HTTPBody& operator+=(const char* value) {
        append(value, std::strlen(value));
        return *this;
    }

    [[gnu::always_inline]] HTTPBody& operator+=(const std::string& value) {
        append(value.data(), value.size());
        return *this;
    }

private:
    void promote() {
        std::string next;
        next.reserve(inlineSize);
        next.assign(inlineData, inlineSize);
        heapData = std::move(next);
        heapMode = true;
        inlineSize = 0;
    }

    void moveFrom(HTTPBody&& other) {
        if (other.heapMode) {
            heapMode = true;
            heapData = std::move(other.heapData);
            inlineSize = 0;
        } else {
            heapMode = false;
            inlineSize = other.inlineSize;
            if (inlineSize > 0) httpCopyBytes(inlineData, other.inlineData, inlineSize);
        }
    }

    char inlineData[INLINE_CAPACITY];
    size_t inlineSize = 0;
    bool heapMode = false;
    std::string heapData;
};

/**
 * HTTP request.
 */
struct HTTPRequest {
    std::string method;
    std::string path;
    HTTPBody body;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<std::pair<std::string, std::string>> query;
    std::vector<std::pair<std::string, std::string>> params;
};

struct HTTPHeaderView {
    std::string_view name;
    std::string_view value;
};

class HTTPHeaderList {
public:
    static constexpr size_t INLINE_CAPACITY = 2;
    static constexpr size_t INLINE_NAME_BYTES = 32;
    static constexpr size_t INLINE_VALUE_BYTES = 64;

    void clear();
    size_t size() const { return inlineCount + overflow.size(); }
    [[gnu::always_inline]] bool empty() const { return size() == 0; }
    void set(std::string_view name, std::string_view value);
    [[gnu::always_inline]] void setSingleUnchecked(std::string_view name, std::string_view value) {
        if (inlineCount == 0 && overflow.empty() &&
            name.size() < INLINE_NAME_BYTES && value.size() < INLINE_VALUE_BYTES) {
            InlineEntry& entry = inlineEntries[0];
            entry.nameLength = static_cast<uint16_t>(name.size());
            entry.valueLength = static_cast<uint16_t>(value.size());
            httpCopyBytes(entry.name, name.data(), name.size());
            entry.name[name.size()] = '\0';
            if (!value.empty()) httpCopyBytes(entry.value, value.data(), value.size());
            entry.value[value.size()] = '\0';
            inlineCount = 1;
            return;
        }
        setUnchecked(name, value);
    }
    [[gnu::always_inline]] void setUnchecked(std::string_view name, std::string_view value) {
        for (size_t i = 0; i < inlineCount; ++i) {
            InlineEntry& entry = inlineEntries[i];
            if (entry.nameLength == name.size() &&
                std::memcmp(entry.name, name.data(), name.size()) == 0) {
                if (value.size() < INLINE_VALUE_BYTES) {
                    entry.valueLength = static_cast<uint16_t>(value.size());
                    if (!value.empty()) httpCopyBytes(entry.value, value.data(), value.size());
                    entry.value[value.size()] = '\0';
                    return;
                }
                for (size_t j = i; j + 1 < inlineCount; ++j) inlineEntries[j] = inlineEntries[j + 1];
                --inlineCount;
                overflow.emplace_back(std::string(name), std::string(value));
                return;
            }
        }
        for (auto& entry : overflow) {
            if (entry.first.size() == name.size() &&
                std::memcmp(entry.first.data(), name.data(), name.size()) == 0) {
                entry.second.assign(value.data(), value.size());
                return;
            }
        }
        if (inlineCount < INLINE_CAPACITY &&
            name.size() < INLINE_NAME_BYTES && value.size() < INLINE_VALUE_BYTES) {
            InlineEntry& entry = inlineEntries[inlineCount++];
            entry.nameLength = static_cast<uint16_t>(name.size());
            entry.valueLength = static_cast<uint16_t>(value.size());
            httpCopyBytes(entry.name, name.data(), name.size());
            entry.name[name.size()] = '\0';
            if (!value.empty()) httpCopyBytes(entry.value, value.data(), value.size());
            entry.value[value.size()] = '\0';
            return;
        }
        overflow.emplace_back(std::string(name), std::string(value));
    }
    HTTPHeaderView at(size_t index) const;

private:
    struct InlineEntry {
        uint16_t nameLength;
        uint16_t valueLength;
        char name[INLINE_NAME_BYTES];
        char value[INLINE_VALUE_BYTES];
    };
    InlineEntry inlineEntries[INLINE_CAPACITY];
    size_t inlineCount = 0;
    std::vector<std::pair<std::string, std::string>> overflow;
};

/**
 * HTTP response.
 */
struct HTTPResponse {
    int statusCode = 200;
    std::string statusText;
    HTTPBody body;
    HTTPHeaderList headers;

    [[gnu::always_inline]] void setJSON(const std::string& json) {
        body = json;
        headers.setUnchecked("Content-Type", "application/json");
    }
    [[gnu::always_inline]] void setText(const std::string& text) {
        body = text;
        headers.setUnchecked("Content-Type", "text/plain");
    }
    void setHeader(std::string_view name, std::string_view value);
    void setStatus(int code, std::string_view text = "");
    void buildInto(std::string& out, bool keepAlive = false) const;
    size_t buildIntoRaw(char* out, size_t capacity, bool keepAlive = false) const;
    std::string build(bool keepAlive = false) const;
};

struct HTTPStats {
    int64_t accepted = 0;
    int64_t active = 0;
    int64_t completed = 0;
    int64_t rejected = 0;
    int64_t parseErrors = 0;
    int64_t handlerErrors = 0;
    int64_t bytesIn = 0;
    int64_t bytesOut = 0;
    int64_t maxConnections = 0;
    int64_t maxHeaderBytes = 0;
    int64_t maxBodyBytes = 0;
    int64_t maxResponseBytes = 0;
    int64_t activeBodyBytes = 0;
    int64_t activeBodyBudget = 0;
    int64_t workers = 0;
    int64_t readTimeoutMs = 0;
    int64_t writeTimeoutMs = 0;
    int64_t memoryBudgetBytes = 0;
    int64_t bufferMaxBytes = 0;
    int64_t bufferMaxTotalBytes = 0;
    int64_t asyncQueueLimit = 0;
    int64_t maxHandles = 0;
    int64_t smartLimits = 0;
    int64_t budgetSource = 0;
    int64_t staleBudget = 0;
    double memoryPressure10 = 0.0;
    double cpuPressure10 = 0.0;
};

struct HTTPRequestHead {
    bool chunked = false;
    size_t contentLength = 0;
    bool http11 = true;
    bool connectionClose = false;
    bool connectionKeepAlive = false;
    bool keepAlive = false;
};

/**
 * HTTP request handler.
 */
using HTTPHandler = std::function<HTTPResponse(const HTTPRequest&)>;

/**
 * Simple HTTP server.
 */
class HTTPServer {
public:
    HTTPServer(int port = 8080);
    explicit HTTPServer(const std::string& unixPath);
    ~HTTPServer();

    /**
     * Register a GET handler.
     */
    void get(const std::string& path, HTTPHandler handler);

    /**
     * Register a POST handler.
     */
    void post(const std::string& path, HTTPHandler handler);

    /**
     * Register a handler for an arbitrary HTTP method (GET, POST, etc.).
     */
    void registerRoute(const std::string& method, const std::string& path,
                       HTTPHandler handler, uint8_t requestFieldMask = 0x3F);
    void registerStaticRoute(const std::string& method, const std::string& path,
                             const std::string& body);
    void use(HTTPHandler middleware);
    bool isUnixServer() const { return !unixPath_.empty(); }
    const std::string& unixPath() const { return unixPath_; }

    /**
     * Bind socket and enter listening state. Throws std::runtime_error on failure.
     */
    bool bindAndListen();

    /**
     * Start the server (blocking).
     */
    void run();

    /**
     * Bind synchronously then serve requests on a managed background thread.
     */
    bool startAsync();

    /**
     * Stop the server cleanly and wait for its listener thread.
     */
    void stop();

    /**
     * Update listen port (only when stopped).
     */
    void setPort(int port) { port_ = port; }

    /**
     * Return bound listen port (resolves ephemeral port 0 after bind).
     */
    int port() const { return port_; }

    /**
     * Check if server is running.
     */
    bool isRunning() const { return running_.load(); }

    /**
     * Return a snapshot of runtime server counters and configured limits.
     */
    HTTPStats stats() const;

private:
    int port_;
    std::atomic<int> serverSocket_;
    std::string bindAddress_;
    std::string unixPath_;
    size_t maxHeaderBytes_;
    size_t keepAliveMaxRequests_;
    int64_t readTimeoutMs_;
    int64_t writeTimeoutMs_;
    struct ClientConnection {
        int fd = -1;
        std::string rawRequest;
        size_t requestsServed = 0;
    };

    size_t workerCount_;
    uint64_t instanceId_ = 0;
    std::atomic<uint64_t> routeVersion_{0};
    struct WorkerCounters {
        alignas(64) std::atomic<int64_t> completed{0};
        std::atomic<int64_t> bytesIn{0};
        std::atomic<int64_t> bytesOut{0};
    };
    inline static thread_local WorkerCounters* activeWorkerCounters_ = nullptr;
    std::vector<std::thread> workerThreads_;
    alignas(64) std::queue<std::shared_ptr<ClientConnection>> pendingTasks_;
    alignas(64) std::atomic_flag queueSpin_ = ATOMIC_FLAG_INIT;
    std::atomic<int> queuedCount_{0};
    std::atomic<int> waitingWorkers_{0};
    std::atomic<bool> queueStopping_{false};
    std::mutex waitMutex_;
    std::condition_variable waitCv_;
    int wakePipeRead_ = -1;
    int wakePipeWrite_ = -1;
    std::mutex idleMutex_;
    std::vector<std::shared_ptr<ClientConnection>> idleSlots_;
    size_t idleSlotCount_ = 0;
    std::atomic<int> epollFd_{-1};
    std::atomic<bool> running_;
    struct RouteEntry {
        HTTPHandler handler;
        uint8_t requestFieldMask = 0x3F;
        bool isStatic = false;
        std::string staticKeepAliveResponse;
        std::string staticCloseResponse;
    };
    struct ResolvedRoute {
        const HTTPHandler* handler = nullptr;
        const std::string* staticKeepAliveResponse = nullptr;
        const std::string* staticCloseResponse = nullptr;
        uint8_t requestFieldMask = 0;
    };
    mutable std::mutex routesMutex_;
    std::unordered_map<std::string, std::unordered_map<std::string, RouteEntry>> routes_;
    std::shared_ptr<std::vector<HTTPHandler>> middlewares_ = std::make_shared<std::vector<HTTPHandler>>();
    std::thread serverThread_;
    alignas(64) std::atomic<int64_t> activeClients_{0};
    alignas(64) std::atomic<int64_t> activeBodyBytes_{0};
    std::atomic<int64_t> acceptedClients_{0};
    alignas(64) std::atomic<int64_t> rejectedRequests_{0};
    std::atomic<int64_t> parseErrorCount_{0};
    std::atomic<int64_t> handlerErrorCount_{0};
    alignas(64) std::atomic<int64_t> fallbackCompletedRequests_{0};
    alignas(64) std::atomic<int64_t> fallbackBytesIn_{0};
    alignas(64) std::atomic<int64_t> fallbackBytesOut_{0};
    std::vector<std::unique_ptr<WorkerCounters>> workerCounters_;
    std::mutex clientsMutex_;
    std::condition_variable clientsCv_;

    void acceptLoop();
    int handleClientRequest(ClientConnection& conn);
    void resolveRoute(std::string_view method, std::string_view path, ResolvedRoute& route,
                      HTTPRequest* requestOut = nullptr) const;
    void closeConnection(ClientConnection& conn);
    enum class RequestHeadResult { Incomplete, Complete, Error };
    RequestHeadResult parseRequestHead(std::string_view raw, HTTPRequest& req, HTTPRequestHead& head,
                                       int& errorStatus, ResolvedRoute& routeOut,
                                       size_t& bodyStartOut) const;
    bool sendResponse(int clientSocket, const std::string& response, int64_t timeoutMs);
    bool sendResponseRaw(int clientSocket, const char* response, size_t length, int64_t timeoutMs);
    void startWorkers();
    void stopWorkers();
    bool enqueueConnection(std::shared_ptr<ClientConnection> conn);
    bool requeueAndTake(std::shared_ptr<ClientConnection>& finished,
                        std::shared_ptr<ClientConnection>& next);
    bool scheduleIdle(std::shared_ptr<ClientConnection> conn);
    void wakePoller();
    void workerLoop(size_t workerIndex);
};

/**
 * Thread-local chunked streaming scope bound to the currently handled request.
 */
class HTTPStreamScope {
public:
    HTTPStreamScope(int clientFd, int64_t timeoutMs);
    ~HTTPStreamScope();
    HTTPStreamScope(const HTTPStreamScope&) = delete;
    HTTPStreamScope& operator=(const HTTPStreamScope&) = delete;

    bool started() const { return started_; }
    bool ended() const { return ended_; }
    uint64_t handle() const { return handle_; }
    int64_t start(int status, const std::vector<std::pair<std::string, std::string>>& headers);
    int64_t writeChunk(const std::string& data);
    int64_t writeEvent(const std::string& event, const std::string& data, const std::string& id);
    int64_t endStream();

private:
    int fd_ = -1;
    int64_t timeoutMs_ = 5000;
    std::chrono::steady_clock::time_point deadline_{};
    uint64_t handle_ = 0;
    bool started_ = false;
    bool ended_ = false;
    bool failed_ = false;
    size_t bytesOut_ = 0;
    HTTPStreamScope* previous_ = nullptr;

    bool writeAll(const char* data, size_t length);
};

int64_t httpStreamStart(int status, const std::vector<std::pair<std::string, std::string>>& headers);
int64_t httpStreamWrite(int64_t handle, const std::string& data);
int64_t httpStreamEvent(int64_t handle, const std::string& event,
                        const std::string& data, const std::string& id);
int64_t httpStreamEnd(int64_t handle);
bool httpMatchRoutePattern(const std::string& pattern, const std::string& path,
                           std::vector<std::pair<std::string, std::string>>& params);
std::unordered_map<std::string, std::string> httpCookieParse(const std::string& header);
std::string httpCookieSerialize(const std::string& name, const std::string& value,
                                const std::unordered_map<std::string, std::string>& attributes);
struct HTTPMultipartPart {
    std::string name;
    std::string filename;
    std::string contentType;
    std::string data;
};
std::vector<HTTPMultipartPart> httpParseMultipart(const std::string& body,
                                                  const std::string& contentType);

/**
 * JSON utilities.
 */
namespace JSON {
    /**
     * Parse JSON string to map.
     */
    std::unordered_map<std::string, std::string> parse(const std::string& json);

    /**
     * Stringify map to JSON.
     */
    std::string stringify(const std::unordered_map<std::string, std::string>& obj);

    /**
     * Build JSON object string.
     */
    std::string object(std::initializer_list<std::pair<std::string, std::string>> pairs);
}

} // namespace nevaarize

#endif // NEVAARIZE_HTTP_HPP
