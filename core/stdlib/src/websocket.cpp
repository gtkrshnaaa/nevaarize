#include "websocket.hpp"
#include "crypto.hpp"
#include "resolver.hpp"
#include "harness.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <netinet/tcp.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

constexpr size_t kMaxHandshake = 16384;
constexpr size_t kMaxPayload = 1024 * 1024;
constexpr size_t kMaxMessage = 2 * 1024 * 1024;

struct WsEntry {
    int fd = -1;
    bool listener = false;
    bool client = false;
    bool closed = false;
    int64_t timeoutMs = 5000;
    int lastOpcode = 0;
    int fragmentOpcode = 0;
    std::string fragment;
    std::string message;
};

struct WsState {
    std::mutex mutex;
    std::string lastError;
    std::map<int64_t, std::shared_ptr<WsEntry>> entries;
    int64_t nextHandle = 1;
};
WsState& wsState() {
    static WsState state;
    return state;
}

void setLastError(const std::string& message) {
    std::lock_guard<std::mutex> lock(wsState().mutex);
    wsState().lastError = message;
}

std::shared_ptr<WsEntry> lookup(int64_t handle) {
    std::lock_guard<std::mutex> lock(wsState().mutex);
    auto it = wsState().entries.find(handle);
    return it == wsState().entries.end() ? nullptr : it->second;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool writeAll(int fd, const std::string& data, int timeoutMs, std::string& error) {
    size_t written = 0;
    while (written < data.size()) {
        pollfd pfd{fd, POLLOUT, 0};
        int ready = ::poll(&pfd, 1, timeoutMs);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            error = "WebSocket write timed out";
            return false;
        }
        ssize_t n = ::send(fd, data.data() + written, data.size() - written, MSG_NOSIGNAL);
        if (n > 0) { written += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        error = "WebSocket write failed";
        return false;
    }
    return true;
}

bool readExact(int fd, char* out, size_t length, int timeoutMs, std::string& error) {
    size_t got = 0;
    while (got < length) {
        pollfd pfd{fd, POLLIN, 0};
        int ready = ::poll(&pfd, 1, timeoutMs);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            error = "WebSocket read timed out";
            return false;
        }
        ssize_t n = ::recv(fd, out + got, length - got, 0);
        if (n > 0) { got += static_cast<size_t>(n); continue; }
        if (n == 0) {
            error = "WebSocket peer closed connection";
            return false;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
        error = "WebSocket read failed";
        return false;
    }
    return true;
}

uint32_t rol32(uint32_t value, unsigned bits) { return (value << bits) | (value >> (32 - bits)); }

std::string sha1Raw(const std::string& data) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::string msg = data;
    uint64_t bitLength = static_cast<uint64_t>(msg.size()) * 8u;
    msg.push_back(static_cast<char>(0x80));
    while ((msg.size() % 64) != 56) msg.push_back('\0');
    for (int shift = 56; shift >= 0; shift -= 8) {
        msg.push_back(static_cast<char>((bitLength >> shift) & 0xff));
    }
    for (size_t offset = 0; offset < msg.size(); offset += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(msg.data() + offset + i * 4);
            w[i] = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
        }
        for (int i = 16; i < 80; ++i) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            uint32_t temp = rol32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol32(b, 30); b = a; a = temp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::string out(20, '\0');
    for (int i = 0; i < 5; ++i) {
        out[i * 4] = static_cast<char>((h[i] >> 24) & 0xff);
        out[i * 4 + 1] = static_cast<char>((h[i] >> 16) & 0xff);
        out[i * 4 + 2] = static_cast<char>((h[i] >> 8) & 0xff);
        out[i * 4 + 3] = static_cast<char>(h[i] & 0xff);
    }
    return out;
}

std::string acceptKey(const std::string& key) {
    return base64Encode(sha1Raw(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
}

std::string makeKey() {
    std::string raw = cryptoRandomBytes(16);
    return base64Encode(raw);
}

bool readHttpHeaders(int fd, std::string& headers, int timeoutMs, std::string& error) {
    headers.clear();
    char c;
    while (headers.size() < kMaxHandshake) {
        if (!readExact(fd, &c, 1, timeoutMs, error)) return false;
        headers.push_back(c);
        if (headers.size() >= 4 &&
            headers.compare(headers.size() - 4, 4, "\r\n\r\n") == 0) return true;
    }
    error = "WebSocket HTTP handshake exceeds bound";
    return false;
}

bool headerValue(const std::string& headers, const std::string& name, std::string& value) {
    size_t pos = 0;
    std::string wanted = lower(name);
    while (pos < headers.size()) {
        size_t end = headers.find("\r\n", pos);
        if (end == std::string::npos) end = headers.size();
        std::string line = headers.substr(pos, end - pos);
        pos = end + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        if (lower(trim(line.substr(0, colon))) == wanted) {
            value = trim(line.substr(colon + 1));
            return true;
        }
    }
    return false;
}

bool isValidUtf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        uint8_t c = static_cast<uint8_t>(s[i++]);
        if (c < 0x80) continue;
        int extra = 0;
        uint32_t cp = 0;
        if ((c & 0xE0) == 0xC0) { extra = 1; cp = c & 0x1F; if (cp < 2) return false; }
        else if ((c & 0xF0) == 0xE0) { extra = 2; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { extra = 3; cp = c & 0x07; if (cp > 4) return false; }
        else return false;
        if (i + static_cast<size_t>(extra) > s.size()) return false;
        for (int k = 0; k < extra; ++k) {
            uint8_t b = static_cast<uint8_t>(s[i++]);
            if ((b & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (b & 0x3F);
        }
        if ((extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000) ||
            cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    }
    return true;
}

bool sendFrame(int fd, bool mask, uint8_t opcode, const std::string& payload,
               int timeoutMs, std::string& error) {
    if (payload.size() > kMaxPayload) {
        error = "WebSocket payload exceeds bound";
        return false;
    }
    std::string frame;
    frame.push_back(static_cast<char>(0x80u | (opcode & 0x0Fu)));
    size_t length = payload.size();
    uint8_t maskBit = mask ? 0x80u : 0;
    if (length <= 125) {
        frame.push_back(static_cast<char>(maskBit | length));
    } else if (length <= 65535) {
        frame.push_back(static_cast<char>(maskBit | 126));
        frame.push_back(static_cast<char>((length >> 8) & 0xff));
        frame.push_back(static_cast<char>(length & 0xff));
    } else {
        frame.push_back(static_cast<char>(maskBit | 127));
        uint64_t len = length;
        for (int shift = 56; shift >= 0; shift -= 8) {
            frame.push_back(static_cast<char>((len >> shift) & 0xff));
        }
    }
    std::string body = payload;
    if (mask) {
        std::string maskKey = cryptoRandomBytes(4);
        frame += maskKey;
        for (size_t i = 0; i < body.size(); ++i) {
            body[i] = static_cast<char>(static_cast<uint8_t>(body[i]) ^
                                        static_cast<uint8_t>(maskKey[i & 3]));
        }
    }
    frame += body;
    return writeAll(fd, frame, timeoutMs, error);
}

bool recvFrame(int fd, bool expectMasked, WsEntry& entry, uint8_t& opcode, bool& fin,
               std::string& payload, std::string& error) {
    char header[2];
    if (!readExact(fd, header, 2, entry.timeoutMs, error)) return false;
    uint8_t b0 = static_cast<uint8_t>(header[0]);
    uint8_t b1 = static_cast<uint8_t>(header[1]);
    if (b0 & 0x70u) {
        error = "WebSocket RSV bits must be zero";
        return false;
    }
    fin = (b0 & 0x80u) != 0;
    opcode = b0 & 0x0Fu;
    bool masked = (b1 & 0x80u) != 0;
    if (masked != expectMasked) {
        error = expectMasked ? "Client WebSocket frame must be masked" : "Server WebSocket frame must be unmasked";
        return false;
    }
    uint64_t length = b1 & 0x7Fu;
    if (length == 126) {
        char ext[2];
        if (!readExact(fd, ext, 2, entry.timeoutMs, error)) return false;
        length = (uint64_t(static_cast<uint8_t>(ext[0])) << 8) | static_cast<uint8_t>(ext[1]);
    } else if (length == 127) {
        char ext[8];
        if (!readExact(fd, ext, 8, entry.timeoutMs, error)) return false;
        length = 0;
        for (int i = 0; i < 8; ++i) length = (length << 8) | static_cast<uint8_t>(ext[i]);
    }
    if (length > kMaxPayload) {
        error = "WebSocket frame payload exceeds bound";
        return false;
    }
    bool control = (opcode & 0x08u) != 0;
    if (control && (!fin || length > 125)) {
        error = "WebSocket control frame must be final and <=125 bytes";
        return false;
    }
    std::string maskKey;
    if (masked) {
        char key[4];
        if (!readExact(fd, key, 4, entry.timeoutMs, error)) return false;
        maskKey.assign(key, 4);
    }
    payload.assign(static_cast<size_t>(length), '\0');
    if (length > 0 && !readExact(fd, payload.data(), static_cast<size_t>(length), entry.timeoutMs, error)) {
        return false;
    }
    if (masked) {
        for (size_t i = 0; i < payload.size(); ++i) {
            payload[i] = static_cast<char>(static_cast<uint8_t>(payload[i]) ^
                                           static_cast<uint8_t>(maskKey[i & 3]));
        }
    }
    return true;
}

int connectTcp(const std::string& host, int port, int timeoutMs, std::string& error) {
    std::vector<ResolvedEndpoint> endpoints = resolveHostAddresses(host, port, false);
    for (const ResolvedEndpoint& ep : endpoints) {
        int fd = ::socket(ep.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        if (::connect(fd, reinterpret_cast<const sockaddr*>(&ep.address), ep.length) == 0) {
            int nodelay = 1;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
            return fd;
        }
        ::close(fd);
    }
    error = "WebSocket TCP connect failed";
    (void)timeoutMs;
    return -1;
}

int bindWsListener(const std::string& host, int port, std::string& error) {
    std::vector<ResolvedEndpoint> endpoints = resolveHostAddresses(host, port, true);
    for (const ResolvedEndpoint& ep : endpoints) {
        int fd = ::socket(ep.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        int reuse = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&ep.address), ep.length) == 0 &&
            ::listen(fd, 64) == 0) return fd;
        ::close(fd);
    }
    error = "WebSocket bind failed";
    return -1;
}

} // namespace

int64_t wsClientConnect(const std::string& host, int64_t port, const std::string& path,
                        int64_t timeoutMs) {
    if (host.empty() || port <= 0 || port > 65535 || path.empty() || path.size() > 1024 ||
        path[0] != '/') {
        setLastError("Invalid WebSocket client arguments");
        return -1;
    }
    std::string error;
    int fd = connectTcp(host, static_cast<int>(port),
                        timeoutMs > 0 ? static_cast<int>(timeoutMs) : 5000, error);
    if (fd < 0) {
        setLastError(error);
        return -1;
    }
    std::string key = makeKey();
    std::string request = "GET " + path + " HTTP/1.1\r\nHost: " + host + ":" +
        std::to_string(port) + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n" +
        "Sec-WebSocket-Key: " + key + "\r\nSec-WebSocket-Version: 13\r\n";
    std::string traceparent = HarnessRuntime::instance().traceCurrent();
    if (!traceparent.empty()) request += "Traceparent: " + traceparent + "\r\n";
    request += "\r\n";
    std::string traceSpan = HarnessRuntime::instance().traceStart("ws.connect");
    auto endTrace = [&](const char* status) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, status);
    };
    int timeout = timeoutMs > 0 ? static_cast<int>(timeoutMs) : 5000;
    if (!writeAll(fd, request, timeout, error)) {
        ::close(fd);
        endTrace("error");
        setLastError(error);
        return -1;
    }
    std::string headers;
    if (!readHttpHeaders(fd, headers, timeout, error)) {
        ::close(fd);
        endTrace("error");
        setLastError(error);
        return -1;
    }
    size_t lineEnd = headers.find("\r\n");
    std::string status = lineEnd == std::string::npos ? headers : headers.substr(0, lineEnd);
    std::string accept;
    if (status.find(" 101 ") == std::string::npos || !headerValue(headers, "Sec-WebSocket-Accept", accept) ||
        accept != acceptKey(key) || lower(status).find("upgrade") != std::string::npos) {
        ::close(fd);
        endTrace("error");
        setLastError("WebSocket handshake rejected");
        return -1;
    }
    auto entry = std::make_shared<WsEntry>();
    entry->fd = fd;
    entry->client = true;
    entry->timeoutMs = timeout;
    std::lock_guard<std::mutex> lock(wsState().mutex);
    int64_t handle = wsState().nextHandle++;
    wsState().entries.emplace(handle, std::move(entry));
    wsState().lastError.clear();
    endTrace("ok");
    return handle;
}

int64_t wsListen(int64_t port, const std::string& bindAddr, int64_t timeoutMs) {
    if (port < 0 || port > 65535) {
        setLastError("Invalid WebSocket listen port");
        return -1;
    }
    std::string error;
    int fd = bindWsListener(bindAddr.empty() ? "127.0.0.1" : bindAddr, static_cast<int>(port), error);
    if (fd < 0) {
        setLastError(error);
        return -1;
    }
    auto entry = std::make_shared<WsEntry>();
    entry->fd = fd;
    entry->listener = true;
    entry->timeoutMs = timeoutMs > 0 ? timeoutMs : 5000;
    std::lock_guard<std::mutex> lock(wsState().mutex);
    int64_t handle = wsState().nextHandle++;
    wsState().entries.emplace(handle, std::move(entry));
    wsState().lastError.clear();
    return handle;
}

int64_t wsAccept(int64_t serverHandle) {
    std::string traceSpan = HarnessRuntime::instance().traceStart("ws.accept");
    auto endTrace = [&](const char* status) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, status);
    };
    auto server = lookup(serverHandle);
    if (!server || !server->listener || server->fd < 0) {
        endTrace("error");
        setLastError("Invalid WebSocket server handle");
        return -1;
    }
    int fd = -1;
    do {
        fd = ::accept4(server->fd, nullptr, nullptr, SOCK_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        endTrace("error");
        setLastError("WebSocket accept failed");
        return -1;
    }
    std::string headers, error;
    if (!readHttpHeaders(fd, headers, static_cast<int>(server->timeoutMs), error)) {
        ::close(fd);
        endTrace("error");
        setLastError(error);
        return -1;
    }
    std::string key;
    std::string required;
    size_t lineEnd = headers.find("\r\n");
    std::string requestLine = lineEnd == std::string::npos ? headers : headers.substr(0, lineEnd);
    bool isGet = requestLine.compare(0, 4, "GET ") == 0;
    std::string incomingTrace;
    if (headerValue(headers, "Traceparent", incomingTrace)) {
        HarnessRuntime::instance().traceParent(incomingTrace);
    }
    if (!isGet || !headerValue(headers, "Upgrade", required) || lower(required) != "websocket" ||
        !headerValue(headers, "Connection", required) || lower(required).find("upgrade") == std::string::npos ||
        !headerValue(headers, "Sec-WebSocket-Version", required) || required != "13" ||
        !headerValue(headers, "Sec-WebSocket-Key", key) || key.empty() || key.size() > 128) {
        ::close(fd);
        endTrace("error");
        setLastError("Invalid WebSocket upgrade request");
        return -1;
    }
    std::string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Accept: " + acceptKey(key) + "\r\n\r\n";
    if (!writeAll(fd, response, static_cast<int>(server->timeoutMs), error)) {
        ::close(fd);
        endTrace("error");
        setLastError(error);
        return -1;
    }
    auto entry = std::make_shared<WsEntry>();
    entry->fd = fd;
    entry->client = false;
    entry->timeoutMs = server->timeoutMs;
    std::lock_guard<std::mutex> lock(wsState().mutex);
    int64_t handle = wsState().nextHandle++;
    wsState().entries.emplace(handle, std::move(entry));
    wsState().lastError.clear();
    endTrace("ok");
    return handle;
}

int64_t wsSend(int64_t handle, const std::string& data, int64_t opcode) {
    auto entry = lookup(handle);
    if (!entry || entry->listener || entry->closed || entry->fd < 0 ||
        (opcode != 1 && opcode != 2) || data.size() > kMaxPayload) {
        setLastError("Invalid WebSocket send");
        return -1;
    }
    std::string error;
    if (!sendFrame(entry->fd, entry->client, static_cast<uint8_t>(opcode), data,
                   static_cast<int>(entry->timeoutMs), error)) {
        setLastError(error);
        return -1;
    }
    return static_cast<int64_t>(data.size());
}

std::string wsRecv(int64_t handle, int64_t maxBytes) {
    auto entry = lookup(handle);
    if (!entry || entry->listener || entry->closed || entry->fd < 0) {
        setLastError("Invalid WebSocket recv");
        return "";
    }
    if (maxBytes <= 0) maxBytes = 1048576;
    if (maxBytes > static_cast<int64_t>(kMaxMessage)) maxBytes = static_cast<int64_t>(kMaxMessage);
    while (true) {
        if (!entry->message.empty()) {
            size_t take = std::min(entry->message.size(), static_cast<size_t>(maxBytes));
            std::string out = entry->message.substr(0, take);
            entry->message.erase(0, take);
            return out;
        }
        uint8_t opcode = 0;
        bool fin = false;
        std::string payload, error;
        if (!recvFrame(entry->fd, !entry->client, *entry, opcode, fin, payload, error)) {
            setLastError(error);
            entry->closed = true;
            return "";
        }
        if (opcode == 0x9) {
            sendFrame(entry->fd, entry->client, 0xA, payload, static_cast<int>(entry->timeoutMs), error);
            continue;
        }
        if (opcode == 0xA) continue;
        if (opcode == 0x8) {
            sendFrame(entry->fd, entry->client, 0x8, payload.substr(0, 2),
                      static_cast<int>(entry->timeoutMs), error);
            entry->closed = true;
            return "";
        }
        if (opcode == 0x1 || opcode == 0x2) {
            if (entry->fragmentOpcode != 0) {
                setLastError("Unexpected new WebSocket data frame during fragmentation");
                entry->closed = true;
                return "";
            }
            if (!fin) {
                entry->fragmentOpcode = opcode;
                entry->fragment = std::move(payload);
                continue;
            }
            if (opcode == 0x1 && !isValidUtf8(payload)) {
                setLastError("Invalid UTF-8 in WebSocket text frame");
                sendFrame(entry->fd, entry->client, 0x8, std::string("\x03\xea", 2),
                          static_cast<int>(entry->timeoutMs), error);
                entry->closed = true;
                return "";
            }
            entry->lastOpcode = opcode;
            entry->message = std::move(payload);
        } else if (opcode == 0x0) {
            if (entry->fragmentOpcode == 0) {
                setLastError("Unexpected WebSocket continuation frame");
                entry->closed = true;
                return "";
            }
            if (entry->fragment.size() + payload.size() > kMaxMessage) {
                setLastError("Fragmented WebSocket message exceeds bound");
                entry->closed = true;
                return "";
            }
            entry->fragment += payload;
            if (!fin) continue;
            if (entry->fragmentOpcode == 0x1 && !isValidUtf8(entry->fragment)) {
                setLastError("Invalid UTF-8 in fragmented WebSocket text message");
                entry->closed = true;
                return "";
            }
            entry->lastOpcode = entry->fragmentOpcode;
            entry->fragmentOpcode = 0;
            entry->message = std::move(entry->fragment);
            entry->fragment.clear();
        } else {
            setLastError("Unexpected WebSocket opcode");
            entry->closed = true;
            return "";
        }
    }
}

int64_t wsPing(int64_t handle, const std::string& data) {
    auto entry = lookup(handle);
    if (!entry || entry->listener || entry->closed || entry->fd < 0 || data.size() > 125) return -1;
    std::string error;
    return sendFrame(entry->fd, entry->client, 0x9, data, static_cast<int>(entry->timeoutMs), error) ? 1 : -1;
}

int64_t wsClose(int64_t handle, int64_t code, const std::string& reason) {
    auto entry = lookup(handle);
    if (!entry || entry->listener || entry->fd < 0) return 0;
    if (!entry->closed && reason.size() <= 123) {
        std::string payload;
        if (code > 0 && code < 65536) {
            payload.push_back(static_cast<char>((code >> 8) & 0xff));
            payload.push_back(static_cast<char>(code & 0xff));
            payload += reason;
        }
        std::string error;
        sendFrame(entry->fd, entry->client, 0x8, payload, static_cast<int>(entry->timeoutMs), error);
    }
    entry->closed = true;
    return 1;
}

int64_t wsCloseHandle(int64_t handle) {
    std::shared_ptr<WsEntry> entry;
    {
        std::lock_guard<std::mutex> lock(wsState().mutex);
        auto it = wsState().entries.find(handle);
        if (it == wsState().entries.end()) return 0;
        entry = it->second;
        wsState().entries.erase(it);
    }
    if (entry->fd >= 0) ::close(entry->fd);
    entry->fd = -1;
    entry->closed = true;
    return 1;
}

int64_t wsLastOpcode(int64_t handle) {
    auto entry = lookup(handle);
    return entry ? entry->lastOpcode : 0;
}

std::string wsLastError() {
    std::lock_guard<std::mutex> lock(wsState().mutex);
    return wsState().lastError;
}


void websocketFuzzInput(const std::string& data) {
    if (data.size() < 2 || data.size() > 8192) return;
    size_t pos = 0;
    uint8_t b0 = static_cast<uint8_t>(data[pos++]);
    uint8_t b1 = static_cast<uint8_t>(data[pos++]);
    if (b0 & 0x70u) return;
    bool fin = (b0 & 0x80u) != 0;
    uint8_t opcode = b0 & 0x0Fu;
    bool masked = (b1 & 0x80u) != 0;
    uint64_t length = b1 & 0x7Fu;
    if (length == 126) {
        if (data.size() - pos < 2) return;
        length = (static_cast<uint8_t>(data[pos]) << 8) | static_cast<uint8_t>(data[pos + 1]);
        pos += 2;
    } else if (length == 127) {
        if (data.size() - pos < 8) return;
        length = 0;
        for (int i = 0; i < 8; ++i) length = (length << 8) | static_cast<uint8_t>(data[pos + i]);
        pos += 8;
    }
    if (length > kMaxPayload) return;
    bool control = (opcode & 0x08u) != 0;
    if (control && (!fin || length > 125)) return;
    if (masked) {
        if (data.size() - pos < 4) return;
        pos += 4;
    }
    if (length > data.size() - pos) return;
    std::string payload = data.substr(pos, static_cast<size_t>(length));
    if (masked) {
        for (size_t i = 0; i < payload.size(); ++i) {
            payload[i] = static_cast<char>(static_cast<uint8_t>(payload[i]) ^
                                           static_cast<uint8_t>(data[pos - 4 + (i & 3)]));
        }
    }
    if (opcode == 1) (void)isValidUtf8(payload);
    if (opcode == 8 && payload.size() == 1) return;
}

} // namespace stdlib
} // namespace nevaarize
