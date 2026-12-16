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
#include <unordered_map>
#include <functional>
#include <memory>
#include <thread>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <queue>
#include <vector>

namespace nevaarize {

/**
 * HTTP request.
 */
struct HTTPRequest {
    std::string method;
    std::string path;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<std::pair<std::string, std::string>> query;
};

/**
 * HTTP response.
 */
struct HTTPResponse {
    int statusCode = 200;
    std::string statusText = "OK";
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;

    void setJSON(const std::string& json);
    void setText(const std::string& text);
    void setHeader(std::string name, std::string value);
    void setStatus(int code, const std::string& text = "");
    void buildInto(std::string& out, bool keepAlive = false) const;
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
    int64_t readTimeoutMs = 0;
    int64_t writeTimeoutMs = 0;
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
    void registerRoute(const std::string& method, const std::string& path, HTTPHandler handler);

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
    int serverSocket_;
    std::string bindAddress_;
    size_t maxHeaderBytes_;
    size_t maxBodyBytes_;
    size_t maxConnections_;
    size_t keepAliveMaxRequests_;
    int64_t readTimeoutMs_;
    int64_t writeTimeoutMs_;
    size_t workerCount_;
    std::vector<std::thread> workerThreads_;
    std::queue<std::function<void()>> pendingTasks_;
    std::mutex queueMutex_;
    std::condition_variable queueCv_;
    bool queueStopping_ = false;
    std::atomic<bool> running_;
    std::mutex routesMutex_;
    std::unordered_map<std::string, std::unordered_map<std::string, HTTPHandler>> routes_;
    std::thread serverThread_;
    std::atomic<int64_t> activeClients_{0};
    std::atomic<int64_t> acceptedClients_{0};
    std::atomic<int64_t> completedRequests_{0};
    std::atomic<int64_t> rejectedRequests_{0};
    std::atomic<int64_t> parseErrorCount_{0};
    std::atomic<int64_t> handlerErrorCount_{0};
    std::atomic<int64_t> bytesReceived_{0};
    std::atomic<int64_t> bytesSent_{0};
    std::mutex clientsMutex_;
    std::condition_variable clientsCv_;

    void acceptLoop();
    void handleClient(int clientSocket);
    bool parseRequestHead(std::string_view raw, HTTPRequest& req, HTTPRequestHead& head,
                          int& errorStatus) const;
    bool sendResponse(int clientSocket, const std::string& response, int64_t timeoutMs);
    void startWorkers();
    void stopWorkers();
    bool enqueueConnection(int clientSocket);
    void workerLoop();
};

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
