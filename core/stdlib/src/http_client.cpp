#include "http_client.hpp"
#include "harness.hpp"
#include "http_client_pool.hpp"
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"
#include "resolver.hpp"
#include "runtime_policy.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <poll.h>
#include <unistd.h>
#include <vector>
#include <sys/socket.h>

namespace nevaarize {
namespace stdlib {

namespace {

int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int remainingTimeoutMs(int64_t deadlineMs) {
    int64_t remaining = deadlineMs - steadyNowMs();
    if (remaining <= 0) return 0;
    if (remaining > std::numeric_limits<int>::max()) return std::numeric_limits<int>::max();
    return static_cast<int>(remaining);
}

bool isTokenChar(unsigned char ch) {
    if (nevaarize::ascii::isAlnum(ch)) return true;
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
        ch = static_cast<char>(nevaarize::ascii::toLower(static_cast<unsigned char>(ch)));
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

int hexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

struct ParsedUrl {
    std::string host;
    int port = 80;
    std::string path = "/";
    std::string hostHeader;
};

bool parseHttpUrl(const std::string& url, ParsedUrl& out, std::string& error) {
    for (unsigned char ch : url) {
        if (ch < 0x21 || ch == 0x7F) {
            error = "Invalid control or whitespace character in URL";
            return false;
        }
    }
    size_t schemePos = url.find("://");
    if (schemePos == std::string::npos) {
        error = "URL must include http:// scheme";
        return false;
    }
    std::string scheme = lowerAscii(url.substr(0, schemePos));
    if (scheme == "https") {
        error = "HTTPS is not supported by the built-in client; use a TLS-terminating proxy";
        return false;
    }
    if (scheme != "http") {
        error = "Unsupported URL scheme: " + scheme;
        return false;
    }
    std::string rest = url.substr(schemePos + 3);
    size_t authorityEnd = rest.find_first_of("/?#");
    std::string authority = authorityEnd == std::string::npos
        ? rest : rest.substr(0, authorityEnd);
    std::string target = authorityEnd == std::string::npos ? "/" : rest.substr(authorityEnd);
    if (!target.empty() && target[0] != '/') target = "/" + target;
    size_t fragment = target.find('#');
    if (fragment != std::string::npos) target.resize(fragment);
    if (target.empty()) target = "/";
    if (authority.empty() || authority.find('@') != std::string::npos) {
        error = "URL host is missing or contains unsupported userinfo";
        return false;
    }

    std::string host;
    std::string portText;
    if (authority.front() == '[') {
        size_t close = authority.find(']');
        if (close == std::string::npos || close == 1) {
            error = "Invalid IPv6 host in URL";
            return false;
        }
        host = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') {
                error = "Invalid authority suffix in URL";
                return false;
            }
            portText = authority.substr(close + 2);
        }
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            if (authority.find(':') != colon) {
                error = "IPv6 hosts must be enclosed in brackets";
                return false;
            }
            host = authority.substr(0, colon);
            portText = authority.substr(colon + 1);
        } else {
            host = authority;
        }
    }
    if (host.empty() || host.find_first_of(" \t\r\n/?#@") != std::string::npos) {
        error = "Invalid URL host";
        return false;
    }
    int port = 80;
    if (!portText.empty()) {
        if (portText.size() > 5) {
            error = "Invalid URL port";
            return false;
        }
        for (char ch : portText) {
            if (!nevaarize::ascii::isDigit(static_cast<unsigned char>(ch))) {
                error = "Invalid URL port";
                return false;
            }
        }
        int64_t parsedPort = 0;
        if (nevaarize::parseSignedDecimal(portText, parsedPort) && parsedPort > 0 && parsedPort <= 65535) {
            port = static_cast<int>(parsedPort);
        }
        if (port <= 0 || port > 65535) {
            error = "URL port out of range";
            return false;
        }
    }
    out.host = host;
    out.port = port;
    out.path = target;
    bool ipv6Literal = host.find(':') != std::string::npos;
    out.hostHeader = ipv6Literal ? "[" + host + "]" : host;
    if (port != 80) out.hostHeader += ":" + nevaarize::formatDecimal(port);
    return true;
}

int connectEndpoint(const ResolvedEndpoint& endpoint, int64_t deadlineMs) {
    int fd = ::socket(endpoint.family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    const sockaddr* address = reinterpret_cast<const sockaddr*>(&endpoint.address);
    int rc = ::connect(fd, address, endpoint.length);
    if (rc == 0) return fd;
    if (errno != EINPROGRESS) {
        ::close(fd);
        return -1;
    }
    while (true) {
        int waitMs = remainingTimeoutMs(deadlineMs);
        if (waitMs == 0) {
            ::close(fd);
            return -1;
        }
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int ready = ::poll(&pfd, 1, waitMs);
        if (ready < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return -1;
        }
        if (ready == 0) {
            ::close(fd);
            return -1;
        }
        int soError = 0;
        socklen_t len = sizeof(soError);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soError, &len) != 0 || soError != 0) {
            ::close(fd);
            return -1;
        }
        return fd;
    }
}

bool sendAll(int fd, const std::string& data, int64_t deadlineMs) {
    size_t sent = 0;
    while (sent < data.size()) {
        int waitMs = remainingTimeoutMs(deadlineMs);
        if (waitMs == 0) return false;
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int ready = ::poll(&pfd, 1, waitMs);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (ready == 0) return false;
        ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        return false;
    }
    return true;
}

enum class ClientChunkResult { Complete, Incomplete, Invalid, TooLarge };

ClientChunkResult decodeChunked(const std::string& raw, size_t bodyStart,
                                std::string& decoded, size_t limit, size_t& consumed) {
    decoded.clear();
    consumed = 0;
    size_t pos = bodyStart;
    while (true) {
        size_t lineEnd = raw.find("\r\n", pos);
        if (lineEnd == std::string::npos) return ClientChunkResult::Incomplete;
        std::string token = raw.substr(pos, lineEnd - pos);
        auto semi = token.find(';');
        if (semi != std::string::npos) token.resize(semi);
        if (token.empty()) return ClientChunkResult::Invalid;
        size_t chunkSize = 0;
        for (char ch : token) {
            if (ch == ' ' || ch == '\t') continue;
            int digit = hexDigit(ch);
            if (digit < 0) return ClientChunkResult::Invalid;
            if (chunkSize > (std::numeric_limits<size_t>::max() - static_cast<size_t>(digit)) / 16) {
                return ClientChunkResult::Invalid;
            }
            chunkSize = chunkSize * 16 + static_cast<size_t>(digit);
        }
        if (chunkSize == 0) {
            size_t trailerStart = lineEnd + 2;
            if (raw.size() < trailerStart + 2) return ClientChunkResult::Incomplete;
            if (raw.compare(trailerStart, 2, "\r\n") == 0) {
                consumed = trailerStart + 2 - bodyStart;
                return ClientChunkResult::Complete;
            }
            size_t end = raw.find("\r\n\r\n", trailerStart);
            if (end == std::string::npos) return ClientChunkResult::Incomplete;
            consumed = end + 4 - bodyStart;
            return ClientChunkResult::Complete;
        }
        if (limit != 0) {
            if (decoded.size() >= limit || chunkSize > limit - decoded.size()) {
                return ClientChunkResult::TooLarge;
            }
        }
        size_t dataStart = lineEnd + 2;
        if (chunkSize > std::numeric_limits<size_t>::max() - dataStart - 2) return ClientChunkResult::Invalid;
        if (raw.size() < dataStart + chunkSize + 2) return ClientChunkResult::Incomplete;
        if (raw.compare(dataStart + chunkSize, 2, "\r\n") != 0) return ClientChunkResult::Invalid;
        decoded.append(raw, dataStart, chunkSize);
        pos = dataStart + chunkSize + 2;
    }
}

enum class ResponseBodyMode { NoBody, ContentLength, Chunked, CloseDelimited };
enum class ReadResponseResult { Success, StaleClosed, Error };

struct ResponseMetadata {
    std::string version;
    bool connectionClose = false;
    bool connectionKeepAlive = false;
    bool hasContentLength = false;
    size_t contentLength = 0;
    bool hasTransferEncoding = false;
    bool chunked = false;
};

bool containsConnectionToken(const std::string& value, const std::string& token) {
    size_t start = 0;
    while (start <= value.size()) {
        size_t comma = value.find(',', start);
        size_t end = comma == std::string::npos ? value.size() : comma;
        std::string item = trimOws(value.substr(start, end - start));
        if (lowerAscii(item) == token) return true;
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return false;
}

bool parseResponseHeaders(const std::string& raw, size_t headerEnd, const std::string& method,
                          HTTPClientResponse& response, ResponseMetadata& meta,
                          ResponseBodyMode& mode, std::string& error) {
    size_t firstLineEnd = raw.find("\r\n");
    if (firstLineEnd == std::string::npos || firstLineEnd > headerEnd) {
        error = "Malformed HTTP response status line";
        return false;
    }
    std::string statusLine = raw.substr(0, firstLineEnd);
    size_t statusPos = 0;
    while (statusPos < statusLine.size() &&
           (statusLine[statusPos] == ' ' || statusLine[statusPos] == '\t')) {
        ++statusPos;
    }
    size_t versionStart = statusPos;
    while (statusPos < statusLine.size() && statusLine[statusPos] != ' ' &&
           statusLine[statusPos] != '\t') {
        ++statusPos;
    }
    std::string version = statusLine.substr(versionStart, statusPos - versionStart);
    if (version != "HTTP/1.0" && version != "HTTP/1.1") {
        error = "Malformed HTTP response status line";
        return false;
    }
    while (statusPos < statusLine.size() &&
           (statusLine[statusPos] == ' ' || statusLine[statusPos] == '\t')) {
        ++statusPos;
    }
    if (statusPos + 3 > statusLine.size() ||
        !nevaarize::ascii::isDigit(static_cast<unsigned char>(statusLine[statusPos])) ||
        !nevaarize::ascii::isDigit(static_cast<unsigned char>(statusLine[statusPos + 1])) ||
        !nevaarize::ascii::isDigit(static_cast<unsigned char>(statusLine[statusPos + 2]))) {
        error = "Malformed HTTP response status line";
        return false;
    }
    int code = (statusLine[statusPos] - '0') * 100 +
               (statusLine[statusPos + 1] - '0') * 10 +
               (statusLine[statusPos + 2] - '0');
    statusPos += 3;
    if (code < 100 || code > 599) {
        error = "Malformed HTTP response status line";
        return false;
    }
    if (statusPos < statusLine.size() && statusLine[statusPos] != ' ' &&
        statusLine[statusPos] != '\t') {
        error = "Malformed HTTP response status line";
        return false;
    }
    std::string reason = statusPos < statusLine.size() ? statusLine.substr(statusPos) : "";
    meta.version = version;
    response.statusCode = code;
    response.statusText = trimOws(reason);

    size_t cursor = firstLineEnd + 2;
    while (cursor < headerEnd) {
        size_t nextEnd = raw.find("\r\n", cursor);
        if (nextEnd == std::string::npos || nextEnd > headerEnd) nextEnd = headerEnd;
        std::string line = raw.substr(cursor, nextEnd - cursor);
        cursor = nextEnd + 2;
        if (line.empty()) break;
        auto colon = line.find(':');
        if (colon == std::string::npos || colon == 0) {
            error = "Malformed HTTP response header";
            return false;
        }
        std::string name = lowerAscii(line.substr(0, colon));
        std::string value = trimOws(line.substr(colon + 1));
        if (!isValidToken(name) || hasInvalidHeaderValue(value)) {
            error = "Invalid HTTP response header";
            return false;
        }
        if (name == "content-length") {
            if (meta.hasContentLength) {
                error = "Duplicate Content-Length in HTTP response";
                return false;
            }
            meta.hasContentLength = true;
            if (value.empty()) {
                error = "Invalid Content-Length in HTTP response";
                return false;
            }
            size_t expected = 0;
            for (unsigned char ch : value) {
                if (ch < '0' || ch > '9') {
                    error = "Invalid Content-Length in HTTP response";
                    return false;
                }
                size_t digit = static_cast<size_t>(ch - '0');
                if (expected > (std::numeric_limits<size_t>::max() - digit) / 10) {
                    error = "Invalid Content-Length in HTTP response";
                    return false;
                }
                expected = expected * 10 + digit;
            }
            meta.contentLength = expected;
        } else if (name == "transfer-encoding") {
            if (meta.hasTransferEncoding) {
                error = "Duplicate Transfer-Encoding in HTTP response";
                return false;
            }
            meta.hasTransferEncoding = true;
            std::string coding = lowerAscii(value);
            if (coding != "chunked") {
                error = "Unsupported Transfer-Encoding in HTTP response";
                return false;
            }
            meta.chunked = true;
        } else if (name == "connection") {
            if (containsConnectionToken(value, "close")) meta.connectionClose = true;
            if (containsConnectionToken(value, "keep-alive")) meta.connectionKeepAlive = true;
        }
        auto existing = response.headers.find(name);
        if (existing == response.headers.end()) response.headers.emplace(std::move(name), value);
        else existing->second += ", " + value;
    }

    if (meta.hasTransferEncoding && meta.hasContentLength) {
        error = "Conflicting Transfer-Encoding and Content-Length in HTTP response";
        return false;
    }
    if (response.statusCode >= 100 && response.statusCode < 200) {
        error = "Informational HTTP responses are not supported";
        return false;
    }
    std::string upperMethod = method;
    for (char& ch : upperMethod) ch = static_cast<char>(nevaarize::ascii::toUpper(static_cast<unsigned char>(ch)));
    if (upperMethod == "HEAD" || response.statusCode == 204 || response.statusCode == 304) {
        mode = ResponseBodyMode::NoBody;
    } else if (meta.chunked) {
        mode = ResponseBodyMode::Chunked;
    } else if (meta.hasContentLength) {
        mode = ResponseBodyMode::ContentLength;
    } else {
        mode = ResponseBodyMode::CloseDelimited;
    }
    return true;
}

enum class BodyEvaluation { Complete, Incomplete, Error };

BodyEvaluation evaluateResponseBody(const std::string& raw, size_t bodyStart,
                                    ResponseBodyMode mode, const ResponseMetadata& meta,
                                    size_t maxResponseBytes, HTTPClientResponse& response,
                                    size_t& consumed, std::string& error) {
    consumed = 0;
    if (mode == ResponseBodyMode::NoBody) {
        if (raw.size() > bodyStart) {
            error = "Unexpected body in bodyless HTTP response";
            return BodyEvaluation::Error;
        }
        response.body.clear();
        return BodyEvaluation::Complete;
    }
    if (mode == ResponseBodyMode::ContentLength) {
        if (maxResponseBytes != 0 && meta.contentLength > maxResponseBytes) {
            error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
            return BodyEvaluation::Error;
        }
        size_t needed = bodyStart + meta.contentLength;
        if (needed < bodyStart || raw.size() < needed) return BodyEvaluation::Incomplete;
        if (raw.size() > needed) {
            error = "Unexpected trailing bytes in HTTP response";
            return BodyEvaluation::Error;
        }
        response.body.assign(raw, bodyStart, meta.contentLength);
        consumed = meta.contentLength;
        return BodyEvaluation::Complete;
    }
    if (mode == ResponseBodyMode::Chunked) {
        size_t chunkConsumed = 0;
        ClientChunkResult result = decodeChunked(raw, bodyStart, response.body,
                                                 maxResponseBytes, chunkConsumed);
        if (result == ClientChunkResult::Invalid) {
            error = "Malformed chunked HTTP response";
            return BodyEvaluation::Error;
        }
        if (result == ClientChunkResult::TooLarge) {
            error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
            return BodyEvaluation::Error;
        }
        if (result == ClientChunkResult::Incomplete) return BodyEvaluation::Incomplete;
        if (raw.size() > bodyStart + chunkConsumed) {
            error = "Unexpected trailing bytes in HTTP response";
            return BodyEvaluation::Error;
        }
        consumed = chunkConsumed;
        return BodyEvaluation::Complete;
    }
    return BodyEvaluation::Incomplete;
}

ReadResponseResult readResponse(int fd, const std::string& method, int64_t deadlineMs,
                                size_t maxResponseBytes, HTTPClientResponse& response,
                                bool& canReuse, std::string& error) {
    canReuse = false;
    response = HTTPClientResponse{};
    std::string raw;
    raw.reserve(4096);
    bool headersParsed = false;
    size_t headerEnd = std::string::npos;
    size_t bodyStart = 0;
    ResponseMetadata meta;
    ResponseBodyMode mode = ResponseBodyMode::CloseDelimited;
    const size_t maxHeaderBytes = nevaarize::httpMaxHeaderBytesLimit();
    const size_t rawPadding = maxHeaderBytes == 0 ? 64 * 1024 : maxHeaderBytes + 16 * 1024;
    char buffer[8192];
    while (true) {
        if (!headersParsed) {
            headerEnd = raw.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                if (maxHeaderBytes != 0 && headerEnd + 4 > maxHeaderBytes) {
                    error = "HTTP response headers exceed NEVAARIZE_HTTP_MAX_HEADER_BYTES";
                    return ReadResponseResult::Error;
                }
                if (!parseResponseHeaders(raw, headerEnd, method, response, meta, mode, error)) {
                    return ReadResponseResult::Error;
                }
                headersParsed = true;
                bodyStart = headerEnd + 4;
            } else if (maxHeaderBytes != 0 && raw.size() > maxHeaderBytes) {
                error = "HTTP response headers exceed NEVAARIZE_HTTP_MAX_HEADER_BYTES";
                return ReadResponseResult::Error;
            }
        }
        if (headersParsed) {
            bool protocolKeepAlive = meta.version == "HTTP/1.1"
                ? !meta.connectionClose
                : (meta.connectionKeepAlive && !meta.connectionClose);
            if (mode == ResponseBodyMode::NoBody) {
                response.body.clear();
                if (raw.size() > bodyStart) {
                    error = "Unexpected body in bodyless HTTP response";
                    return ReadResponseResult::Error;
                }
                canReuse = protocolKeepAlive;
                return ReadResponseResult::Success;
            }
            if (mode == ResponseBodyMode::ContentLength || mode == ResponseBodyMode::Chunked) {
                size_t consumed = 0;
                BodyEvaluation eval = evaluateResponseBody(raw, bodyStart, mode, meta,
                                                           maxResponseBytes, response,
                                                           consumed, error);
                if (eval == BodyEvaluation::Complete) {
                    canReuse = protocolKeepAlive;
                    return ReadResponseResult::Success;
                }
                if (eval == BodyEvaluation::Error) return ReadResponseResult::Error;
            }
            if (mode == ResponseBodyMode::CloseDelimited && maxResponseBytes != 0 &&
                raw.size() > bodyStart && raw.size() - bodyStart > maxResponseBytes) {
                error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
                return ReadResponseResult::Error;
            }
        }
        int waitMs = remainingTimeoutMs(deadlineMs);
        if (waitMs == 0) {
            error = "HTTP request timed out while reading response";
            return ReadResponseResult::Error;
        }
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        int ready = ::poll(&pfd, 1, waitMs);
        if (ready < 0) {
            if (errno == EINTR) continue;
            error = "HTTP response poll failed";
            return ReadResponseResult::Error;
        }
        if (ready == 0) {
            error = "HTTP request timed out while reading response";
            return ReadResponseResult::Error;
        }
        ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
        if (n > 0) {
            raw.append(buffer, static_cast<size_t>(n));
            if (maxResponseBytes != 0 && raw.size() > maxResponseBytes + rawPadding) {
                error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
                return ReadResponseResult::Error;
            }
            continue;
        }
        if (n == 0) {
            if (!headersParsed) {
                if (raw.empty()) return ReadResponseResult::StaleClosed;
                error = "Malformed HTTP response: missing header terminator";
                return ReadResponseResult::Error;
            }
            if (mode == ResponseBodyMode::CloseDelimited) {
                if (maxResponseBytes != 0 && raw.size() - bodyStart > maxResponseBytes) {
                    error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
                    return ReadResponseResult::Error;
                }
                response.body.assign(raw, bodyStart, raw.size() - bodyStart);
                canReuse = false;
                return ReadResponseResult::Success;
            }
            error = mode == ResponseBodyMode::Chunked
                ? "Truncated chunked HTTP response"
                : "Truncated HTTP response body";
            return ReadResponseResult::Error;
        }
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
        if (raw.empty() && (errno == ECONNRESET || errno == EPIPE)) {
            return ReadResponseResult::StaleClosed;
        }
        error = "Failed to read HTTP response";
        return ReadResponseResult::Error;
    }
}

} // namespace

HTTPClientResponse httpClientRequest(
    const std::string& method,
    const std::string& url,
    const std::unordered_map<std::string, std::string>& headers,
    const std::string& body,
    int64_t timeoutMs) {
    HTTPClientResponse response;
    std::string requestMethod = method.empty() ? "GET" : method;
    if (!isValidToken(requestMethod) || requestMethod.size() > 32) {
        response.error = "Invalid HTTP method";
        return response;
    }

    ParsedUrl parsed;
    std::string parseError;
    if (!parseHttpUrl(url, parsed, parseError)) {
        response.error = parseError;
        return response;
    }

    int64_t effectiveTimeout = timeoutMs > 0 ? timeoutMs : nevaarize::httpClientTimeoutMs();
    if (effectiveTimeout <= 0) effectiveTimeout = 5000;
    if (effectiveTimeout > 300000) effectiveTimeout = 300000;
    size_t maxResponseBytes = nevaarize::httpMaxResponseBytesLimit();
    const int64_t deadlineMs = steadyNowMs() + effectiveTimeout;
    const bool poolingEnabled = nevaarize::httpClientKeepAliveEnabled() &&
                                nevaarize::httpClientMaxIdleConnections() > 0;

    std::string request;
    request.reserve(256 + body.size());
    request += requestMethod;
    request += " ";
    request += parsed.path;
    request += " HTTP/1.1\r\nHost: ";
    request += parsed.hostHeader;
    request += "\r\n";
    bool hasContentType = false;
    bool hasTraceparent = false;
    for (const auto& [name, value] : headers) {
        if (!isValidToken(name) || hasInvalidHeaderValue(value)) {
            response.error = "Invalid HTTP request header";
            return response;
        }
        std::string lowerName = lowerAscii(name);
        if (lowerName == "host" || lowerName == "content-length" ||
            lowerName == "connection" || lowerName == "transfer-encoding") {
            continue;
        }
        if (lowerName == "content-type") hasContentType = true;
        if (lowerName == "traceparent") hasTraceparent = true;
        request += name;
        request += ": ";
        request += value;
        request += "\r\n";
    }
    if (!hasTraceparent) {
        std::string traceparent = nevaarize::stdlib::HarnessRuntime::instance().traceCurrent();
        if (!traceparent.empty()) {
            request += "Traceparent: ";
            request += traceparent;
            request += "\r\n";
        }
    }
    bool methodHasBody = requestMethod == "POST" || requestMethod == "PUT" ||
                         requestMethod == "PATCH" || !body.empty();
    if (methodHasBody) {
        if (!hasContentType && requestMethod == "POST") {
            request += "Content-Type: application/json\r\n";
        }
        request += "Content-Length: ";
        request += nevaarize::formatDecimal(body.size());
        request += "\r\n";
    }
    request += poolingEnabled ? "Connection: keep-alive\r\n\r\n"
                              : "Connection: close\r\n\r\n";
    std::string wire = request + body;

    const size_t maxIdleConnections = nevaarize::httpClientMaxIdleConnections();
    const int64_t idleTimeoutMs = nevaarize::httpClientIdleTimeoutMs();
    const size_t maxRequestsPerConnection = nevaarize::httpClientMaxRequestsPerConnection();
    const bool idempotentRequest = requestMethod == "GET" || requestMethod == "HEAD" ||
        requestMethod == "OPTIONS" || requestMethod == "TRACE" ||
        requestMethod == "PUT" || requestMethod == "DELETE";
    const std::string poolKey = lowerAscii(parsed.host) + '\x1f' + nevaarize::formatDecimal(parsed.port);

    std::vector<ResolvedEndpoint> endpoints;
    bool endpointsResolved = false;
    std::string lastError = "Connection failed";
    auto connectFresh = [&]() -> int {
        if (!endpointsResolved) {
            endpoints = resolveHostAddresses(parsed.host, parsed.port, false);
            endpointsResolved = true;
        }
        if (endpoints.empty()) {
            lastError = "Failed to resolve host: " + parsed.host;
            return -1;
        }
        for (const ResolvedEndpoint& endpoint : endpoints) {
            int candidate = connectEndpoint(endpoint, deadlineMs);
            if (candidate >= 0) return candidate;
            if (remainingTimeoutMs(deadlineMs) == 0) {
                lastError = "HTTP request timed out";
                break;
            }
        }
        return -1;
    };

    bool freshOnly = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        int fd = -1;
        size_t requestsOnConnection = 0;
        bool fromPool = false;
        if (!freshOnly && poolingEnabled) {
            fromPool = httpClientPoolTake(poolKey, steadyNowMs(), idleTimeoutMs,
                                          fd, requestsOnConnection);
        }
        if (fd < 0) {
            freshOnly = true;
            requestsOnConnection = 0;
            fd = connectFresh();
            if (fd < 0) {
                response.error = lastError;
                return response;
            }
        }

        if (!sendAll(fd, wire, deadlineMs)) {
            bool timedOut = remainingTimeoutMs(deadlineMs) == 0;
            ::close(fd);
            fd = -1;
            if (fromPool && idempotentRequest && !timedOut && attempt == 0) {
                freshOnly = true;
                continue;
            }
            response.error = timedOut
                ? "HTTP request timed out while sending"
                : "Failed to send HTTP request";
            return response;
        }

        bool reusable = false;
        std::string readError;
        ReadResponseResult readResult = readResponse(fd, requestMethod, deadlineMs,
                                                     maxResponseBytes, response,
                                                     reusable, readError);
        if (readResult == ReadResponseResult::StaleClosed) {
            ::close(fd);
            fd = -1;
            if (fromPool && idempotentRequest && attempt == 0) {
                freshOnly = true;
                continue;
            }
            response.error = "Connection closed before HTTP response";
            return response;
        }
        if (readResult != ReadResponseResult::Success) {
            ::close(fd);
            fd = -1;
            HTTPClientResponse failed;
            failed.error = readError;
            return failed;
        }

        ++requestsOnConnection;
        bool canReuse = poolingEnabled && reusable &&
            (maxRequestsPerConnection == 0 || requestsOnConnection < maxRequestsPerConnection);
        if (canReuse) {
            httpClientPoolPut(poolKey, fd, requestsOnConnection, steadyNowMs(),
                              maxIdleConnections);
            fd = -1;
        } else {
            ::close(fd);
            fd = -1;
        }
        return response;
    }
    response.error = "HTTP request failed";
    return response;
}

} // namespace stdlib
} // namespace nevaarize
