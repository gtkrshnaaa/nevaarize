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
#include <charconv>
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

[[gnu::always_inline]] constexpr char asciiLowerChar(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[gnu::always_inline]] constexpr char asciiUpperChar(char ch) {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

struct AsciiValidationTables {
    bool token[256] = {};
    bool headerValue[256] = {};
    constexpr AsciiValidationTables() {
        for (int c = 'a'; c <= 'z'; ++c) token[c] = true;
        for (int c = 'A'; c <= 'Z'; ++c) token[c] = true;
        for (int c = '0'; c <= '9'; ++c) token[c] = true;
        const char* extra = "!#$%&'*+-.^_`|~";
        for (const char* p = extra; *p; ++p) token[static_cast<unsigned char>(*p)] = true;
        for (int c = 0x20; c <= 0x7E; ++c) headerValue[c] = true;
        for (int c = 0x80; c <= 0xFF; ++c) headerValue[c] = true;
        headerValue[0x7F] = false;
        headerValue['\t'] = true;
    }
};

inline constexpr AsciiValidationTables kAsciiValidation{};

[[gnu::always_inline]] constexpr bool isTokenChar(unsigned char ch) {
    return kAsciiValidation.token[ch];
}

[[gnu::always_inline]] bool isValidToken(std::string_view value) {
    if (value.empty()) return false;
    for (unsigned char ch : value) {
        if (!isTokenChar(ch)) return false;
    }
    return true;
}

[[gnu::always_inline]] bool hasInvalidHeaderValue(std::string_view value) {
    for (unsigned char ch : value) {
        if (!kAsciiValidation.headerValue[ch]) return true;
    }
    return false;
}

template <size_t N>
[[gnu::always_inline]] bool equalsLowerAscii(std::string_view value, const char (&lowerLiteral)[N]) {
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

void HTTPHeaderList::clear() {
    inlineCount = 0;
    overflow.clear();
}

void HTTPHeaderList::set(std::string_view name, std::string_view value) {
    if (!isValidToken(name) || hasInvalidHeaderValue(value)) return;
    setUnchecked(name, value);
}

HTTPHeaderView HTTPHeaderList::at(size_t index) const {
    if (index < inlineCount) {
        const InlineEntry& entry = inlineEntries[index];
        return {{entry.name, entry.nameLength}, {entry.value, entry.valueLength}};
    }
    const auto& entry = overflow[index - inlineCount];
    return {{entry.first.data(), entry.first.size()}, {entry.second.data(), entry.second.size()}};
}

void HTTPResponse::setHeader(std::string_view name, std::string_view value) {
    headers.set(name, value);
}

void HTTPResponse::setJSON(const std::string& json) {
    body = json;
    headers.setUnchecked("Content-Type", "application/json");
}

void HTTPResponse::setText(const std::string& text) {
    body = text;
    headers.setUnchecked("Content-Type", "text/plain");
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
    if (statusCode == 200) {
        if (statusText.size() == 2 && statusText[0] == 'O' && statusText[1] == 'K') return;
        statusText = "OK";
        return;
    }
    statusText = defaultStatusText(statusCode);
}

[[gnu::always_inline]] static inline char* writeDecimal(char* cursor, unsigned long long value) {
    char digits[24];
    size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value != 0);
    while (count > 0) *cursor++ = digits[--count];
    return cursor;
}

void HTTPResponse::buildInto(std::string& out, bool keepAlive) const {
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
    char headerScratch[1024];
    char* cursor = headerScratch;
    char* const scratchEnd = headerScratch + sizeof(headerScratch);
    auto writeBytes = [&](const char* data, size_t length) -> bool {
        if (static_cast<size_t>(scratchEnd - cursor) < length) return false;
        httpCopyBytes(cursor, data, length);
        cursor += length;
        return true;
    };
    auto writeLiteral = [&](const char* literal, size_t length) -> bool {
        return writeBytes(literal, length);
    };
    bool fits = writeLiteral("HTTP/1.1 ", 9);
    if (fits) {
        if (scratchEnd - cursor < 24) fits = false;
        else cursor = writeDecimal(cursor, static_cast<unsigned long long>(code));
    }
    fits = fits && writeBytes(" ", 1) && writeBytes(reason.data(), reason.size()) &&
           writeLiteral("\r\n", 2);
    for (size_t i = 0; i < headers.size(); ++i) {
        if (!fits) break;
        HTTPHeaderView header = headers.at(i);
        std::string_view key = header.name;
        std::string_view value = header.value;
        if (equalsLowerAscii(key, "content-length") || equalsLowerAscii(key, "connection") ||
            equalsLowerAscii(key, "transfer-encoding")) {
            continue;
        }
        fits = writeBytes(key.data(), key.size()) && writeLiteral(": ", 2) &&
               writeBytes(value.data(), value.size()) && writeLiteral("\r\n", 2);
    }
    fits = fits && writeLiteral("Content-Length: ", 16);
    if (fits) {
        if (scratchEnd - cursor < 24) fits = false;
        else cursor = writeDecimal(cursor, static_cast<unsigned long long>(body.size()));
    }
    fits = fits && writeLiteral(keepAlive ? "\r\nConnection: keep-alive\r\n\r\n"
                                  : "\r\nConnection: close\r\n\r\n",
                         keepAlive ? 28 : 23);
    if (fits) {
        size_t headerLength = static_cast<size_t>(cursor - headerScratch);
        size_t totalLength = headerLength + body.size();
        out.resize_and_overwrite(totalLength, [&](char* data, size_t) {
            if (headerLength > 0) httpCopyBytes(data, headerScratch, headerLength);
            if (!body.empty()) httpCopyBytes(data + headerLength, body.data(), body.size());
            return totalLength;
        });
        return;
    }
    std::string fallback;
    fallback.reserve(body.size() + headers.size() * 48 + 128);
    fallback += "HTTP/1.1 ";
    char numberBuffer[32];
    auto numberResult = std::to_chars(numberBuffer, numberBuffer + sizeof(numberBuffer), code);
    fallback.append(numberBuffer, static_cast<size_t>(numberResult.ptr - numberBuffer));
    fallback.push_back(' ');
    fallback.append(reason.data(), reason.size());
    fallback += "\r\n";
    for (size_t i = 0; i < headers.size(); ++i) {
        HTTPHeaderView header = headers.at(i);
        std::string_view key = header.name;
        std::string_view value = header.value;
        if (equalsLowerAscii(key, "content-length") || equalsLowerAscii(key, "connection") ||
            equalsLowerAscii(key, "transfer-encoding")) {
            continue;
        }
        fallback += key;
        fallback += ": ";
        fallback += value;
        fallback += "\r\n";
    }
    fallback += "Content-Length: ";
    numberResult = std::to_chars(numberBuffer, numberBuffer + sizeof(numberBuffer), body.size());
    fallback.append(numberBuffer, static_cast<size_t>(numberResult.ptr - numberBuffer));
    fallback += "\r\n";
    fallback += keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    fallback += "\r\n";
    if (!body.empty()) fallback.append(body.data(), body.size());
    out = std::move(fallback);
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
    size_t cpus = nevaarize::availableCpuCount();
    return std::min<size_t>(16, std::max<size_t>(2, cpus));
}

} // namespace

namespace {
std::atomic<uint64_t> g_httpServerInstanceCounter{1};
}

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
    , instanceId_(g_httpServerInstanceCounter.fetch_add(1, std::memory_order_relaxed))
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
    routeVersion_.fetch_add(1, std::memory_order_release);
}

[[gnu::always_inline]] static inline void assignStringBytes(std::string& target, const char* data, size_t length) {
    if (target.size() != length) target.resize(length);
    if (length > 0) httpCopyBytes(target.data(), data, length);
}

[[gnu::always_inline]] static inline size_t findChar(std::string_view text, char ch, size_t start = 0) {
    if (start >= text.size()) return std::string_view::npos;
    const void* found = std::memchr(text.data() + start, ch, text.size() - start);
    if (!found) return std::string_view::npos;
    return static_cast<size_t>(static_cast<const char*>(found) - text.data());
}

[[gnu::always_inline]] static inline size_t findCRLF(std::string_view text, size_t start = 0) {
    if (start + 1 >= text.size()) return std::string_view::npos;
    size_t pos = start;
    const char* data = text.data();
    const size_t limit = text.size() - 1;
    while (pos < limit) {
        const void* found = std::memchr(data + pos, '\r', limit - pos);
        if (!found) return std::string_view::npos;
        size_t index = static_cast<size_t>(static_cast<const char*>(found) - data);
        if (data[index + 1] == '\n') return index;
        pos = index + 1;
    }
    return std::string_view::npos;
}

bool HTTPServer::parseRequestHead(std::string_view raw, HTTPRequest& req,
                                    HTTPRequestHead& head, int& errorStatus) const {
    head = HTTPRequestHead{};
    const size_t rawSize = raw.size();
    size_t lineEnd = findCRLF(raw);
    if (lineEnd == std::string_view::npos) lineEnd = rawSize;
    std::string_view requestLine = raw.substr(0, lineEnd);
    size_t firstSpace = findChar(requestLine, ' ');
    size_t secondSpace = firstSpace == std::string_view::npos
        ? std::string_view::npos : findChar(requestLine, ' ', firstSpace + 1);
    if (firstSpace == std::string_view::npos || secondSpace == std::string_view::npos ||
        firstSpace == 0 || secondSpace == firstSpace + 1 ||
        secondSpace + 1 >= requestLine.size()) {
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
    bool http11 = version.size() == 8 && std::memcmp(version.data(), "HTTP/1.1", 8) == 0;
    bool http10 = version.size() == 8 && std::memcmp(version.data(), "HTTP/1.0", 8) == 0;
    if (!http11 && !http10) {
        errorStatus = 400;
        return false;
    }
    head.http11 = http11;
    assignStringBytes(req.method, methodView.data(), methodView.size());

    size_t queryPos = findChar(target, '?');
    size_t queryCount = 0;
    if (queryPos != std::string_view::npos) {
        assignStringBytes(req.path, target.data(), queryPos);
        std::string_view queryStr = target.substr(queryPos + 1);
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
    } else {
        assignStringBytes(req.path, target.data(), target.size());
    }
    if (req.query.size() != queryCount) req.query.resize(queryCount);

    bool haveContentLength = false;
    bool haveTransferEncoding = false;
    bool chunked = false;
    bool haveHost = false;
    size_t contentLength = 0;
    size_t headerCount = 0;
    size_t cursor = lineEnd == rawSize ? rawSize : lineEnd + 2;
    while (cursor < rawSize) {
        size_t nextEnd = findCRLF(raw, cursor);
        std::string_view line = nextEnd == std::string_view::npos
            ? raw.substr(cursor)
            : raw.substr(cursor, nextEnd - cursor);
        cursor = nextEnd == std::string_view::npos ? rawSize : nextEnd + 2;
        if (line.empty()) break;
        size_t colon = findChar(line, ':');
        if (colon == std::string_view::npos || colon == 0) {
            errorStatus = 400;
            return false;
        }
        std::string_view name = line.substr(0, colon);
        if (!isValidToken(name)) {
            errorStatus = 400;
            return false;
        }
        size_t valueBegin = colon + 1;
        size_t valueEnd = line.size();
        while (valueBegin < valueEnd && (line[valueBegin] == ' ' || line[valueBegin] == '\t')) ++valueBegin;
        while (valueEnd > valueBegin && (line[valueEnd - 1] == ' ' || line[valueEnd - 1] == '\t')) --valueEnd;
        std::string_view value = line.substr(valueBegin, valueEnd - valueBegin);
        if (hasInvalidHeaderValue(value)) {
            errorStatus = 400;
            return false;
        }
        size_t nameSize = name.size();
        if (nameSize == 4) {
            if (equalsLowerAscii(name, "host")) {
                if (haveHost) {
                    errorStatus = 400;
                    return false;
                }
                haveHost = true;
            }
        } else if (nameSize == 14) {
            if (equalsLowerAscii(name, "content-length")) {
                if (value.empty()) {
                    errorStatus = 400;
                    return false;
                }
                size_t parsed = 0;
                for (size_t i = 0; i < value.size(); ++i) {
                    unsigned char ch = static_cast<unsigned char>(value[i]);
                    if (ch < '0' || ch > '9') {
                        errorStatus = 400;
                        return false;
                    }
                    size_t digit = static_cast<size_t>(ch - '0');
                    if (parsed > (std::numeric_limits<size_t>::max() - digit) / 10) {
                        errorStatus = 400;
                        return false;
                    }
                    parsed = parsed * 10 + digit;
                }
                if (haveContentLength && parsed != contentLength) {
                    errorStatus = 400;
                    return false;
                }
                haveContentLength = true;
                contentLength = parsed;
            }
        } else if (nameSize == 17) {
            if (equalsLowerAscii(name, "transfer-encoding")) {
                haveTransferEncoding = true;
                if (!equalsLowerAscii(value, "chunked")) {
                    errorStatus = 400;
                    return false;
                }
                chunked = true;
            }
        } else if (nameSize == 10) {
            if (equalsLowerAscii(name, "connection")) {
                if (containsLowerAsciiToken(value, "close")) head.connectionClose = true;
                if (containsLowerAsciiToken(value, "keep-alive")) head.connectionKeepAlive = true;
            }
        }
        bool updated = false;
        for (size_t idx = 0; idx < headerCount; ++idx) {
            auto& entry = req.headers[idx];
            if (entry.first.size() != nameSize) continue;
            bool equal = true;
            for (size_t i = 0; i < nameSize; ++i) {
                if (entry.first[i] != asciiLowerChar(name[i])) {
                    equal = false;
                    break;
                }
            }
            if (equal) {
                assignStringBytes(entry.second, value.data(), value.size());
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (headerCount < req.headers.size()) {
                auto& entry = req.headers[headerCount];
                if (entry.first.size() != nameSize) entry.first.resize(nameSize);
                char* keyData = entry.first.data();
                for (size_t i = 0; i < nameSize; ++i) keyData[i] = asciiLowerChar(name[i]);
                assignStringBytes(entry.second, value.data(), value.size());
            } else {
                std::string key;
                key.resize(nameSize);
                for (size_t i = 0; i < nameSize; ++i) key[i] = asciiLowerChar(name[i]);
                std::string headerValue;
                assignStringBytes(headerValue, value.data(), value.size());
                req.headers.emplace_back(std::move(key), std::move(headerValue));
            }
            ++headerCount;
        }
    }
    if (req.headers.size() != headerCount) req.headers.resize(headerCount);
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
        std::shared_ptr<ClientConnection> connection;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, [this]() {
                return queueStopping_ || !pendingTasks_.empty();
            });
            if (queueStopping_ && pendingTasks_.empty()) return;
            connection = std::move(pendingTasks_.front());
            pendingTasks_.pop();
        }
        bool keepAlive = false;
        try {
            keepAlive = handleClientRequest(*connection);
        } catch (...) {
            keepAlive = false;
        }
        if (keepAlive && running_.load()) {
            if (enqueueConnection(connection)) continue;
        }
        closeConnection(*connection);
        activeClients_.fetch_sub(1);
        clientsCv_.notify_all();
    }
}

bool HTTPServer::enqueueConnection(std::shared_ptr<ClientConnection> connection) {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (queueStopping_ || !running_.load()) return false;
        pendingTasks_.emplace(std::move(connection));
    }
    queueCv_.notify_one();
    return true;
}

void HTTPServer::closeConnection(ClientConnection& conn) {
    if (conn.fd >= 0) {
        ::close(conn.fd);
        conn.fd = -1;
    }
}

bool HTTPServer::handleClientRequest(ClientConnection& conn) {
#ifdef __linux__
    const int clientSocket = conn.fd;
    if (clientSocket < 0) return false;

    auto sendSimple = [&](int status, const char* statusText, const std::string& body) -> bool {
        HTTPResponse res;
        res.setStatus(status, statusText);
        res.setText(body);
        return sendResponse(clientSocket, res.build(false), writeTimeoutMs_);
    };

    char buffer[8192];
    std::string& rawRequest = conn.rawRequest;
    thread_local std::string responseBuffer;
    thread_local HTTPRequest req;
    HTTPRequestHead head;
    size_t headerEnd = std::string::npos;
    req.body.clear();
    bool headersParsed = false;
    bool invalidRequest = false;
    bool timedOut = false;
    int errorStatus = 0;
    size_t contentLength = 0;
    bool chunked = false;
    size_t chunkConsumed = 0;
    const bool firstRequest = (conn.requestsServed == 0);
    int64_t requestDeadline = 0;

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
                    assignStringBytes(req.body, rawRequest.data() + bodyStart, contentLength);
                    complete = true;
                }
            }
        }
        if (complete) break;

        if (!rawRequest.empty() && readTimeoutMs_ > 0) {
            if (requestDeadline == 0) requestDeadline = steadyNowMs() + readTimeoutMs_;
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
        return false;
    }
    if (timedOut) {
        if (firstRequest) {
            parseErrorCount_.fetch_add(1);
            rejectedRequests_.fetch_add(1);
            sendSimple(408, "Request Timeout", "request timeout");
        }
        return false;
    }
    if (headerEnd == std::string::npos || rawRequest.empty() || !headersParsed) {
        return false;
    }

    size_t bodyStart = headerEnd + 4;
    size_t consumed = bodyStart + (chunked ? chunkConsumed : contentLength);
    if (consumed > rawRequest.size()) consumed = rawRequest.size();
    bool keepAlive = keepAliveMaxRequests_ != 0 && head.keepAlive && running_.load() &&
                     conn.requestsServed + 1 < keepAliveMaxRequests_;

    struct RouteCacheEntry {
        const HTTPServer* server = nullptr;
        uint64_t instanceId = 0;
        uint64_t version = 0;
        std::string method;
        std::string path;
        HTTPHandler handler;
    };
    thread_local RouteCacheEntry routeCache;
    const uint64_t currentVersion = routeVersion_.load(std::memory_order_acquire);
    const HTTPHandler* cachedHandler = nullptr;
    auto sameText = [](const std::string& a, const std::string& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] != b[i]) return false;
        }
        return true;
    };
    if (routeCache.server == this && routeCache.instanceId == instanceId_ &&
        routeCache.version == currentVersion &&
        sameText(routeCache.method, req.method) && sameText(routeCache.path, req.path)) {
        cachedHandler = &routeCache.handler;
    } else {
        HTTPHandler found;
        {
            std::lock_guard<std::mutex> lock(routesMutex_);
            auto methodIt = routes_.find(req.method);
            if (methodIt != routes_.end()) {
                auto pathIt = methodIt->second.find(req.path);
                if (pathIt != methodIt->second.end()) found = pathIt->second;
            }
        }
        routeCache.server = this;
        routeCache.instanceId = instanceId_;
        routeCache.version = currentVersion;
        routeCache.method = req.method;
        routeCache.path = req.path;
        routeCache.handler = std::move(found);
        cachedHandler = &routeCache.handler;
    }

    HTTPResponse res = [&]() -> HTTPResponse {
        if (!*cachedHandler) {
            HTTPResponse missing;
            missing.setStatus(404);
            missing.setJSON("{\"error\":\"Not Found\"}");
            return missing;
        }
        try {
            return (*cachedHandler)(req);
        } catch (const std::exception& e) {
            handlerErrorCount_.fetch_add(1);
            HTTPResponse failed;
            failed.setStatus(500);
            failed.setJSON("{\"error\":\"" + jsonEscape(e.what() ? e.what() : "Internal Server Error") + "\"}");
            return failed;
        } catch (...) {
            handlerErrorCount_.fetch_add(1);
            HTTPResponse failed;
            failed.setStatus(500);
            failed.setJSON("{\"error\":\"Internal Server Error\"}");
            return failed;
        }
    }();

    res.buildInto(responseBuffer, keepAlive);
    if (!sendResponse(clientSocket, responseBuffer, writeTimeoutMs_)) {
        return false;
    }
    completedRequests_.fetch_add(1);
    conn.requestsServed++;
    if (!keepAlive) return false;
    if (consumed < rawRequest.size()) rawRequest.erase(0, consumed);
    else rawRequest.clear();
    return true;
#else
    (void)conn;
    return false;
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
        auto connection = std::make_shared<ClientConnection>();
        connection->fd = clientSocket;
        connection->rawRequest.reserve(256);
        if (!enqueueConnection(std::move(connection))) {
            activeClients_.fetch_sub(1);
            rejectedRequests_.fetch_add(1);
            ::close(clientSocket);
            clientsCv_.notify_all();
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
