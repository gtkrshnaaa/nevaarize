/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * HTTP.cpp - Hardened HTTP/1.1 server implementation.
 */

#include "http.hpp"
#include "resolver.hpp"
#include "runtime_policy.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <arpa/inet.h>
#endif

namespace nevaarize {

namespace {

int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int pollTimeoutMs(int64_t deadlineMs, int64_t timeoutMs) {
    if (timeoutMs <= 0) return -1;
    int64_t remaining = deadlineMs - steadyNowMs();
    if (remaining <= 0) return 0;
    if (remaining > std::numeric_limits<int>::max()) return std::numeric_limits<int>::max();
    return static_cast<int>(remaining);
}

constexpr char asciiLowerChar(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

constexpr char asciiUpperChar(char ch) {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

constexpr bool isTokenChar(unsigned char ch) {
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
        return true;
    }
    switch (ch) {
        case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
        case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~':
            return true;
        default:
            return false;
    }
}

bool isValidToken(std::string_view value) {
    if (value.empty()) return false;
    for (unsigned char ch : value) {
        if (!isTokenChar(ch)) return false;
    }
    return true;
}

bool hasInvalidHeaderValue(std::string_view value) {
    for (unsigned char ch : value) {
        if (ch == '\r' || ch == '\n' || ch == 0) return true;
        if (ch < 0x20 && ch != '\t') return true;
        if (ch == 0x7F) return true;
    }
    return false;
}

template <size_t N>
bool equalsLowerAscii(std::string_view value, const char (&lowerLiteral)[N]) {
    if (value.size() != N - 1) return false;
    for (size_t i = 0; i < N - 1; ++i) {
        if (asciiLowerChar(value[i]) != lowerLiteral[i]) return false;
    }
    return true;
}

template <size_t N>
bool containsLowerAsciiToken(std::string_view value, const char (&lowerToken)[N]) {
    constexpr size_t tokenLength = N - 1;
    if (value.size() < tokenLength) return false;
    if (tokenLength == 0) return true;
    for (size_t start = 0; start + tokenLength <= value.size(); ++start) {
        bool match = true;
        for (size_t i = 0; i < tokenLength; ++i) {
            if (asciiLowerChar(value[start + i]) != lowerToken[i]) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

std::string_view trimOwsView(std::string_view value) {
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && (value[begin] == ' ' || value[begin] == '\t')) ++begin;
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t')) --end;
    return value.substr(begin, end - begin);
}

bool parseSizeValue(std::string_view text, size_t& out) {
    if (text.empty()) return false;
    size_t value = 0;
    for (unsigned char ch : text) {
        if (ch < '0' || ch > '9') return false;
        size_t digit = static_cast<size_t>(ch - '0');
        if (value > (std::numeric_limits<size_t>::max() - digit) / 10) return false;
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

int hexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::string decodeQueryComponent(std::string_view input) {
    std::string output;
    output.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        char ch = input[i];
        if (ch == '+') {
            output.push_back(' ');
        } else if (ch == '%' && i + 2 < input.size()) {
            int hi = hexDigit(input[i + 1]);
            int lo = hexDigit(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                output.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                output.push_back(ch);
            }
        } else {
            output.push_back(ch);
        }
    }
    return output;
}

std::string jsonEscape(const std::string& input) {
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

const char* defaultStatusText(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 202: return "Accepted";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 415: return "Unsupported Media Type";
        case 422: return "Unprocessable Entity";
        case 429: return "Too Many Requests";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        default: return "Unknown";
    }
}

size_t sendAllWithTimeout(int fd, const char* data, size_t length, int64_t timeoutMs) {
    (void)timeoutMs;
    if (!data || length == 0) return 0;
    size_t sent = 0;
    while (sent < length) {
        ssize_t n = ::send(fd, data + sent, length - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    return sent;
}

enum class ChunkDecodeResult {
    Complete,
    Incomplete,
    Invalid,
    TooLarge
};

ChunkDecodeResult decodeChunkedBody(const std::string& raw, std::string& decoded,
                                   size_t bodyLimit, size_t& consumed) {
    decoded.clear();
    consumed = 0;
    size_t pos = 0;
    while (true) {
        size_t lineEnd = raw.find("\r\n", pos);
        if (lineEnd == std::string::npos) return ChunkDecodeResult::Incomplete;
        std::string_view sizeView(raw.data() + pos, lineEnd - pos);
        auto semi = sizeView.find(';');
        if (semi != std::string_view::npos) sizeView = sizeView.substr(0, semi);
        if (sizeView.empty()) return ChunkDecodeResult::Invalid;
        size_t chunkSize = 0;
        for (char c : sizeView) {
            if (c == ' ' || c == '\t') continue;
            int digit = hexDigit(c);
            if (digit < 0) return ChunkDecodeResult::Invalid;
            if (chunkSize > (std::numeric_limits<size_t>::max() - static_cast<size_t>(digit)) / 16) {
                return ChunkDecodeResult::Invalid;
            }
            chunkSize = chunkSize * 16 + static_cast<size_t>(digit);
        }
        if (chunkSize == 0) {
            size_t dataStart = lineEnd + 2;
            if (raw.size() < dataStart + 2) return ChunkDecodeResult::Incomplete;
            if (raw.compare(dataStart, 2, "\r\n") == 0) {
                consumed = dataStart + 2;
                return ChunkDecodeResult::Complete;
            }
            size_t end = raw.find("\r\n\r\n", dataStart);
            if (end == std::string::npos) {
                if (bodyLimit != 0 && raw.size() > dataStart + 64 * 1024) return ChunkDecodeResult::TooLarge;
                return ChunkDecodeResult::Incomplete;
            }
            consumed = end + 4;
            return ChunkDecodeResult::Complete;
        }
        if (bodyLimit != 0 && chunkSize > bodyLimit - std::min(bodyLimit, decoded.size())) {
            return ChunkDecodeResult::TooLarge;
        }
        size_t dataStart = lineEnd + 2;
        if (chunkSize > std::numeric_limits<size_t>::max() - dataStart - 2) {
            return ChunkDecodeResult::Invalid;
        }
        if (raw.size() < dataStart + chunkSize + 2) return ChunkDecodeResult::Incomplete;
        if (raw.compare(dataStart + chunkSize, 2, "\r\n") != 0) return ChunkDecodeResult::Invalid;
        decoded.append(raw, dataStart, chunkSize);
        pos = dataStart + chunkSize + 2;
    }
}

} // namespace

void HTTPResponse::setHeader(std::string name, std::string value) {
    if (!isValidToken(name) || hasInvalidHeaderValue(value)) return;
    for (auto& [existingName, existingValue] : headers) {
        if (existingName == name) {
            existingValue = std::move(value);
            return;
        }
    }
    headers.emplace_back(std::move(name), std::move(value));
}

void HTTPResponse::setJSON(const std::string& json) {
    body = json;
    setHeader("Content-Type", "application/json");
}

void HTTPResponse::setText(const std::string& text) {
    body = text;
    setHeader("Content-Type", "text/plain");
}

void HTTPResponse::setStatus(int code, std::string_view text) {
    statusCode = (code >= 100 && code <= 599) ? code : 500;
    if (!text.empty()) {
        std::string cleaned;
        cleaned.reserve(text.size());
        for (char ch : text) {
            if (ch != '\r' && ch != '\n' && ch != 0) cleaned.push_back(ch);
        }
        if (!cleaned.empty()) {
            statusText = std::move(cleaned);
            return;
        }
    }
    statusText = defaultStatusText(statusCode);
}

void HTTPResponse::buildInto(std::string& out, bool keepAlive) const {
    int code = (statusCode >= 100 && statusCode <= 599) ? statusCode : 500;
    std::string reason = statusText.empty() ? std::string(defaultStatusText(code)) : statusText;
    for (char ch : reason) {
        if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7F) {
            reason = defaultStatusText(code);
            break;
        }
    }
    out.clear();
    out.reserve(body.size() + headers.size() * 48 + 128);
    out += "HTTP/1.1 ";
    out += std::to_string(code);
    out.push_back(' ');
    out += reason;
    out += "\r\n";
    for (const auto& [key, value] : headers) {
        if (!isValidToken(key) || hasInvalidHeaderValue(value)) continue;
        if (equalsLowerAscii(key, "content-length") || equalsLowerAscii(key, "connection") ||
            equalsLowerAscii(key, "transfer-encoding")) {
            continue;
        }
        out += key;
        out += ": ";
        out += value;
        out += "\r\n";
    }
    out += "Content-Length: ";
    out += std::to_string(body.size());
    out += "\r\n";
    out += keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    out += "\r\n";
    out += body;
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
    if (configured != 0) return std::min<size_t>(256, configured);
    unsigned int hardware = std::thread::hardware_concurrency();
    if (hardware == 0) hardware = 4;
    return std::min<size_t>(64, std::max<size_t>(8, static_cast<size_t>(hardware) * 2));
}

} // namespace

HTTPServer::HTTPServer(int port)
    : port_(port)
    , serverSocket_(-1)
    , bindAddress_(nevaarize::httpBindAddress())
    , maxHeaderBytes_(nevaarize::httpMaxHeaderBytesLimit())
    , maxBodyBytes_(nevaarize::httpMaxBodyBytesLimit())
    , maxConnections_(nevaarize::httpMaxConnectionsLimit())
    , keepAliveMaxRequests_(nevaarize::httpKeepAliveMaxRequestsLimit())
    , readTimeoutMs_(nevaarize::httpReadTimeoutMs())
    , writeTimeoutMs_(nevaarize::httpWriteTimeoutMs())
    , workerCount_(resolveHTTPWorkerCount())
    , running_(false) {}

HTTPServer::~HTTPServer() {
    stop();
}

HTTPStats HTTPServer::stats() const {
    HTTPStats snapshot;
    snapshot.accepted = acceptedClients_.load();
    snapshot.active = activeClients_.load();
    snapshot.completed = completedRequests_.load();
    snapshot.rejected = rejectedRequests_.load();
    snapshot.parseErrors = parseErrorCount_.load();
    snapshot.handlerErrors = handlerErrorCount_.load();
    snapshot.bytesIn = bytesReceived_.load();
    snapshot.bytesOut = bytesSent_.load();
    snapshot.maxConnections = static_cast<int64_t>(maxConnections_);
    snapshot.maxHeaderBytes = static_cast<int64_t>(maxHeaderBytes_);
    snapshot.maxBodyBytes = static_cast<int64_t>(maxBodyBytes_);
    snapshot.readTimeoutMs = readTimeoutMs_;
    snapshot.writeTimeoutMs = writeTimeoutMs_;
    return snapshot;
}

void HTTPServer::get(const std::string& path, HTTPHandler handler) {
    registerRoute("GET", path, std::move(handler));
}

void HTTPServer::post(const std::string& path, HTTPHandler handler) {
    registerRoute("POST", path, std::move(handler));
}

void HTTPServer::registerRoute(const std::string& method, const std::string& path, HTTPHandler handler) {
    std::string upperMethod = method.empty() ? "GET" : method;
    for (char& ch : upperMethod) ch = asciiUpperChar(ch);
    std::string normalizedPath = path.empty() ? "/" : path;
    std::lock_guard<std::mutex> lock(routesMutex_);
    routes_[upperMethod][normalizedPath] = std::move(handler);
}

bool HTTPServer::parseRequestHead(std::string_view raw, HTTPRequest& req,
                                    HTTPRequestHead& head, int& errorStatus) const {
    head = HTTPRequestHead{};
    size_t lineEnd = raw.find("\r\n");
    std::string_view requestLine = lineEnd == std::string_view::npos
        ? raw : raw.substr(0, lineEnd);
    size_t firstSpace = requestLine.find(' ');
    size_t secondSpace = firstSpace == std::string_view::npos
        ? std::string_view::npos : requestLine.find(' ', firstSpace + 1);
    if (firstSpace == std::string_view::npos || secondSpace == std::string_view::npos ||
        firstSpace == 0 || secondSpace == firstSpace + 1 ||
        secondSpace + 1 >= requestLine.size() ||
        requestLine.find(' ', secondSpace + 1) != std::string_view::npos) {
        errorStatus = 400;
        return false;
    }
    std::string_view methodView = requestLine.substr(0, firstSpace);
    std::string_view target = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    std::string_view version = requestLine.substr(secondSpace + 1);
    if (!isValidToken(methodView) || methodView.size() > 32) {
        errorStatus = 400;
        return false;
    }
    if (target.empty() || target.size() > 8192 || (target[0] != '/' && target != "*")) {
        errorStatus = 400;
        return false;
    }
    if (version != "HTTP/1.1" && version != "HTTP/1.0") {
        errorStatus = 400;
        return false;
    }
    head.http11 = (version == "HTTP/1.1");
    req.method.assign(methodView);

    size_t queryPos = target.find('?');
    size_t queryCount = 0;
    if (queryPos != std::string_view::npos) {
        req.path.assign(target.substr(0, queryPos));
        std::string_view queryStr = target.substr(queryPos + 1);
        size_t pairStart = 0;
        while (pairStart <= queryStr.size()) {
            size_t amp = queryStr.find('&', pairStart);
            std::string_view pair = amp == std::string_view::npos
                ? queryStr.substr(pairStart)
                : queryStr.substr(pairStart, amp - pairStart);
            if (!pair.empty()) {
                size_t eqPos = pair.find('=');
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
    } else {
        req.path.assign(target);
    }
    req.query.resize(queryCount);

    bool haveContentLength = false;
    bool haveTransferEncoding = false;
    bool chunked = false;
    bool haveHost = false;
    size_t contentLength = 0;
    size_t headerCount = 0;
    size_t cursor = lineEnd == std::string_view::npos ? raw.size() : lineEnd + 2;
    while (cursor < raw.size()) {
        size_t nextEnd = raw.find("\r\n", cursor);
        std::string_view line = nextEnd == std::string_view::npos
            ? raw.substr(cursor)
            : raw.substr(cursor, nextEnd - cursor);
        cursor = nextEnd == std::string_view::npos ? raw.size() : nextEnd + 2;
        if (line.empty()) break;
        size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            errorStatus = 400;
            return false;
        }
        std::string_view name = line.substr(0, colon);
        if (!isValidToken(name)) {
            errorStatus = 400;
            return false;
        }
        std::string_view value = trimOwsView(line.substr(colon + 1));
        if (hasInvalidHeaderValue(value)) {
            errorStatus = 400;
            return false;
        }
        if (equalsLowerAscii(name, "host")) {
            if (haveHost) {
                errorStatus = 400;
                return false;
            }
            haveHost = true;
        } else if (equalsLowerAscii(name, "content-length")) {
            size_t parsed = 0;
            if (!parseSizeValue(value, parsed)) {
                errorStatus = 400;
                return false;
            }
            if (haveContentLength && parsed != contentLength) {
                errorStatus = 400;
                return false;
            }
            haveContentLength = true;
            contentLength = parsed;
        } else if (equalsLowerAscii(name, "transfer-encoding")) {
            haveTransferEncoding = true;
            if (!equalsLowerAscii(value, "chunked")) {
                errorStatus = 400;
                return false;
            }
            chunked = true;
        } else if (equalsLowerAscii(name, "connection")) {
            if (containsLowerAsciiToken(value, "close")) head.connectionClose = true;
            if (containsLowerAsciiToken(value, "keep-alive")) head.connectionKeepAlive = true;
        }
        std::string key(name);
        for (char& ch : key) ch = asciiLowerChar(ch);
        bool updated = false;
        for (size_t idx = 0; idx < headerCount; ++idx) {
            auto& entry = req.headers[idx];
            if (entry.first == key) {
                entry.second.assign(value.data(), value.size());
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (headerCount < req.headers.size()) {
                req.headers[headerCount].first = std::move(key);
                req.headers[headerCount].second.assign(value.data(), value.size());
            } else {
                req.headers.emplace_back(std::move(key), std::string(value));
            }
            ++headerCount;
        }
    }
    req.headers.resize(headerCount);
    if (haveTransferEncoding && haveContentLength) {
        errorStatus = 400;
        return false;
    }
    head.chunked = haveTransferEncoding && chunked;
    head.contentLength = contentLength;
    head.keepAlive = head.http11 ? !head.connectionClose : head.connectionKeepAlive;
    return true;
}

bool HTTPServer::sendResponse(int clientSocket, const std::string& response, int64_t timeoutMs) {
    size_t sent = sendAllWithTimeout(clientSocket, response.data(), response.size(), timeoutMs);
    if (sent > 0) bytesSent_.fetch_add(static_cast<int64_t>(sent));
    return sent == response.size();
}

void HTTPServer::startWorkers() {
    if (!workerThreads_.empty()) return;
    queueStopping_ = false;
    workerThreads_.reserve(workerCount_);
    for (size_t i = 0; i < workerCount_; ++i) {
        workerThreads_.emplace_back([this]() { workerLoop(); });
    }
}

void HTTPServer::stopWorkers() {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        queueStopping_ = true;
    }
    queueCv_.notify_all();
    for (auto& worker : workerThreads_) {
        if (worker.joinable()) worker.join();
    }
    workerThreads_.clear();
}

void HTTPServer::workerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, [this]() {
                return queueStopping_ || !pendingTasks_.empty();
            });
            if (queueStopping_ && pendingTasks_.empty()) return;
            task = std::move(pendingTasks_.front());
            pendingTasks_.pop();
        }
        task();
    }
}

bool HTTPServer::enqueueConnection(int clientSocket) {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (queueStopping_) return false;
        pendingTasks_.emplace([this, clientSocket]() {
            try {
                handleClient(clientSocket);
            } catch (...) {
            }
            activeClients_.fetch_sub(1);
            clientsCv_.notify_all();
        });
    }
    queueCv_.notify_one();
    return true;
}

void HTTPServer::handleClient(int clientSocket) {
#ifdef __linux__
    struct SocketGuard {
        int fd;
        ~SocketGuard() {
            if (fd >= 0) ::close(fd);
        }
    } socketGuard{clientSocket};

    auto sendSimple = [&](int status, const char* statusText, const std::string& body) -> bool {
        HTTPResponse res;
        res.setStatus(status, statusText);
        res.setText(body);
        return sendResponse(clientSocket, res.build(false), writeTimeoutMs_);
    };

    char buffer[8192];
    std::string rawRequest;
    thread_local std::string responseBuffer;
    HTTPRequest req;
    HTTPRequestHead head;
    size_t requestsServed = 0;

    while (running_.load()) {
        req.method.clear();
        req.path.clear();
        req.body.clear();
        size_t headerEnd = std::string::npos;
        bool headersParsed = false;
        bool invalidRequest = false;
        bool timedOut = false;
        int errorStatus = 0;
        size_t contentLength = 0;
        bool chunked = false;
        size_t chunkConsumed = 0;
        const bool firstRequest = (requestsServed == 0);
        const int64_t requestDeadline = readTimeoutMs_ > 0 ? steadyNowMs() + readTimeoutMs_ : 0;

        while (true) {
            if (!headersParsed) {
                headerEnd = rawRequest.find("\r\n\r\n");
                if (headerEnd == std::string::npos && maxHeaderBytes_ != 0 &&
                    rawRequest.size() > maxHeaderBytes_) {
                    invalidRequest = true;
                    errorStatus = 431;
                    break;
                }
                if (headerEnd != std::string::npos) {
                    if (maxHeaderBytes_ != 0 && headerEnd + 4 > maxHeaderBytes_) {
                        invalidRequest = true;
                        errorStatus = 431;
                        break;
                    }
                    if (!parseRequestHead(std::string_view(rawRequest.data(), headerEnd),
                                          req, head, errorStatus)) {
                        invalidRequest = true;
                        break;
                    }
                    if (maxBodyBytes_ != 0 && head.contentLength > maxBodyBytes_) {
                        invalidRequest = true;
                        errorStatus = 413;
                        break;
                    }
                    headersParsed = true;
                    chunked = head.chunked;
                    contentLength = head.contentLength;
                }
            }
            bool complete = false;
            if (headersParsed) {
                if (chunked) {
                    std::string bodyRaw = rawRequest.substr(headerEnd + 4);
                    auto result = decodeChunkedBody(bodyRaw, req.body, maxBodyBytes_, chunkConsumed);
                    if (result == ChunkDecodeResult::Invalid) {
                        invalidRequest = true;
                        errorStatus = 400;
                        break;
                    }
                    if (result == ChunkDecodeResult::TooLarge) {
                        invalidRequest = true;
                        errorStatus = 413;
                        break;
                    }
                    if (result == ChunkDecodeResult::Complete) complete = true;
                    if (maxBodyBytes_ != 0 &&
                        rawRequest.size() > headerEnd + 4 + maxBodyBytes_ + 64 * 1024) {
                        invalidRequest = true;
                        errorStatus = 413;
                        break;
                    }
                } else {
                    size_t bodyStart = headerEnd + 4;
                    if (rawRequest.size() >= bodyStart + contentLength) {
                        req.body.assign(rawRequest.data() + bodyStart, contentLength);
                        complete = true;
                    }
                }
            }
            if (complete) break;

            if (!rawRequest.empty() && readTimeoutMs_ > 0) {
                int timeoutForPoll = pollTimeoutMs(requestDeadline, readTimeoutMs_);
                if (timeoutForPoll == 0) {
                    timedOut = true;
                    break;
                }
                pollfd pfd{};
                pfd.fd = clientSocket;
                pfd.events = POLLIN;
                int ready = ::poll(&pfd, 1, timeoutForPoll);
                if (ready < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                if (ready == 0) {
                    timedOut = true;
                    break;
                }
            }
            ssize_t bytesRead = ::recv(clientSocket, buffer, sizeof(buffer), 0);
            if (bytesRead > 0) {
                rawRequest.append(buffer, static_cast<size_t>(bytesRead));
                bytesReceived_.fetch_add(static_cast<int64_t>(bytesRead));
                continue;
            }
            if (bytesRead == 0) break;
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                timedOut = true;
                break;
            }
            break;
        }

        if (invalidRequest) {
            parseErrorCount_.fetch_add(1);
            rejectedRequests_.fetch_add(1);
            const char* statusText = errorStatus == 413 ? "Payload Too Large" :
                                     errorStatus == 431 ? "Request Header Fields Too Large" : "Bad Request";
            sendSimple(errorStatus, statusText, "request rejected");
            return;
        }
        if (timedOut) {
            if (firstRequest) {
                parseErrorCount_.fetch_add(1);
                rejectedRequests_.fetch_add(1);
                sendSimple(408, "Request Timeout", "request timeout");
            }
            return;
        }
        if (headerEnd == std::string::npos || rawRequest.empty() || !headersParsed) {
            return;
        }

        size_t bodyStart = headerEnd + 4;
        size_t consumed = bodyStart + (chunked ? chunkConsumed : contentLength);
        if (consumed > rawRequest.size()) consumed = rawRequest.size();
        bool keepAlive = keepAliveMaxRequests_ != 0 && head.keepAlive && running_.load() &&
                         requestsServed + 1 < keepAliveMaxRequests_;

        HTTPResponse res;
        HTTPHandler handler;
        {
            std::lock_guard<std::mutex> lock(routesMutex_);
            auto methodIt = routes_.find(req.method);
            if (methodIt != routes_.end()) {
                auto pathIt = methodIt->second.find(req.path);
                if (pathIt != methodIt->second.end()) handler = pathIt->second;
            }
        }

        if (handler) {
            try {
                res = handler(req);
            } catch (const std::exception& e) {
                handlerErrorCount_.fetch_add(1);
                res.setStatus(500);
                res.setJSON("{\"error\":\"" + jsonEscape(e.what() ? e.what() : "Internal Server Error") + "\"}");
            } catch (...) {
                handlerErrorCount_.fetch_add(1);
                res.setStatus(500);
                res.setJSON("{\"error\":\"Internal Server Error\"}");
            }
        } else {
            res.setStatus(404);
            res.setJSON("{\"error\":\"Not Found\"}");
        }

        res.buildInto(responseBuffer, keepAlive);
        if (!sendResponse(clientSocket, responseBuffer, writeTimeoutMs_)) {
            return;
        }
        completedRequests_.fetch_add(1);
        requestsServed++;
        if (!keepAlive) return;
        if (consumed < rawRequest.size()) rawRequest.erase(0, consumed);
        else rawRequest.clear();
    }
#endif
}

bool HTTPServer::bindAndListen() {
#ifdef __linux__
    if (port_ < 0 || port_ > 65535) {
        throw std::runtime_error("Invalid HTTP server port: " + std::to_string(port_));
    }
    if (serverSocket_ >= 0) return true;

    std::vector<nevaarize::stdlib::ResolvedEndpoint> endpoints =
        nevaarize::stdlib::resolveHostAddresses(bindAddress_, port_, true);
    if (endpoints.empty()) {
        throw std::runtime_error("Failed to resolve HTTP bind address: " + bindAddress_);
    }
    int boundSocket = -1;
    for (const auto& endpoint : endpoints) {
        int fd = ::socket(endpoint.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        int opt = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        const sockaddr* address = reinterpret_cast<const sockaddr*>(&endpoint.address);
        if (::bind(fd, address, endpoint.length) != 0) {
            ::close(fd);
            continue;
        }
        if (port_ == 0) {
            sockaddr_storage boundAddr{};
            socklen_t boundLen = sizeof(boundAddr);
            if (::getsockname(fd, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen) == 0) {
                if (boundAddr.ss_family == AF_INET) {
                    port_ = static_cast<int>(ntohs(reinterpret_cast<sockaddr_in*>(&boundAddr)->sin_port));
                } else if (boundAddr.ss_family == AF_INET6) {
                    port_ = static_cast<int>(ntohs(reinterpret_cast<sockaddr_in6*>(&boundAddr)->sin6_port));
                }
            }
        }
        if (::listen(fd, 128) < 0) {
            ::close(fd);
            continue;
        }
        boundSocket = fd;
        break;
    }
    if (boundSocket < 0) {
        throw std::runtime_error("Failed to bind HTTP server to " + bindAddress_ + ":" + std::to_string(port_));
    }
    serverSocket_ = boundSocket;
    startWorkers();
    running_.store(true);
    return true;
#else
    throw std::runtime_error("HTTP server only supported on Linux");
#endif
}

void HTTPServer::acceptLoop() {
#ifdef __linux__
    while (running_.load()) {
        int sock = serverSocket_;
        if (sock < 0) break;
        struct pollfd pfd{};
        pfd.fd = sock;
        pfd.events = POLLIN;
        int ready = ::poll(&pfd, 1, 50);
        if (ready <= 0) continue;
        if (!running_.load()) break;

        sockaddr_storage clientAddr{};
        socklen_t clientLen = sizeof(clientAddr);
        int clientSocket = ::accept4(sock, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen,
                                     SOCK_CLOEXEC);
        if (clientSocket < 0) continue;
        int nodelay = 1;
        ::setsockopt(clientSocket, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        if (readTimeoutMs_ > 0) {
            timeval tv{};
            tv.tv_sec = static_cast<time_t>(readTimeoutMs_ / 1000);
            tv.tv_usec = static_cast<suseconds_t>((readTimeoutMs_ % 1000) * 1000);
            ::setsockopt(clientSocket, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        }
        if (writeTimeoutMs_ > 0) {
            timeval tv{};
            tv.tv_sec = static_cast<time_t>(writeTimeoutMs_ / 1000);
            tv.tv_usec = static_cast<suseconds_t>((writeTimeoutMs_ % 1000) * 1000);
            ::setsockopt(clientSocket, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        }
        acceptedClients_.fetch_add(1);
        int64_t activeSlot = activeClients_.fetch_add(1);
        if (maxConnections_ != 0 && activeSlot >= static_cast<int64_t>(maxConnections_)) {
            activeClients_.fetch_sub(1);
            rejectedRequests_.fetch_add(1);
            HTTPResponse res;
            res.setStatus(503, "Service Unavailable");
            res.setJSON("{\"error\":\"Server overloaded\"}");
            std::string payload = res.build();
            size_t sent = sendAllWithTimeout(clientSocket, payload.data(), payload.size(), writeTimeoutMs_);
            if (sent > 0) bytesSent_.fetch_add(static_cast<int64_t>(sent));
            ::shutdown(clientSocket, SHUT_WR);
            const int64_t drainDeadline = steadyNowMs() + 100;
            char drainBuffer[2048];
            while (steadyNowMs() < drainDeadline) {
                int waitMs = static_cast<int>(std::min<int64_t>(
                    drainDeadline - steadyNowMs(), 25));
                if (waitMs <= 0) break;
                pollfd drainPfd{};
                drainPfd.fd = clientSocket;
                drainPfd.events = POLLIN;
                int drainReady = ::poll(&drainPfd, 1, waitMs);
                if (drainReady < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                if (drainReady == 0) break;
                ssize_t drained = ::recv(clientSocket, drainBuffer, sizeof(drainBuffer), 0);
                if (drained <= 0) {
                    if (drained < 0 && errno == EINTR) continue;
                    break;
                }
            }
            ::close(clientSocket);
            continue;
        }
        if (!enqueueConnection(clientSocket)) {
            activeClients_.fetch_sub(1);
            rejectedRequests_.fetch_add(1);
            ::close(clientSocket);
        }
    }
#endif
}

void HTTPServer::run() {
    if (serverThread_.joinable()) {
        serverThread_.join();
        return;
    }
    if (!running_.load() && serverSocket_ < 0) {
        bindAndListen();
    }
    acceptLoop();
}

bool HTTPServer::startAsync() {
    if (running_.load() && serverThread_.joinable()) {
        return true;
    }
    if (serverSocket_ < 0) {
        bindAndListen();
    }
    serverThread_ = std::thread(&HTTPServer::acceptLoop, this);
    return true;
}

void HTTPServer::stop() {
    running_.store(false);
#ifdef __linux__
    int sock = serverSocket_;
    if (sock >= 0) {
        serverSocket_ = -1;
        ::shutdown(sock, SHUT_RDWR);
        ::close(sock);
    }
#endif
    if (serverThread_.joinable()) {
        serverThread_.join();
    }
    {
        std::unique_lock<std::mutex> lock(clientsMutex_);
        clientsCv_.wait(lock, [this]() { return activeClients_.load() == 0; });
    }
    stopWorkers();
}

// JSON utilities
namespace JSON {

std::unordered_map<std::string, std::string> parse(const std::string& json) {
    std::unordered_map<std::string, std::string> result;

    // Simple JSON parser (handles flat objects only)
    size_t pos = json.find('{');
    if (pos == std::string::npos) return result;

    std::string content = json.substr(pos + 1);
    pos = content.rfind('}');
    if (pos != std::string::npos) {
        content = content.substr(0, pos);
    }

    // Parse key-value pairs
    size_t i = 0;
    while (i < content.size()) {
        // Skip whitespace
        while (i < content.size() && (content[i] == ' ' || content[i] == '\n' || content[i] == '\t')) ++i;

        // Find key
        if (i >= content.size() || content[i] != '"') break;
        ++i;
        size_t keyStart = i;
        while (i < content.size() && content[i] != '"') ++i;
        std::string key = content.substr(keyStart, i - keyStart);
        ++i;

        // Skip colon
        while (i < content.size() && content[i] != ':') ++i;
        ++i;
        while (i < content.size() && content[i] == ' ') ++i;

        // Find value
        std::string value;
        if (i < content.size() && content[i] == '"') {
            ++i;
            size_t valStart = i;
            while (i < content.size() && content[i] != '"') ++i;
            value = content.substr(valStart, i - valStart);
            ++i;
        } else if (i < content.size() && content[i] == '[') {
            // Array - capture as string
            size_t valStart = i;
            int depth = 1;
            ++i;
            while (i < content.size() && depth > 0) {
                if (content[i] == '[') ++depth;
                else if (content[i] == ']') --depth;
                ++i;
            }
            value = content.substr(valStart, i - valStart);
        } else {
            // Number or boolean
            size_t valStart = i;
            while (i < content.size() && content[i] != ',' && content[i] != '}') ++i;
            value = content.substr(valStart, i - valStart);
            // Trim
            while (!value.empty() && (value.back() == ' ' || value.back() == '\n')) {
                value.pop_back();
            }
        }

        result[key] = value;

        // Skip comma
        while (i < content.size() && content[i] != ',') ++i;
        ++i;
    }

    return result;
}

std::string stringify(const std::unordered_map<std::string, std::string>& obj) {
    std::ostringstream oss;
    oss << "{";

    bool first = true;
    for (const auto& [key, value] : obj) {
        if (!first) oss << ", ";
        first = false;
        oss << "\"" << key << "\": ";

        // Check if value looks like a number
        bool isNumber = !value.empty() && (std::isdigit(value[0]) || value[0] == '-');
        if (value == "true" || value == "false" || value == "null" || isNumber) {
            oss << value;
        } else {
            oss << "\"" << value << "\"";
        }
    }

    oss << "}";
    return oss.str();
}

std::string object(std::initializer_list<std::pair<std::string, std::string>> pairs) {
    std::unordered_map<std::string, std::string> obj;
    for (const auto& p : pairs) {
        obj[p.first] = p.second;
    }
    return stringify(obj);
}

} // namespace JSON

} // namespace nevaarize
