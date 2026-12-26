#include "http2.hpp"
#include "tls.hpp"
#include "crypto.hpp"
#include "resolver.hpp"
#include "harness.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

constexpr uint32_t kMaxFramePayload = 1u << 20;
constexpr size_t kMaxHeaderBytes = 65536;
constexpr size_t kMaxBodyBytes = 16 * 1024 * 1024;
constexpr size_t kMaxFrames = 4096;

std::string& h2LastErrorRef() {
    static std::string error;
    return error;
}

void appendU16(std::string& s, uint16_t v) {
    s.push_back(static_cast<char>((v >> 8) & 0xff));
    s.push_back(static_cast<char>(v & 0xff));
}
void appendU32(std::string& s, uint32_t v) {
    s.push_back(static_cast<char>((v >> 24) & 0xff));
    s.push_back(static_cast<char>((v >> 16) & 0xff));
    s.push_back(static_cast<char>((v >> 8) & 0xff));
    s.push_back(static_cast<char>(v & 0xff));
}
uint32_t readU32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
uint16_t readU16(const uint8_t* p) { return uint16_t((uint16_t(p[0]) << 8) | p[1]); }

std::string hpackInt(uint32_t value, unsigned prefixBits, uint8_t prefixMask) {
    unsigned maxPrefix = (1u << prefixBits) - 1u;
    std::string out;
    if (value < maxPrefix) {
        out.push_back(static_cast<char>(prefixMask | value));
        return out;
    }
    out.push_back(static_cast<char>(prefixMask | maxPrefix));
    value -= maxPrefix;
    while (value >= 128) {
        out.push_back(static_cast<char>((value & 127) | 128));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
    return out;
}

std::string hpackString(const std::string& value) {
    std::string out = hpackInt(static_cast<uint32_t>(value.size()), 7, 0);
    out += value;
    return out;
}

std::string hpackLiteral(const std::string& name, const std::string& value) {
    std::string out;
    out.push_back('\0');
    out += hpackString(name);
    out += hpackString(value);
    return out;
}

struct Frame {
    uint8_t type = 0;
    uint8_t flags = 0;
    uint32_t streamId = 0;
    std::string payload;
};

struct H2Conn {
    TLSConnection conn;
    std::string buffer;

    bool readExact(size_t length, std::string& out, std::string& error, bool* eof = nullptr) {
        out.clear();
        while (buffer.size() < length) {
            bool ended = false;
            std::string chunk = tlsRead(conn, 65536, ended, error);
            if (!chunk.empty()) {
                buffer += chunk;
                continue;
            }
            if (!error.empty()) return false;
            if (ended) {
                if (eof) *eof = true;
                error = "Unexpected HTTP/2 connection close";
                return false;
            }
        }
        out.assign(buffer.data(), length);
        buffer.erase(0, length);
        return true;
    }

    bool writeFrame(uint8_t type, uint8_t flags, uint32_t streamId, const std::string& payload,
                    std::string& error) {
        if (payload.size() > kMaxFramePayload) {
            error = "HTTP/2 frame exceeds payload bound";
            return false;
        }
        std::string header;
        header.push_back(static_cast<char>((payload.size() >> 16) & 0xff));
        header.push_back(static_cast<char>((payload.size() >> 8) & 0xff));
        header.push_back(static_cast<char>(payload.size() & 0xff));
        header.push_back(static_cast<char>(type));
        header.push_back(static_cast<char>(flags));
        appendU32(header, streamId & 0x7fffffffu);
        return tlsWrite(conn, header + payload, error);
    }

    bool readFrame(Frame& frame, std::string& error) {
        std::string header;
        if (!readExact(9, header, error)) return false;
        const uint8_t* h = reinterpret_cast<const uint8_t*>(header.data());
        uint32_t length = (uint32_t(h[0]) << 16) | (uint32_t(h[1]) << 8) | h[2];
        if (length > kMaxFramePayload) {
            error = "HTTP/2 frame length exceeds bound";
            return false;
        }
        frame.type = h[3];
        frame.flags = h[4];
        frame.streamId = readU32(h + 5) & 0x7fffffffu;
        if (!readExact(length, frame.payload, error)) return false;
        return true;
    }
};

size_t readHpackInt(const std::string& data, size_t& pos, unsigned prefixBits, uint8_t first) {
    unsigned maxPrefix = (1u << prefixBits) - 1u;
    size_t value = first & maxPrefix;
    if (value < maxPrefix) return value;
    unsigned shift = 0;
    while (pos < data.size() && shift < 28) {
        uint8_t byte = static_cast<uint8_t>(data[pos++]);
        value += static_cast<size_t>(byte & 127u) << shift;
        if ((byte & 128u) == 0) break;
        shift += 7;
    }
    return value;
}

bool skipHpackString(const std::string& data, size_t& pos) {
    if (pos >= data.size()) return false;
    uint8_t first = static_cast<uint8_t>(data[pos++]);
    bool huffman = (first & 0x80u) != 0;
    size_t length = readHpackInt(data, pos, 7, first);
    if (length > data.size() - pos) return false;
    (void)huffman;
    pos += length;
    return true;
}

bool hpackReadString(const std::string& data, size_t& pos, std::string& out) {
    if (pos >= data.size()) return false;
    uint8_t first = static_cast<uint8_t>(data[pos++]);
    bool huffman = (first & 0x80u) != 0;
    size_t length = readHpackInt(data, pos, 7, first);
    if (length > data.size() - pos) return false;
    if (huffman) {
        pos += length;
        return false;
    }
    out.assign(data.data() + pos, length);
    pos += length;
    return true;
}

int hpackStatus(const std::string& block) {
    static const int kStaticStatuses[] = {0, 0, 0, 0, 0, 0, 0, 0, 200, 204, 206, 304, 400, 404, 500};
    size_t pos = 0;
    int status = 0;
    while (pos < block.size()) {
        uint8_t first = static_cast<uint8_t>(block[pos++]);
        if (first & 0x80u) {
            size_t index = readHpackInt(block, pos, 7, first);
            if (index >= 8 && index <= 14) status = kStaticStatuses[index];
            continue;
        }
        if ((first & 0xe0u) == 0x20u) {
            (void)readHpackInt(block, pos, 5, first);
            continue;
        }
        size_t nameIndex = 0;
        if ((first & 0xc0u) == 0x40u) {
            nameIndex = readHpackInt(block, pos, 6, first);
        } else {
            nameIndex = readHpackInt(block, pos, 4, first);
        }
        std::string name;
        bool haveName = false;
        if (nameIndex == 0) {
            haveName = hpackReadString(block, pos, name);
        } else if (nameIndex == 8) {
            name = ":status";
            haveName = true;
        }
        if (!haveName) {
            std::string ignored;
            if (!hpackReadString(block, pos, ignored)) break;
            continue;
        }
        std::string value;
        bool valueOk = hpackReadString(block, pos, value);
        if (!valueOk) continue;
        if (name == ":status") {
            int parsed = 0;
            for (char c : value) {
                if (c < '0' || c > '9') { parsed = 0; break; }
                parsed = parsed * 10 + (c - '0');
                if (parsed > 999) break;
            }
            if (parsed >= 100 && parsed <= 599) status = parsed;
        }
    }
    return status;
}

bool sendSettingsAck(H2Conn& h, std::string& error) {
    return h.writeFrame(4, 1, 0, "", error);
}

void sendWindowUpdate(H2Conn& h, uint32_t streamId, uint32_t increment) {
    if (increment == 0) return;
    std::string payload;
    appendU32(payload, increment & 0x7fffffffu);
    std::string error;
    h.writeFrame(8, 0, streamId, payload, error);
}

std::string firstFramePayloadNoPad(const Frame& f) {
    const std::string& p = f.payload;
    size_t offset = 0;
    size_t length = p.size();
    if ((f.flags & 0x08u) != 0) {
        if (length < 1) return "";
        size_t pad = static_cast<uint8_t>(p[0]);
        offset = 1;
        if (pad +1 > length) return "";
        length -= pad + 1;
    }
    if (offset > length) return "";
    return p.substr(offset, length - offset);
}

uint32_t alignStreamId(uint32_t streamId) { return streamId == 0 ? 1 : streamId; }

int bindListener(const std::string& host, int port, std::string& error) {
    std::vector<ResolvedEndpoint> endpoints = resolveHostAddresses(host, port, true);
    for (const ResolvedEndpoint& ep : endpoints) {
        int fd = ::socket(ep.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        int reuse = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&ep.address), ep.length) == 0 &&
            ::listen(fd, 128) == 0) return fd;
        ::close(fd);
    }
    error = "Cannot bind HTTP/2 TLS listener";
    return -1;
}

bool parseHttpsUrl(const std::string& url, std::string& host, int& port, std::string& path) {
    const std::string prefix = "https://";
    if (url.compare(0, prefix.size(), prefix) != 0) return false;
    size_t pos = prefix.size();
    size_t slash = url.find('/', pos);
    std::string authority = slash == std::string::npos ? url.substr(pos) : url.substr(pos, slash - pos);
    path = slash == std::string::npos ? "/" : url.substr(slash);
    if (authority.empty() || authority.find('@') != std::string::npos) return false;
    port = 443;
    if (authority[0] == '[') return false;
    size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        std::string portText = authority.substr(colon + 1);
        if (portText.empty() || portText.size() > 5) return false;
        int p = 0;
        for (char c : portText) {
            if (c < '0' || c > '9') return false;
            p = p * 10 + (c - '0');
        }
        if (p <= 0 || p > 65535) return false;
        port = p;
        host = authority.substr(0, colon);
    } else {
        host = authority;
    }
    return !host.empty() && host.size() <= 253 && path.size() <= 4096;
}

bool respondStream(H2Conn& h, uint32_t streamId, const std::string& body, std::string& error) {
    std::string headers;
    headers.push_back(static_cast<char>(0x88)); // :status 200
    if (!h.writeFrame(1, 0x04, streamId, headers, error)) return false;
    size_t offset = 0;
    if (body.empty()) return h.writeFrame(0, 0x01, streamId, "", error);
    while (offset < body.size()) {
        size_t take = std::min<size_t>(16384, body.size() - offset);
        bool last = offset + take >= body.size();
        if (!h.writeFrame(0, last ? 0x01 : 0x00, streamId, body.substr(offset, take), error)) {
            return false;
        }
        offset += take;
        if (!last) {
            // Wait for peer WINDOW_UPDATE/DATA/other frames until flow is available.
        }
    }
    return true;
}

} // namespace

H2Response httpH2Get(const std::string& url, const std::string& caFile, int64_t timeoutMs) {
    H2Response result;
    std::string traceSpan = HarnessRuntime::instance().traceStart("h2.get");
    auto endTrace = [&](const char* status) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, status);
    };
    std::string host, path;
    int port = 443;
    if (!parseHttpsUrl(url, host, port, path)) {
        result.error = "Invalid HTTPS URL";
        h2LastErrorRef() = result.error;
        endTrace("error");
        return result;
    }
    TLSConfig cfg;
    cfg.serverName = host;
    cfg.alpn = {"h2"};
    cfg.timeoutMs = timeoutMs > 0 ? static_cast<int>(timeoutMs) : 5000;
    std::string error;
    cfg.rootsDer = tlsLoadCertificates(caFile, error);
    if (cfg.rootsDer.empty()) {
        result.error = error.empty() ? "CA bundle required" : error;
        h2LastErrorRef() = result.error;
        endTrace("error");
        return result;
    }
    H2Conn h2;
    if (!tlsConnect(h2.conn, host, port, cfg, error)) {
        result.error = error;
        h2LastErrorRef() = result.error;
        endTrace("error");
        return result;
    }
    if (h2.conn.alpn != "h2") {
        result.error = "TLS ALPN did not negotiate h2";
        tlsClose(h2.conn);
        h2LastErrorRef() = result.error;
        endTrace("error");
        return result;
    }
    const std::string preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    if (!tlsWrite(h2.conn, preface, error) || !h2.writeFrame(4, 0, 0, "", error)) {
        result.error = error;
        tlsClose(h2.conn);
        h2LastErrorRef() = result.error;
        endTrace("error");
        return result;
    }
    std::string block;
    block.push_back(static_cast<char>(0x82)); // :method GET
    block.push_back(static_cast<char>(0x87)); // :scheme https
    block += hpackLiteral(":path", path);
    block += hpackLiteral(":authority", port == 443 ? host : host + ":" + std::to_string(port));
    if (!h2.writeFrame(1, 0x05, 1, block, error)) {
        result.error = error;
        tlsClose(h2.conn);
        h2LastErrorRef() = result.error;
        endTrace("error");
        return result;
    }
    std::string headerBlock;
    bool done = false;
    uint32_t frames = 0;
    while (!done) {
        if (++frames > kMaxFrames) {
            error = "HTTP/2 frame count exceeded";
            break;
        }
        Frame frame;
        if (!h2.readFrame(frame, error)) break;
        if (frame.type == 4) {
            if ((frame.flags & 1u) == 0 && !sendSettingsAck(h2, error)) break;
            continue;
        }
        if (frame.type == 1 || frame.type == 9) {
            std::string frag = frame.type == 1 ? firstFramePayloadNoPad(frame) : frame.payload;
            if (headerBlock.size() + frag.size() > kMaxHeaderBytes) {
                error = "HTTP/2 response headers exceed bound";
                break;
            }
            headerBlock += frag;
            if ((frame.flags & 0x04u) != 0) {
                int status = hpackStatus(headerBlock);
                if (status > 0) result.status = status;
                headerBlock.clear();
            }
            if ((frame.flags & 0x01u) != 0 && frame.streamId == 1) done = true;
            continue;
        }
        if (frame.type == 0) {
            std::string data = firstFramePayloadNoPad(frame);
            if (result.body.size() + data.size() > kMaxBodyBytes) {
                error = "HTTP/2 response body exceeds bound";
                break;
            }
            result.body += data;
            if (!data.empty()) {
                sendWindowUpdate(h2, 0, static_cast<uint32_t>(data.size()));
                sendWindowUpdate(h2, 1, static_cast<uint32_t>(data.size()));
            }
            if ((frame.flags & 0x01u) != 0 && frame.streamId == 1) done = true;
            continue;
        }
        if (frame.type == 3) {
            error = "HTTP/2 stream reset";
            break;
        }
        if (frame.type == 6 && (frame.flags & 1u) == 0) {
            if (!h2.writeFrame(6, 1, 0, frame.payload, error)) break;
            continue;
        }
        if (frame.type == 7) {
            if (frame.payload.size() >= 8) {
                uint32_t code = readU32(reinterpret_cast<const uint8_t*>(frame.payload.data() + 4));
                if (code != 0) error = "HTTP/2 GOAWAY error code " + std::to_string(code);
            }
            done = true;
            continue;
        }
    }
    if (result.status == 0 && result.error.empty()) result.error = error.empty() ? "HTTP/2 response missing status" : error;
    else if (result.error.empty()) result.error = error;
    h2LastErrorRef() = result.error;
    endTrace(result.error.empty() ? "ok" : "error");
    tlsClose(h2.conn);
    return result;
}

int64_t httpH2Serve(int64_t port, const std::string& certFile, const std::string& keyFile,
                    const std::string& body, int64_t maxRequests, const std::string& bindAddr) {
    if (port < 0 || port > 65535 || certFile.empty() || keyFile.empty()) {
        h2LastErrorRef() = "Invalid HTTP/2 server arguments";
        return -1;
    }
    TLSConfig cfg;
    std::string error;
    cfg.chainDer = tlsLoadCertificates(certFile, error);
    if (cfg.chainDer.empty()) {
        h2LastErrorRef() = error;
        return -1;
    }
    cfg.privateKey32 = tlsLoadPrivateKey(keyFile, error);
    if (cfg.privateKey32.size() != 32) {
        h2LastErrorRef() = error.empty() ? "Unsupported private key" : error;
        return -1;
    }
    cfg.alpn = {"h2"};
    int listenFd = bindListener(bindAddr.empty() ? "127.0.0.1" : bindAddr, static_cast<int>(port), error);
    if (listenFd < 0) {
        h2LastErrorRef() = error;
        return -1;
    }
    int64_t served = 0;
    int64_t target = maxRequests > 0 ? maxRequests : 1;
    while (served < target) {
        int fd = -1;
        do {
            fd = ::accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            error = "HTTP/2 accept failed";
            break;
        }
        H2Conn h2;
        if (!tlsAccept(h2.conn, fd, cfg, error)) {
            ::close(fd);
            continue;
        }
        if (h2.conn.alpn != "h2") {
            tlsClose(h2.conn);
            continue;
        }
        std::string traceSpan = HarnessRuntime::instance().traceStart("h2.request");
        auto endTrace = [&](const char* status) {
            if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, status);
        };
        std::string preface;
        if (!h2.readExact(24, preface, error) || preface != "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n") {
            endTrace("error");
            tlsClose(h2.conn);
            continue;
        }
        if (!h2.writeFrame(4, 0, 0, "", error)) {
            endTrace("error");
            tlsClose(h2.conn);
            continue;
        }
        std::string pendingHeaders;
        bool gotHeaders = false;
        uint32_t pendingStream = 0;
        bool streamEnded = false;
        bool connectionDone = false;
        uint32_t frames = 0;
        while (!connectionDone) {
            if (++frames > kMaxFrames) break;
            Frame frame;
            if (!h2.readFrame(frame, error)) break;
            if (frame.type == 4) {
                if ((frame.flags & 1u) == 0) h2.writeFrame(4, 1, 0, "", error);
                continue;
            }
            if (frame.type == 6) {
                if ((frame.flags & 1u) == 0) h2.writeFrame(6, 1, 0, frame.payload, error);
                continue;
            }
            if (frame.type == 1) {
                pendingHeaders = firstFramePayloadNoPad(frame);
                pendingStream = alignStreamId(frame.streamId);
                gotHeaders = true;
                streamEnded = (frame.flags & 0x01u) != 0;
                if ((frame.flags & 0x04u) != 0 && streamEnded) {
                    std::string e;
                    if (!respondStream(h2, pendingStream, body, e)) {
                        error = e;
                        break;
                    }
                    ++served;
                    if (served >= target) connectionDone = true;
                }
                continue;
            }
            if (frame.type == 9) {
                if (pendingHeaders.size() + frame.payload.size() > kMaxHeaderBytes) {
                    error = "HTTP/2 request headers exceed bound";
                    break;
                }
                pendingHeaders += frame.payload;
                if ((frame.flags & 0x04u) != 0 && gotHeaders && streamEnded) {
                    std::string e;
                    if (!respondStream(h2, pendingStream, body, e)) {
                        error = e;
                        break;
                    }
                    ++served;
                    if (served >= target) connectionDone = true;
                }
                continue;
            }
            if (frame.type == 0) {
                uint32_t len = static_cast<uint32_t>(frame.payload.size());
                if (len > 0) {
                    sendWindowUpdate(h2, 0, len);
                    if (frame.streamId != 0) sendWindowUpdate(h2, frame.streamId, len);
                }
                if (gotHeaders && frame.streamId == pendingStream && (frame.flags & 0x01u) != 0) {
                    std::string e;
                    if (!respondStream(h2, pendingStream, body, e)) {
                        error = e;
                        break;
                    }
                    ++served;
                    if (served >= target) connectionDone = true;
                }
                continue;
            }
            if (frame.type == 7) {
                connectionDone = true;
                continue;
            }
            if (frame.type == 8) continue;
            if (frame.type == 2 || frame.type == 3) {
                if (frame.type == 3) continue;
            }
            if (served >= target) connectionDone = true;
        }
        endTrace(error.empty() ? "ok" : "error");
        tlsClose(h2.conn);
    }
    ::close(listenFd);
    h2LastErrorRef() = error;
    return served;
}

std::string httpH2LastError() { return h2LastErrorRef(); }


void http2FuzzInput(const std::string& data) {
    if (data.empty() || data.size() > 8192) return;
    (void)hpackStatus(data);
    Frame frame;
    frame.type = 1;
    frame.flags = static_cast<uint8_t>(data[0]);
    frame.streamId = data.size() >= 4
        ? (static_cast<uint32_t>(static_cast<uint8_t>(data[1])) << 16) |
          (static_cast<uint32_t>(static_cast<uint8_t>(data[2])) << 8) |
          static_cast<uint8_t>(data[3])
        : 0;
    frame.payload = data.substr(data.size() > 4 ? 4 : data.size());
    (void)firstFramePayloadNoPad(frame);
    std::string header(data.data(), std::min<size_t>(data.size(), 9));
    if (header.size() == 9) {
        uint32_t length = (static_cast<uint32_t>(static_cast<uint8_t>(header[0])) << 16) |
                          (static_cast<uint32_t>(static_cast<uint8_t>(header[1])) << 8) |
                          static_cast<uint8_t>(header[2]);
        if (length > kMaxFramePayload) return;
    }
}

} // namespace stdlib
} // namespace nevaarize
