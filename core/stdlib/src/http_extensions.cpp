#include "http.hpp"
#include "runtime_policy.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace nevaarize {

namespace {

thread_local HTTPStreamScope* g_activeStreamScope = nullptr;
std::atomic<uint64_t> g_nextStreamHandle{1};

const char* streamStatusText(int status) {
    switch (status) {
        case 100: return "Continue";
        case 101: return "Switching Protocols";
        case 200: return "OK";
        case 201: return "Created";
        case 202: return "Accepted";
        case 204: return "No Content";
        case 206: return "Partial Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        default: return "OK";
    }
}

bool isTokenChar(unsigned char ch) {
    if (ch >= '0' && ch <= '9') return true;
    if (ch >= 'A' && ch <= 'Z') return true;
    if (ch >= 'a' && ch <= 'z') return true;
    return ch != 0 && std::strchr("!#$%&'*+-.^_`|~", static_cast<int>(ch)) != nullptr;
}

bool validHeaderName(const std::string& name) {
    if (name.empty() || name.size() > 128) return false;
    for (unsigned char ch : name) {
        if (!isTokenChar(ch)) return false;
    }
    return true;
}

bool validHeaderValue(const std::string& value) {
    for (unsigned char ch : value) {
        if (ch == '\r' || ch == '\n' || ch == 0) return false;
    }
    return true;
}

std::string trimSpaces(const std::string& value) {
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && (value[begin] == ' ' || value[begin] == '\t')) ++begin;
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t')) --end;
    return value.substr(begin, end - begin);
}

std::string lowerText(std::string value) {
    for (char& ch : value) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return value;
}

std::string escapeBoundary(const std::string& boundary) {
    std::string out;
    out.reserve(boundary.size() + 8);
    for (unsigned char ch : boundary) {
        if (ch == '"' || ch == '\\') out.push_back('\\');
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

} // namespace

HTTPStreamScope::HTTPStreamScope(int clientFd, int64_t timeoutMs)
    : fd_(clientFd)
    , timeoutMs_(timeoutMs > 0 ? timeoutMs : 5000)
    , deadline_(std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs_))
    , previous_(g_activeStreamScope) {
    g_activeStreamScope = this;
}

HTTPStreamScope::~HTTPStreamScope() {
    if (started_ && !ended_ && !failed_) {
        (void)endStream();
    }
    if (g_activeStreamScope == this) g_activeStreamScope = previous_;
}

bool HTTPStreamScope::writeAll(const char* data, size_t length) {
    if (failed_ || fd_ < 0) return false;
    size_t written = 0;
    while (written < length) {
        ssize_t n = ::send(fd_, data + written, length - written, MSG_NOSIGNAL);
        if (n > 0) {
            written += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline_) {
                failed_ = true;
                return false;
            }
            auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - now).count();
            pollfd pfd{fd_, POLLOUT, 0};
            int ready = ::poll(&pfd, 1, static_cast<int>(std::max<int64_t>(1, remaining)));
            if (ready < 0 && errno == EINTR) continue;
            if (ready <= 0) {
                failed_ = true;
                return false;
            }
            continue;
        }
        failed_ = true;
        return false;
    }
    bytesOut_ += length;
    return true;
}

int64_t HTTPStreamScope::start(int status,
                               const std::vector<std::pair<std::string, std::string>>& headers) {
    if (started_ || ended_ || failed_ || fd_ < 0) return -1;
    if (status < 100 || status > 599) return -1;
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + streamStatusText(status) + "\r\n";
    bool hasContentType = false;
    for (const auto& [name, value] : headers) {
        if (!validHeaderName(name) || !validHeaderValue(value)) return -1;
        std::string lower = lowerText(name);
        if (lower == "content-length" || lower == "transfer-encoding" || lower == "connection") continue;
        if (lower == "content-type") hasContentType = true;
        head += name;
        head += ": ";
        head += value;
        head += "\r\n";
    }
    if (!hasContentType) head += "Content-Type: text/plain\r\n";
    head += "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n";
    if (!writeAll(head.data(), head.size())) return -1;
    started_ = true;
    handle_ = g_nextStreamHandle.fetch_add(1, std::memory_order_relaxed);
    return static_cast<int64_t>(handle_);
}

int64_t HTTPStreamScope::writeChunk(const std::string& data) {
    if (!started_ || ended_ || failed_) return -1;
    if (data.empty()) return 0;
    size_t limit = nevaarize::httpMaxResponseBytesLimit();
    if (limit != 0 && bytesOut_ + data.size() + 64 > limit + 1024) return -1;
    char prefix[32];
    int prefixLength = std::snprintf(prefix, sizeof(prefix), "%zx\r\n", data.size());
    if (prefixLength <= 0) return -1;
    if (!writeAll(prefix, static_cast<size_t>(prefixLength))) return -1;
    if (!writeAll(data.data(), data.size())) return -1;
    if (!writeAll("\r\n", 2)) return -1;
    return static_cast<int64_t>(data.size());
}

int64_t HTTPStreamScope::writeEvent(const std::string& event, const std::string& data,
                                    const std::string& id) {
    if (!started_ || ended_ || failed_) return -1;
    std::string frame;
    if (!event.empty()) {
        if (event.find('\n') != std::string::npos || event.find('\r') != std::string::npos) return -1;
        frame += "event: ";
        frame += event;
        frame += "\n";
    }
    if (!id.empty()) {
        if (id.find('\n') != std::string::npos || id.find('\r') != std::string::npos) return -1;
        frame += "id: ";
        frame += id;
        frame += "\n";
    }
    size_t start = 0;
    while (start <= data.size()) {
        size_t newline = data.find('\n', start);
        size_t end = newline == std::string::npos ? data.size() : newline;
        frame += "data: ";
        frame.append(data, start, end - start);
        frame += "\n";
        if (newline == std::string::npos) break;
        start = newline + 1;
    }
    frame += "\n";
    int64_t written = writeChunk(frame);
    return written < 0 ? -1 : written;
}

int64_t HTTPStreamScope::endStream() {
    if (!started_ || ended_) return 0;
    if (failed_) {
        ended_ = true;
        return 0;
    }
    if (!writeAll("0\r\n\r\n", 5)) {
        ended_ = true;
        return 0;
    }
    ended_ = true;
    return 1;
}

int64_t httpStreamStart(int status, const std::vector<std::pair<std::string, std::string>>& headers) {
    return g_activeStreamScope ? g_activeStreamScope->start(status, headers) : -1;
}

int64_t httpStreamWrite(int64_t handle, const std::string& data) {
    if (!g_activeStreamScope || handle <= 0 ||
        static_cast<uint64_t>(handle) != g_activeStreamScope->handle()) return -1;
    return g_activeStreamScope->writeChunk(data);
}

int64_t httpStreamEvent(int64_t handle, const std::string& event,
                        const std::string& data, const std::string& id) {
    if (!g_activeStreamScope || handle <= 0 ||
        static_cast<uint64_t>(handle) != g_activeStreamScope->handle()) return -1;
    return g_activeStreamScope->writeEvent(event, data, id);
}

int64_t httpStreamEnd(int64_t handle) {
    if (!g_activeStreamScope || handle <= 0 ||
        static_cast<uint64_t>(handle) != g_activeStreamScope->handle()) return 0;
    return g_activeStreamScope->endStream();
}

bool httpMatchRoutePattern(const std::string& pattern, const std::string& path,
                           std::vector<std::pair<std::string, std::string>>& params) {
    params.clear();
    if (pattern.empty() || path.empty()) return false;
    if (pattern.find(':') == std::string::npos) return false;
    size_t patternPos = 0;
    size_t pathPos = 0;
    while (patternPos <= pattern.size() && pathPos <= path.size()) {
        size_t nextPattern = pattern.find('/', patternPos);
        size_t nextPath = path.find('/', pathPos);
        std::string pseg = pattern.substr(patternPos, nextPattern == std::string::npos
            ? std::string::npos : nextPattern - patternPos);
        std::string useg = path.substr(pathPos, nextPath == std::string::npos
            ? std::string::npos : nextPath - pathPos);
        if (pseg.empty() && pathPos == path.size() && patternPos == pattern.size()) break;
        if (pseg.size() > 1 && pseg[0] == ':') {
            if (useg.empty()) return false;
            params.emplace_back(pseg.substr(1), useg);
        } else if (pseg != useg) {
            return false;
        }
        if (nextPattern == std::string::npos || nextPath == std::string::npos) {
            return nextPattern == std::string::npos && nextPath == std::string::npos;
        }
        patternPos = nextPattern + 1;
        pathPos = nextPath + 1;
        if (patternPos == pattern.size() && pathPos == path.size()) break;
        if (patternPos == pattern.size() || pathPos == path.size()) return false;
    }
    return true;
}

std::unordered_map<std::string, std::string> httpCookieParse(const std::string& header) {
    std::unordered_map<std::string, std::string> cookies;
    size_t start = 0;
    while (start <= header.size()) {
        size_t semicolon = header.find(';', start);
        std::string part = trimSpaces(header.substr(start, semicolon == std::string::npos
            ? std::string::npos : semicolon - start));
        if (!part.empty()) {
            size_t equals = part.find('=');
            if (equals != std::string::npos) {
                std::string name = trimSpaces(part.substr(0, equals));
                std::string value = trimSpaces(part.substr(equals + 1));
                if (!name.empty() && cookies.size() < 256) cookies[name] = value;
            }
        }
        if (semicolon == std::string::npos) break;
        start = semicolon + 1;
    }
    return cookies;
}

std::string httpCookieSerialize(const std::string& name, const std::string& value,
                                const std::unordered_map<std::string, std::string>& attributes) {
    if (name.empty() || name.size() > 256) throw std::runtime_error("Invalid cookie name");
    for (unsigned char ch : name) {
        if (!isTokenChar(ch)) throw std::runtime_error("Invalid cookie name");
    }
    for (unsigned char ch : value) {
        if (ch < 0x20 || ch == 0x7f || ch == ';' || ch == ',' || ch == '\\' || ch == '"') {
            throw std::runtime_error("Invalid cookie value");
        }
    }
    if (value.size() > 4096) throw std::runtime_error("Cookie value too large");
    std::string out = name + "=" + value;
    auto findAttr = [&](const std::string& key) -> const std::string* {
        std::string wanted = lowerText(key);
        for (const auto& [attrName, attrValue] : attributes) {
            if (lowerText(attrName) == wanted) return &attrValue;
        }
        return nullptr;
    };
    auto appendChecked = [&](const std::string& prefix, const std::string& attrValue) {
        if (attrValue.find('\r') != std::string::npos || attrValue.find('\n') != std::string::npos ||
            attrValue.find(';') != std::string::npos) {
            throw std::runtime_error("Invalid cookie attribute");
        }
        out += "; ";
        out += prefix;
        out += attrValue;
    };
    if (const std::string* v = findAttr("Path")) appendChecked("Path=", *v);
    if (const std::string* v = findAttr("Domain")) appendChecked("Domain=", *v);
    if (const std::string* v = findAttr("Max-Age")) {
        if (v->empty()) throw std::runtime_error("Invalid cookie Max-Age");
        for (char ch : *v) {
            if (ch < '0' || ch > '9') {
                if (!(ch == '-' && v->size() > 1)) throw std::runtime_error("Invalid cookie Max-Age");
            }
        }
        appendChecked("Max-Age=", *v);
    }
    if (const std::string* v = findAttr("Expires")) appendChecked("Expires=", *v);
    if (const std::string* v = findAttr("SameSite")) {
        std::string lower = lowerText(*v);
        if (lower != "strict" && lower != "lax" && lower != "none") {
            throw std::runtime_error("Invalid cookie SameSite");
        }
        appendChecked("SameSite=", *v);
    }
    auto truthy = [](const std::string& attrValue) {
        std::string lower = lowerText(attrValue);
        return !(lower.empty() || lower == "0" || lower == "false" || lower == "no");
    };
    if (const std::string* v = findAttr("HttpOnly")) {
        if (truthy(*v)) out += "; HttpOnly";
    }
    if (const std::string* v = findAttr("Secure")) {
        if (truthy(*v)) out += "; Secure";
    }
    return out;
}

std::vector<HTTPMultipartPart> httpParseMultipart(const std::string& body,
                                                  const std::string& contentType) {
    std::string lowerType = lowerText(contentType);
    if (lowerType.rfind("multipart/form-data", 0) != 0) {
        throw std::runtime_error("Content-Type must be multipart/form-data");
    }
    size_t boundaryPos = lowerType.find("boundary=");
    if (boundaryPos == std::string::npos) throw std::runtime_error("Multipart boundary is missing");
    std::string boundary = trimSpaces(contentType.substr(boundaryPos + 9));
    if (!boundary.empty() && boundary[0] == '"') {
        boundary.erase(0, 1);
        size_t quote = boundary.find('"');
        if (quote == std::string::npos) throw std::runtime_error("Malformed multipart boundary");
        boundary.resize(quote);
    } else {
        size_t semicolon = boundary.find(';');
        if (semicolon != std::string::npos) boundary.resize(semicolon);
        boundary = trimSpaces(boundary);
    }
    if (boundary.empty() || boundary.size() > 200) throw std::runtime_error("Invalid multipart boundary");
    size_t limit = nevaarize::httpMaxBodyBytesLimit();
    if (limit != 0 && body.size() > limit) throw std::runtime_error("Multipart body exceeds limit");
    std::string delimiter = "--" + boundary;
    std::vector<HTTPMultipartPart> parts;
    size_t cursor = body.find(delimiter);
    if (cursor == std::string::npos) throw std::runtime_error("Multipart boundary not found");
    while (cursor != std::string::npos) {
        cursor += delimiter.size();
        if (cursor + 2 <= body.size() && body.compare(cursor, 2, "--") == 0) break;
        if (cursor + 2 <= body.size() && body.compare(cursor, 2, "\r\n") == 0) cursor += 2;
        else throw std::runtime_error("Malformed multipart boundary line");
        size_t next = body.find("\r\n" + delimiter, cursor);
        if (next == std::string::npos) throw std::runtime_error("Unterminated multipart part");
        size_t headerEnd = body.find("\r\n\r\n", cursor);
        if (headerEnd == std::string::npos || headerEnd > next) {
            throw std::runtime_error("Malformed multipart headers");
        }
        std::string headerBlock = body.substr(cursor, headerEnd - cursor);
        HTTPMultipartPart part;
        part.data = body.substr(headerEnd + 4, next - (headerEnd + 4));
        size_t lineStart = 0;
        while (lineStart <= headerBlock.size()) {
            size_t lineEnd = headerBlock.find("\r\n", lineStart);
            std::string line = headerBlock.substr(lineStart, lineEnd == std::string::npos
                ? std::string::npos : lineEnd - lineStart);
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                std::string name = lowerText(trimSpaces(line.substr(0, colon)));
                std::string value = trimSpaces(line.substr(colon + 1));
                if (name == "content-disposition") {
                    size_t npos = lowerText(value).find("name=");
                    if (npos != std::string::npos) {
                        size_t start = npos + 5;
                        if (start < value.size() && value[start] == '"') {
                            size_t end = value.find('"', start + 1);
                            if (end != std::string::npos) part.name = value.substr(start + 1, end - start - 1);
                        } else {
                            size_t end = value.find(';', start);
                            part.name = trimSpaces(value.substr(start, end == std::string::npos
                                ? std::string::npos : end - start));
                        }
                    }
                    size_t fpos = lowerText(value).find("filename=");
                    if (fpos != std::string::npos) {
                        size_t start = fpos + 9;
                        if (start < value.size() && value[start] == '"') {
                            size_t end = value.find('"', start + 1);
                            if (end != std::string::npos) part.filename = value.substr(start + 1, end - start - 1);
                        } else {
                            size_t end = value.find(';', start);
                            part.filename = trimSpaces(value.substr(start, end == std::string::npos
                                ? std::string::npos : end - start));
                        }
                    }
                } else if (name == "content-type") {
                    part.contentType = value;
                }
            }
            if (lineEnd == std::string::npos) break;
            lineStart = lineEnd + 2;
        }
        if (part.name.empty()) throw std::runtime_error("Multipart part name is missing");
        parts.push_back(std::move(part));
        if (parts.size() > 1024) throw std::runtime_error("Too many multipart parts");
        cursor = next + 2;
        size_t nextBoundary = body.find(delimiter, cursor);
        if (nextBoundary == std::string::npos) throw std::runtime_error("Multipart terminator missing");
        cursor = nextBoundary;
    }
    return parts;
}

} // namespace nevaarize
