#include "http_client.hpp"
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
            if (!std::isdigit(static_cast<unsigned char>(ch))) {
                error = "Invalid URL port";
                return false;
            }
        }
        port = std::atoi(portText.c_str());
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
    if (port != 80) out.hostHeader += ":" + std::to_string(port);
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

ClientChunkResult decodeChunked(const std::string& raw, std::string& decoded, size_t limit) {
    decoded.clear();
    size_t pos = 0;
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
            size_t dataStart = lineEnd + 2;
            if (raw.size() < dataStart + 2) return ClientChunkResult::Incomplete;
            if (raw.compare(dataStart, 2, "\r\n") == 0) return ClientChunkResult::Complete;
            size_t end = raw.find("\r\n\r\n", dataStart);
            return end == std::string::npos ? ClientChunkResult::Incomplete : ClientChunkResult::Complete;
        }
        size_t remaining = limit != 0 && decoded.size() < limit ? limit - decoded.size() : 0;
        if (limit != 0 && chunkSize > remaining) return ClientChunkResult::TooLarge;
        size_t dataStart = lineEnd + 2;
        if (chunkSize > std::numeric_limits<size_t>::max() - dataStart - 2) return ClientChunkResult::Invalid;
        if (raw.size() < dataStart + chunkSize + 2) return ClientChunkResult::Incomplete;
        if (raw.compare(dataStart + chunkSize, 2, "\r\n") != 0) return ClientChunkResult::Invalid;
        decoded.append(raw, dataStart, chunkSize);
        pos = dataStart + chunkSize + 2;
    }
}

bool parseResponse(const std::string& raw, size_t maxResponseBytes, HTTPClientResponse& response,
                   std::string& error) {
    size_t headerEnd = raw.find("\r\n\r\n");
    if (headerEnd == std::string::npos) {
        error = "Malformed HTTP response: missing header terminator";
        return false;
    }
    size_t firstLineEnd = raw.find("\r\n");
    std::string statusLine = firstLineEnd == std::string::npos
        ? raw.substr(0, headerEnd) : raw.substr(0, firstLineEnd);
    size_t statusPos = 0;
    auto skipStatusSpace = [&]() {
        while (statusPos < statusLine.size() &&
               (statusLine[statusPos] == ' ' || statusLine[statusPos] == '\t' ||
                statusLine[statusPos] == '\r' || statusLine[statusPos] == '\n' ||
                statusLine[statusPos] == '\v' || statusLine[statusPos] == '\f')) {
            ++statusPos;
        }
    };
    skipStatusSpace();
    size_t versionStart = statusPos;
    while (statusPos < statusLine.size() &&
           statusLine[statusPos] != ' ' && statusLine[statusPos] != '\t' &&
           statusLine[statusPos] != '\r' && statusLine[statusPos] != '\n' &&
           statusLine[statusPos] != '\v' && statusLine[statusPos] != '\f') {
        ++statusPos;
    }
    std::string version = statusLine.substr(versionStart, statusPos - versionStart);
    skipStatusSpace();
    bool codeNegative = false;
    if (statusPos < statusLine.size() &&
        (statusLine[statusPos] == '+' || statusLine[statusPos] == '-')) {
        codeNegative = statusLine[statusPos] == '-';
        ++statusPos;
    }
    int code = 0;
    bool hasCode = false;
    while (statusPos < statusLine.size() && std::isdigit(static_cast<unsigned char>(statusLine[statusPos]))) {
        hasCode = true;
        if (code <= 100000) code = code * 10 + (statusLine[statusPos] - '0');
        ++statusPos;
    }
    if (!hasCode) code = 0;
    if (codeNegative) code = -code;
    if (version.rfind("HTTP/", 0) != 0 || code < 100 || code > 599) {
        error = "Malformed HTTP response status line";
        return false;
    }
    std::string reason = statusLine.substr(statusPos);
    response.statusCode = code;
    response.statusText = trimOws(reason);

    size_t cursor = firstLineEnd == std::string::npos ? headerEnd : firstLineEnd + 2;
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
        auto existing = response.headers.find(name);
        if (existing == response.headers.end()) response.headers.emplace(std::move(name), value);
        else existing->second += ", " + value;
    }

    std::string body = raw.substr(headerEnd + 4);
    bool chunked = false;
    auto te = response.headers.find("transfer-encoding");
    if (te != response.headers.end()) {
        std::string lowered = lowerAscii(te->second);
        if (lowered.find("chunked") != std::string::npos) chunked = true;
    }
    if (chunked) {
        auto result = decodeChunked(body, response.body, maxResponseBytes);
        if (result == ClientChunkResult::Invalid) {
            error = "Malformed chunked HTTP response";
            return false;
        }
        if (result == ClientChunkResult::TooLarge) {
            error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
            return false;
        }
        if (result == ClientChunkResult::Incomplete) {
            error = "Truncated chunked HTTP response";
            return false;
        }
    } else {
        auto cl = response.headers.find("content-length");
        if (cl != response.headers.end()) {
            size_t expected = 0;
            bool digits = !cl->second.empty();
            for (unsigned char ch : cl->second) {
                if (ch < '0' || ch > '9') { digits = false; break; }
                size_t digit = static_cast<size_t>(ch - '0');
                if (expected > (std::numeric_limits<size_t>::max() - digit) / 10) { digits = false; break; }
                expected = expected * 10 + digit;
            }
            if (!digits) {
                error = "Invalid Content-Length in HTTP response";
                return false;
            }
            if (maxResponseBytes != 0 && expected > maxResponseBytes) {
                error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
                return false;
            }
            if (body.size() < expected) {
                error = "Truncated HTTP response body";
                return false;
            }
            if (body.size() > expected) body.resize(expected);
        }
        response.body = std::move(body);
    }
    if (maxResponseBytes != 0 && response.body.size() > maxResponseBytes) {
        error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
        return false;
    }
    return true;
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

    std::string request;
    request.reserve(256 + body.size());
    request += requestMethod;
    request += " ";
    request += parsed.path;
    request += " HTTP/1.1\r\nHost: ";
    request += parsed.hostHeader;
    request += "\r\n";
    bool hasContentType = false;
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
        request += name;
        request += ": ";
        request += value;
        request += "\r\n";
    }
    bool methodHasBody = requestMethod == "POST" || requestMethod == "PUT" ||
                         requestMethod == "PATCH" || !body.empty();
    if (methodHasBody) {
        if (!hasContentType && requestMethod == "POST") {
            request += "Content-Type: application/json\r\n";
        }
        request += "Content-Length: ";
        request += std::to_string(body.size());
        request += "\r\n";
    }
    request += "Connection: close\r\n\r\n";
    std::string wire = request + body;

    std::vector<ResolvedEndpoint> endpoints = resolveHostAddresses(parsed.host, parsed.port, false);
    if (endpoints.empty()) {
        response.error = "Failed to resolve host: " + parsed.host;
        return response;
    }

    std::string lastError = "Connection failed";
    int fd = -1;
    for (const ResolvedEndpoint& endpoint : endpoints) {
        int candidate = connectEndpoint(endpoint, deadlineMs);
        if (candidate >= 0) {
            fd = candidate;
            break;
        }
        if (remainingTimeoutMs(deadlineMs) == 0) {
            lastError = "HTTP request timed out";
            break;
        }
    }
    if (fd < 0) {
        response.error = lastError;
        return response;
    }

    struct SocketCloser {
        int fd;
        ~SocketCloser() { if (fd >= 0) ::close(fd); }
    } closer{fd};

    if (!sendAll(fd, wire, deadlineMs)) {
        response.error = remainingTimeoutMs(deadlineMs) == 0
            ? "HTTP request timed out while sending" : "Failed to send HTTP request";
        return response;
    }

    std::string rawResponse;
    char buffer[8192];
    while (true) {
        int waitMs = remainingTimeoutMs(deadlineMs);
        if (waitMs == 0) {
            response.error = "HTTP request timed out while reading response";
            return response;
        }
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        int ready = ::poll(&pfd, 1, waitMs);
        if (ready < 0) {
            if (errno == EINTR) continue;
            response.error = "HTTP response poll failed";
            return response;
        }
        if (ready == 0) {
            response.error = "HTTP request timed out while reading response";
            return response;
        }
        ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
        if (n > 0) {
            rawResponse.append(buffer, static_cast<size_t>(n));
            if (maxResponseBytes != 0 && rawResponse.size() > maxResponseBytes + 64 * 1024) {
                response.error = "HTTP response exceeds NEVAARIZE_HTTP_MAX_RESPONSE_BYTES";
                return response;
            }
            continue;
        }
        if (n == 0) break;
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
        response.error = "Failed to read HTTP response";
        return response;
    }

    std::string parseErrorOut;
    if (!parseResponse(rawResponse, maxResponseBytes, response, parseErrorOut)) {
        HTTPClientResponse failed;
        failed.error = parseErrorOut;
        return failed;
    }
    return response;
}

} // namespace stdlib
} // namespace nevaarize
