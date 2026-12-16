/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * HTTP.cpp - Hardened HTTP/1.1 server implementation.
 */

#include "http.hpp"
#include "resolver.hpp"
#include "runtime_policy.hpp"
#include "threadPool.hpp"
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

bool isTokenChar(unsigned char ch) {
    if (std::isalnum(ch)) return true;
    switch (ch) {
        case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
        case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~':
            return true;
        default:
            return false;
    }
}

bool isValidToken(const std::string& value) {
    if (value.empty()) return false;
    for (unsigned char ch : value) {
        if (!isTokenChar(ch)) return false;
    }
    return true;
}

bool hasInvalidHeaderValue(const std::string& value) {
    for (unsigned char ch : value) {
        if (ch == '\r' || ch == '\n' || ch == 0) return true;
        if (ch < 0x20 && ch != '\t') return true;
        if (ch == 0x7F) return true;
    }
    return false;
}

std::string lowerAscii(std::string value) {
    for (char& ch : value) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return value;
}

std::string trimOws(const std::string& value) {
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && (value[begin] == ' ' || value[begin] == '\t')) ++begin;
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t')) --end;
    return value.substr(begin, end - begin);
}

bool parseSizeValue(const std::string& text, size_t& out) {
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

std::string decodeQueryComponent(const std::string& input) {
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
    if (!data || length == 0) return 0;
    size_t sent = 0;
    const int64_t deadline = timeoutMs > 0 ? steadyNowMs() + timeoutMs : 0;
    while (sent < length) {
        if (timeoutMs > 0) {
            pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLOUT;
            int waitMs = pollTimeoutMs(deadline, timeoutMs);
            if (waitMs == 0) break;
            int ready = ::poll(&pfd, 1, waitMs);
            if (ready < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (ready == 0) break;
        }
        ssize_t n = ::send(fd, data + sent, length - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && (errno == EINTR)) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (timeoutMs <= 0) {
                pollfd pfd{};
                pfd.fd = fd;
                pfd.events = POLLOUT;
                int ready = ::poll(&pfd, 1, 100);
                if (ready < 0 && errno != EINTR) break;
                continue;
            }
            continue;
        }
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

ChunkDecodeResult decodeChunkedBody(const std::string& raw, std::string& decoded, size_t bodyLimit) {
    decoded.clear();
    size_t pos = 0;
    while (true) {
        size_t lineEnd = raw.find("\r\n", pos);
        if (lineEnd == std::string::npos) return ChunkDecodeResult::Incomplete;
        std::string sizeToken = raw.substr(pos, lineEnd - pos);
        auto semi = sizeToken.find(';');
        if (semi != std::string::npos) sizeToken = sizeToken.substr(0, semi);
        if (sizeToken.empty()) return ChunkDecodeResult::Invalid;
        size_t chunkSize = 0;
        for (char c : sizeToken) {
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
            if (raw.compare(dataStart, 2, "\r\n") == 0) return ChunkDecodeResult::Complete;
            size_t end = raw.find("\r\n\r\n", dataStart);
            if (end == std::string::npos) {
                if (bodyLimit != 0 && raw.size() > dataStart + 64 * 1024) return ChunkDecodeResult::TooLarge;
                return ChunkDecodeResult::Incomplete;
            }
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

struct ParsedHead {
    bool chunked = false;
    size_t contentLength = 0;
};

bool validateRequestHead(const std::string& headerBlock, ParsedHead& head, int& errorStatus) {
    size_t lineEnd = headerBlock.find("\r\n");
    std::string requestLine = lineEnd == std::string::npos ? headerBlock : headerBlock.substr(0, lineEnd);
    size_t firstSpace = requestLine.find(' ');
    size_t secondSpace = firstSpace == std::string::npos ? std::string::npos
                                                         : requestLine.find(' ', firstSpace + 1);
    if (firstSpace == std::string::npos || secondSpace == std::string::npos ||
        firstSpace == 0 || secondSpace == firstSpace + 1 ||
        secondSpace + 1 >= requestLine.size() ||
        requestLine.find(' ', secondSpace + 1) != std::string::npos) {
        errorStatus = 400;
        return false;
    }
    std::string method = requestLine.substr(0, firstSpace);
    std::string target = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    std::string version = requestLine.substr(secondSpace + 1);
    if (!isValidToken(method) || method.size() > 32) {
        errorStatus = 400;
        return false;
    }
    if (target.empty() || target.size() > 8192 ||
        (target[0] != '/' && target != "*")) {
        errorStatus = 400;
        return false;
    }
    if (version != "HTTP/1.1" && version != "HTTP/1.0") {
        errorStatus = 400;
        return false;
    }

    bool haveContentLength = false;
    bool haveTransferEncoding = false;
    bool chunked = false;
    bool haveHost = false;
    size_t contentLength = 0;
    size_t cursor = lineEnd == std::string::npos ? headerBlock.size()
                                                 : lineEnd + 2;
    while (cursor < headerBlock.size()) {
        size_t nextEnd = headerBlock.find("\r\n", cursor);
        std::string line = nextEnd == std::string::npos
            ? headerBlock.substr(cursor)
            : headerBlock.substr(cursor, nextEnd - cursor);
        cursor = nextEnd == std::string::npos ? headerBlock.size() : nextEnd + 2;
        if (line.empty()) break;
        auto colon = line.find(':');
        if (colon == std::string::npos || colon == 0) {
            errorStatus = 400;
            return false;
        }
        std::string name = line.substr(0, colon);
        if (!isValidToken(name)) {
            errorStatus = 400;
            return false;
        }
        std::string value = trimOws(line.substr(colon + 1));
        if (hasInvalidHeaderValue(value)) {
            errorStatus = 400;
            return false;
        }
        std::string lowerName = lowerAscii(name);
        if (lowerName == "host") {
            if (haveHost) {
                errorStatus = 400;
                return false;
            }
            haveHost = true;
        } else if (lowerName == "content-length") {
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
        } else if (lowerName == "transfer-encoding") {
            haveTransferEncoding = true;
            std::string lowered = lowerAscii(value);
            if (lowered != "chunked") {
                errorStatus = 400;
                return false;
            }
            chunked = true;
        }
    }
    if (haveTransferEncoding && haveContentLength) {
        errorStatus = 400;
        return false;
    }
    head.chunked = haveTransferEncoding && chunked;
    head.contentLength = contentLength;
    return true;
}

} // namespace

void HTTPResponse::setHeader(const std::string& name, const std::string& value) {
    if (!isValidToken(name) || hasInvalidHeaderValue(value)) return;
    headers[name] = value;
}

void HTTPResponse::setJSON(const std::string& json) {
    body = json;
    headers["Content-Type"] = "application/json";
}

void HTTPResponse::setText(const std::string& text) {
    body = text;
    headers["Content-Type"] = "text/plain";
}

void HTTPResponse::setStatus(int code, const std::string& text) {
    statusCode = (code >= 100 && code <= 599) ? code : 500;
    std::string cleaned = text;
    cleaned.erase(std::remove_if(cleaned.begin(), cleaned.end(),
        [](unsigned char ch) { return ch == '\r' || ch == '\n' || ch == 0; }), cleaned.end());
    if (!cleaned.empty()) {
        statusText = cleaned;
        return;
    }
    statusText = defaultStatusText(statusCode);
}

std::string HTTPResponse::build() const {
    int code = (statusCode >= 100 && statusCode <= 599) ? statusCode : 500;
    std::string reason = statusText.empty() ? std::string(defaultStatusText(code)) : statusText;
    for (char ch : reason) {
        if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7F) {
            reason = defaultStatusText(code);
            break;
        }
    }
    std::ostringstream oss;
    oss << "HTTP/1.1 " << code << " " << reason << "\r\n";
    for (const auto& [key, value] : headers) {
        if (!isValidToken(key) || hasInvalidHeaderValue(value)) continue;
        std::string lowerKey = lowerAscii(key);
        if (lowerKey == "content-length" || lowerKey == "connection" || lowerKey == "transfer-encoding") {
            continue;
        }
        oss << key << ": " << value << "\r\n";
    }
    oss << "Content-Length: " << body.size() << "\r\n";
    oss << "Connection: close\r\n";
    oss << "\r\n";
    oss << body;
    return oss.str();
}

// ============================================================================
// HTTPServer implementation
// ============================================================================

HTTPServer::HTTPServer(int port)
    : port_(port)
    , serverSocket_(-1)
    , bindAddress_(nevaarize::httpBindAddress())
    , maxHeaderBytes_(nevaarize::httpMaxHeaderBytesLimit())
    , maxBodyBytes_(nevaarize::httpMaxBodyBytesLimit())
    , maxConnections_(nevaarize::httpMaxConnectionsLimit())
    , readTimeoutMs_(nevaarize::httpReadTimeoutMs())
    , writeTimeoutMs_(nevaarize::httpWriteTimeoutMs())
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
    for (char& ch : upperMethod) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    std::string normalizedPath = path.empty() ? "/" : path;
    std::lock_guard<std::mutex> lock(routesMutex_);
    routes_[upperMethod][normalizedPath] = std::move(handler);
}

HTTPRequest HTTPServer::parseRequest(const std::string& raw) {
    HTTPRequest req;
    size_t headerEnd = raw.find("\r\n\r\n");
    std::string headerBlock = headerEnd == std::string::npos ? raw : raw.substr(0, headerEnd);
    std::istringstream stream(headerBlock);
    std::string line;
    if (!std::getline(stream, line)) return req;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    {
        auto firstSpace = line.find(' ');
        auto secondSpace = firstSpace == std::string::npos ? std::string::npos : line.find(' ', firstSpace + 1);
        if (firstSpace != std::string::npos) {
            req.method = line.substr(0, firstSpace);
            req.path = secondSpace == std::string::npos
                ? line.substr(firstSpace + 1)
                : line.substr(firstSpace + 1, secondSpace - firstSpace - 1);
        }
    }

    auto queryPos = req.path.find('?');
    if (queryPos != std::string::npos) {
        std::string queryStr = req.path.substr(queryPos + 1);
        req.path = req.path.substr(0, queryPos);
        std::istringstream queryStream(queryStr);
        std::string pair;
        while (std::getline(queryStream, pair, '&')) {
            auto eqPos = pair.find('=');
            if (eqPos != std::string::npos) {
                req.query[decodeQueryComponent(pair.substr(0, eqPos))] =
                    decodeQueryComponent(pair.substr(eqPos + 1));
            } else if (!pair.empty()) {
                req.query[decodeQueryComponent(pair)] = "";
            }
        }
    }

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        auto colonPos = line.find(':');
        if (colonPos != std::string::npos) {
            std::string key = lowerAscii(line.substr(0, colonPos));
            std::string value = trimOws(line.substr(colonPos + 1));
            req.headers[key] = value;
        }
    }
    if (headerEnd != std::string::npos) {
        req.body = raw.substr(headerEnd + 4);
    }
    return req;
}

bool HTTPServer::sendResponse(int clientSocket, const std::string& response, int64_t timeoutMs) {
    size_t sent = sendAllWithTimeout(clientSocket, response.data(), response.size(), timeoutMs);
    if (sent > 0) bytesSent_.fetch_add(static_cast<int64_t>(sent));
    return sent == response.size();
}

void HTTPServer::handleClient(int clientSocket) {
#ifdef __linux__
    struct SocketGuard {
        int fd;
        ~SocketGuard() {
            if (fd >= 0) ::close(fd);
        }
    } socketGuard{clientSocket};

    auto sendSimple = [&](int status, const char* statusText, const std::string& body) {
        HTTPResponse res;
        res.setStatus(status, statusText);
        res.setText(body);
        sendResponse(clientSocket, res.build(), writeTimeoutMs_);
    };

    std::string rawRequest;
    char buffer[8192];
    size_t headerEnd = std::string::npos;
    ParsedHead head;
    bool headersParsed = false;
    bool invalidRequest = false;
    bool timedOut = false;
    int errorStatus = 0;
    std::string decodedBody;
    size_t contentLength = 0;
    bool chunked = false;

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
                std::string headerBlock = rawRequest.substr(0, headerEnd);
                if (!validateRequestHead(headerBlock, head, errorStatus)) {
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
            std::string bodyRaw = rawRequest.substr(headerEnd + 4);
            if (chunked) {
                auto result = decodeChunkedBody(bodyRaw, decodedBody, maxBodyBytes_);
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
                if (result == ChunkDecodeResult::Complete) {
                    complete = true;
                }
                if (maxBodyBytes_ != 0 && rawRequest.size() > headerEnd + 4 + maxBodyBytes_ + 64 * 1024) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
            } else {
                if (bodyRaw.size() >= contentLength) {
                    decodedBody.assign(bodyRaw.data(), contentLength);
                    complete = true;
                }
            }
        }
        if (complete) break;

        pollfd pfd{};
        pfd.fd = clientSocket;
        pfd.events = POLLIN;
        int timeoutForPoll = readTimeoutMs_ > 0 ? pollTimeoutMs(requestDeadline, readTimeoutMs_) : -1;
        if (readTimeoutMs_ > 0 && timeoutForPoll == 0) {
            timedOut = true;
            break;
        }
        int ready = ::poll(&pfd, 1, timeoutForPoll);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) {
            timedOut = true;
            break;
        }
        ssize_t bytesRead = ::recv(clientSocket, buffer, sizeof(buffer), 0);
        if (bytesRead > 0) {
            rawRequest.append(buffer, static_cast<size_t>(bytesRead));
            bytesReceived_.fetch_add(static_cast<int64_t>(bytesRead));
            continue;
        }
        if (bytesRead < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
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
        parseErrorCount_.fetch_add(1);
        rejectedRequests_.fetch_add(1);
        sendSimple(408, "Request Timeout", "request timeout");
        return;
    }
    if (headerEnd == std::string::npos || rawRequest.empty()) {
        return;
    }

    HTTPRequest req = parseRequest(rawRequest.substr(0, headerEnd + 4));
    req.body = std::move(decodedBody);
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

    if (sendResponse(clientSocket, res.build(), writeTimeoutMs_)) {
        completedRequests_.fetch_add(1);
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
                                     SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (clientSocket < 0) continue;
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
        try {
            nevaarize::ThreadPool::instance().submit([this, clientSocket]() {
                try {
                    handleClient(clientSocket);
                } catch (...) {
                }
                activeClients_.fetch_sub(1);
                clientsCv_.notify_all();
            });
        } catch (...) {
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
    std::unique_lock<std::mutex> lock(clientsMutex_);
    clientsCv_.wait(lock, [this]() { return activeClients_.load() == 0; });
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
