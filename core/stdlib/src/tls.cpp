#include "tls.hpp"
#include "crypto.hpp"
#include "crypto_asymmetric.hpp"
#include "stdio_io.hpp"
#include "resolver.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace nevaarize {
namespace stdlib {
namespace {

constexpr size_t kMaxRecordPayload = 16640;
constexpr size_t kMaxRecordPlain = 16384;
constexpr size_t kMaxHandshake = 131072;
constexpr size_t kMaxCertificate = 65536;

void appendU16(std::string& out, uint16_t value) {
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>(value & 0xFF));
}

void appendU24(std::string& out, uint32_t value) {
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>(value & 0xFF));
}

void appendU32(std::string& out, uint32_t value) {
    out.push_back(static_cast<char>((value >> 24) & 0xFF));
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>(value & 0xFF));
}

struct BinReader {
    const std::string& data;
    size_t pos = 0;
    explicit BinReader(const std::string& d) : data(d) {}
    size_t remaining() const { return pos <= data.size() ? data.size() - pos : 0; }
    bool u8(uint8_t& v) {
        if (remaining() < 1) return false;
        v = static_cast<uint8_t>(data[pos++]);
        return true;
    }
    bool u16(uint16_t& v) {
        if (remaining() < 2) return false;
        v = static_cast<uint16_t>((static_cast<uint8_t>(data[pos]) << 8) |
                                  static_cast<uint8_t>(data[pos + 1]));
        pos += 2;
        return true;
    }
    bool u24(uint32_t& v) {
        if (remaining() < 3) return false;
        v = (static_cast<uint32_t>(static_cast<uint8_t>(data[pos])) << 16) |
            (static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 1])) << 8) |
            static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 2]));
        pos += 3;
        return true;
    }
    bool bytes(size_t length, std::string& out) {
        if (length > remaining()) return false;
        out.assign(data.data() + pos, length);
        pos += length;
        return true;
    }
    bool skip(size_t length) {
        if (length > remaining()) return false;
        pos += length;
        return true;
    }
};

std::string randomBytes(size_t length) { return cryptoRandomBytes(static_cast<int64_t>(length)); }

bool writeAllFd(int fd, const char* data, size_t length, int timeoutMs, std::string& error) {
    size_t written = 0;
    while (written < length) {
        pollfd pfd{fd, POLLOUT, 0};
        int ready = ::poll(&pfd, 1, timeoutMs);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            error = "TLS socket write timed out";
            return false;
        }
        ssize_t n = ::send(fd, data + written, length - written, MSG_NOSIGNAL);
        if (n > 0) {
            written += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        error = "TLS socket write failed";
        return false;
    }
    return true;
}

bool readExactFd(int fd, char* data, size_t length, int timeoutMs, std::string& error) {
    size_t got = 0;
    while (got < length) {
        pollfd pfd{fd, POLLIN, 0};
        int ready = ::poll(&pfd, 1, timeoutMs);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            error = "TLS socket read timed out";
            return false;
        }
        ssize_t n = ::recv(fd, data + got, length - got, 0);
        if (n > 0) {
            got += static_cast<size_t>(n);
            continue;
        }
        if (n == 0) {
            error = "TLS peer closed connection";
            return false;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
        error = "TLS socket read failed";
        return false;
    }
    return true;
}

bool sendPlainRecord(int fd, uint8_t type, const std::string& payload, uint16_t version,
                     int timeoutMs, std::string& error) {
    if (payload.size() > kMaxRecordPlain) {
        error = "TLS plaintext record exceeds limit";
        return false;
    }
    std::string record;
    record.reserve(5 + payload.size());
    record.push_back(static_cast<char>(type));
    appendU16(record, version);
    appendU16(record, static_cast<uint16_t>(payload.size()));
    record += payload;
    return writeAllFd(fd, record.data(), record.size(), timeoutMs, error);
}

bool recvRecord(int fd, uint8_t& type, std::string& payload, int timeoutMs, std::string& error) {
    char header[5];
    if (!readExactFd(fd, header, 5, timeoutMs, error)) return false;
    type = static_cast<uint8_t>(header[0]);
    uint16_t length = static_cast<uint16_t>((static_cast<uint8_t>(header[3]) << 8) |
                                            static_cast<uint8_t>(header[4]));
    if (length == 0 || length > kMaxRecordPayload) {
        error = "TLS record length out of bounds";
        return false;
    }
    payload.resize(length);
    if (!readExactFd(fd, payload.data(), length, timeoutMs, error)) return false;
    return true;
}

std::string hkdfExtract(const std::string& salt, const std::string& ikm) {
    std::string useSalt = salt.empty() ? std::string(32, '\0') : salt;
    return hmacSha256Raw(useSalt, ikm);
}

std::string hkdfExpand(const std::string& prk, const std::string& info, size_t length) {
    std::string out;
    std::string previous;
    uint8_t counter = 1;
    while (out.size() < length && counter != 0) {
        previous = hmacSha256Raw(prk, previous + info + std::string(1, static_cast<char>(counter)));
        size_t take = std::min(previous.size(), length - out.size());
        out.append(previous.data(), take);
        ++counter;
    }
    return out;
}

std::string expandLabel(const std::string& secret, const std::string& label,
                        const std::string& context, size_t length) {
    std::string full = "tls13 " + label;
    std::string info;
    appendU16(info, static_cast<uint16_t>(length));
    info.push_back(static_cast<char>(full.size()));
    info += full;
    info.push_back(static_cast<char>(context.size()));
    info += context;
    return hkdfExpand(secret, info, length);
}

std::string deriveSecret(const std::string& secret, const std::string& label,
                         const std::string& transcriptHash) {
    return expandLabel(secret, label, transcriptHash, 32);
}

std::string transcriptHash(const std::string& transcript) { return sha256Raw(transcript); }

void deriveHandshakeSecrets(const std::string& shared, const std::string& transcript,
                            std::string& clientSecret, std::string& serverSecret) {
    std::string emptyHash = sha256Raw("");
    std::string early = hkdfExtract("", std::string(32, '\0'));
    std::string derived = deriveSecret(early, "derived", emptyHash);
    std::string handshake = hkdfExtract(derived, shared);
    std::string hash = transcriptHash(transcript);
    clientSecret = deriveSecret(handshake, "c hs traffic", hash);
    serverSecret = deriveSecret(handshake, "s hs traffic", hash);
}

struct AppSecrets {
    std::string clientSecret;
    std::string serverSecret;
};

AppSecrets deriveApplicationSecrets(const std::string& shared, const std::string& transcript) {
    std::string emptyHash = sha256Raw("");
    std::string early = hkdfExtract("", std::string(32, '\0'));
    std::string derived = deriveSecret(early, "derived", emptyHash);
    std::string handshake = hkdfExtract(derived, shared);
    std::string master = hkdfExtract(deriveSecret(handshake, "derived", emptyHash),
                                     std::string(32, '\0'));
    std::string hash = transcriptHash(transcript);
    return {deriveSecret(master, "c ap traffic", hash),
            deriveSecret(master, "s ap traffic", hash)};
}

std::string trafficKey(const std::string& secret) { return expandLabel(secret, "key", "", 32); }
std::string trafficIv(const std::string& secret) { return expandLabel(secret, "iv", "", 12); }

std::string makeNonce(const std::string& iv, uint64_t sequence) {
    std::string nonce = iv;
    for (int i = 0; i < 8; ++i) {
        nonce[4 + i] = static_cast<char>(static_cast<uint8_t>(nonce[4 + i]) ^
            ((sequence >> (8 * (7 - i))) & 0xFF));
    }
    return nonce;
}

bool sendEncrypted(TLSConnection& conn, uint8_t innerType, const std::string& content,
                   int timeoutMs, std::string& error) {
    if (content.size() + 1 > kMaxRecordPlain) {
        error = "TLS inner plaintext exceeds record limit";
        return false;
    }
    std::string inner = content;
    inner.push_back(static_cast<char>(innerType));
    uint16_t cipherLength = static_cast<uint16_t>(inner.size() + 16);
    std::string header;
    header.push_back(static_cast<char>(23));
    appendU16(header, 0x0303);
    appendU16(header, cipherLength);
    std::string ciphertext;
    try {
        ciphertext = chacha20Poly1305Encrypt(conn.writeKey, makeNonce(conn.writeIv, conn.writeSeq++),
                                             inner, header);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    header += ciphertext;
    return writeAllFd(conn.fd, header.data(), header.size(), timeoutMs, error);
}

bool decryptIncoming(TLSConnection& conn, const std::string& ciphertext,
                     std::string& plaintext, uint8_t& innerType, int timeoutMs,
                     std::string& error) {
    if (ciphertext.size() < 17 || ciphertext.size() > kMaxRecordPayload) {
        error = "TLS ciphertext length out of bounds";
        return false;
    }
    std::string header;
    header.push_back(static_cast<char>(23));
    appendU16(header, 0x0303);
    appendU16(header, static_cast<uint16_t>(ciphertext.size()));
    try {
        plaintext = chacha20Poly1305Decrypt(conn.readKey, makeNonce(conn.readIv, conn.readSeq++),
                                            ciphertext, header);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    size_t end = plaintext.size();
    while (end > 0 && plaintext[end - 1] == '\0') --end;
    if (end == 0) {
        error = "TLS encrypted record has no content type";
        return false;
    }
    innerType = static_cast<uint8_t>(plaintext[end - 1]);
    plaintext.resize(end - 1);
    return true;
}

void sendAlert(int fd, uint8_t description, int timeoutMs) {
    std::string alert;
    alert.push_back(static_cast<char>(2));
    alert.push_back(static_cast<char>(description));
    std::string error;
    sendPlainRecord(fd, 21, alert, 0x0303, timeoutMs, error);
}

std::string alertMessage(uint8_t description) {
    switch (description) {
        case 40: return "TLS handshake failure";
        case 42: return "TLS bad certificate";
        case 47: return "TLS illegal parameter";
        case 48: return "TLS unknown CA";
        case 50: return "TLS decode error";
        case 51: return "TLS decrypt error";
        case 70: return "TLS protocol version rejected";
        case 80: return "TLS internal error";
        case 109: return "TLS missing extension";
        case 112: return "TLS unrecognized name";
        case 120: return "TLS no application protocol";
        default: return "TLS alert";
    }
}

bool parseHandshakeList(const std::string& buffer, std::string& message) {
    if (buffer.size() < 4) return false;
    uint8_t type = static_cast<uint8_t>(buffer[0]);
    uint32_t length = (static_cast<uint32_t>(static_cast<uint8_t>(buffer[1])) << 16) |
                      (static_cast<uint32_t>(static_cast<uint8_t>(buffer[2])) << 8) |
                      static_cast<uint32_t>(static_cast<uint8_t>(buffer[3]));
    if (length > kMaxHandshake || buffer.size() < 4 + length) return false;
    message.assign(buffer.data(), 4 + length);
    (void)type;
    return true;
}

std::string buildHandshake(uint8_t type, const std::string& body) {
    std::string out;
    out.push_back(static_cast<char>(type));
    appendU24(out, static_cast<uint32_t>(body.size()));
    out += body;
    return out;
}

bool readNextHandshake(TLSConnection& conn, int timeoutMs, std::string& message,
                       std::string& error, std::string& plaintextApp) {
    while (true) {
        if (parseHandshakeList(conn.hsBuffer, message)) {
            conn.hsBuffer.erase(0, message.size());
            return true;
        }
        if (conn.hsBuffer.size() > kMaxHandshake + 4) {
            error = "TLS handshake message exceeds bounds";
            return false;
        }
        uint8_t outerType = 0;
        std::string payload;
        if (!recvRecord(conn.fd, outerType, payload, timeoutMs, error)) return false;
        if (outerType == 20) continue;
        if (outerType == 21) {
            uint8_t desc = payload.size() >= 2 ? static_cast<uint8_t>(payload[1]) : 80;
            error = alertMessage(desc);
            return false;
        }
        if (outerType == 22) {
            conn.hsBuffer += payload;
            if (conn.hsBuffer.size() > kMaxHandshake) {
                error = "TLS handshake buffer overflow";
                return false;
            }
            continue;
        }
        if (outerType != 23) {
            error = "Unexpected TLS record type during handshake";
            return false;
        }
        std::string plain;
        uint8_t innerType = 0;
        if (!decryptIncoming(conn, payload, plain, innerType, timeoutMs, error)) return false;
        if (innerType == 22) {
            conn.hsBuffer += plain;
            if (conn.hsBuffer.size() > kMaxHandshake) {
                error = "TLS handshake buffer overflow";
                return false;
            }
        } else if (innerType == 23) {
            plaintextApp += plain;
        } else if (innerType == 21) {
            uint8_t desc = plain.size() >= 2 ? static_cast<uint8_t>(plain[1]) : 80;
            error = alertMessage(desc);
            return false;
        } else if (innerType == 20) {
            // Ignore middlebox compatibility CCS.
        } else {
            error = "Unexpected TLS inner content type";
            return false;
        }
    }
}

void appendExtension(std::string& extensions, uint16_t type, const std::string& data) {
    appendU16(extensions, type);
    appendU16(extensions, static_cast<uint16_t>(data.size()));
    extensions += data;
}

bool splitExtensions(const std::string& data, std::vector<std::pair<uint16_t, std::string>>& out) {
    BinReader r(data);
    while (r.remaining() > 0) {
        uint16_t type = 0, length = 0;
        std::string value;
        if (!r.u16(type) || !r.u16(length) || !r.bytes(length, value)) return false;
        out.emplace_back(type, std::move(value));
    }
    return true;
}

std::string buildCertificateMessage(const std::vector<std::string>& chainDer) {
    std::string body;
    body.push_back('\0');
    std::string list;
    for (const std::string& cert : chainDer) {
        if (cert.empty() || cert.size() > kMaxCertificate) continue;
        appendU24(list, static_cast<uint32_t>(cert.size()));
        list += cert;
        appendU16(list, 0);
    }
    appendU24(body, static_cast<uint32_t>(list.size()));
    body += list;
    return buildHandshake(11, body);
}

bool parseCertificateMessage(const std::string& msg, std::vector<std::string>& chain,
                             std::string& error) {
    if (msg.size() < 8 || static_cast<uint8_t>(msg[0]) != 11) {
        error = "Malformed TLS Certificate message";
        return false;
    }
    BinReader r(msg);
    uint8_t type = 0;
    uint32_t length = 0;
    if (!r.u8(type) || !r.u24(length) || length != msg.size() - 4) {
        error = "Downlevel TLS Certificate message header";
        return false;
    }
    uint8_t contextLen = 0;
    if (!r.u8(contextLen) || contextLen != 0) {
        error = "Unsupported TLS certificate request context";
        return false;
    }
    uint32_t listLen = 0;
    if (!r.u24(listLen) || listLen != r.remaining() || listLen > kMaxCertificate * 4) {
        error = "Malformed TLS certificate list length";
        return false;
    }
    chain.clear();
    while (r.remaining() > 0) {
        uint32_t certLen = 0;
        std::string cert;
        if (!r.u24(certLen) || certLen == 0 || certLen > kMaxCertificate || !r.bytes(certLen, cert)) {
            error = "Malformed TLS certificate entry length=" + std::to_string(certLen) +
                    " remaining=" + std::to_string(r.remaining()) +
                    " msg=" + std::to_string(msg.size()) +
                    " list=" + std::to_string(listLen);
            return false;
        }
        uint16_t entryExtLen = 0;
        if (!r.u16(entryExtLen) || !r.skip(entryExtLen)) {
            error = "Malformed TLS certificate entry extensions";
            return false;
        }
        chain.push_back(std::move(cert));
    }
    return !chain.empty();
}

bool signatureSchemeFor(const std::string& alg, uint16_t& scheme) {
    if (alg == "p256-sha256") {
        scheme = 0x0403;
        return true;
    }
    if (alg == "ed25519") {
        scheme = 0x0807;
        return true;
    }
    return false;
}

std::string algorithmForScheme(uint16_t scheme) {
    if (scheme == 0x0403) return "p256-sha256";
    if (scheme == 0x0807) return "ed25519";
    return "";
}

bool parseClientHello(const std::string& msg, std::string& sessionId, std::string& keyShare,
                      std::string& sni, std::vector<std::string>& alpn,
                      std::vector<uint16_t>& sigSchemes, std::string& error) {
    if (msg.size() < 4 || static_cast<uint8_t>(msg[0]) != 1) {
        error = "Malformed TLS ClientHello";
        return false;
    }
    BinReader r(msg);
    uint8_t type = 0;
    uint16_t legacyVersion = 0;
    std::string random;
    uint32_t length = 0;
    if (!r.u8(type) || !r.u24(length) || length != msg.size() - 4) {
        error = "Truncated TLS ClientHello header";
        return false;
    }
    if (!r.u16(legacyVersion) || !r.bytes(32, random)) {
        error = "Truncated TLS ClientHello body";
        return false;
    }
    if (legacyVersion != 0x0303) {
        error = "Unsupported TLS ClientHello legacy version";
        return false;
    }
    sessionId.clear();
    uint8_t sidLen = 0;
    if (!r.u8(sidLen) || sidLen > 32 || !r.bytes(sidLen, sessionId)) {
        error = "Invalid TLS ClientHello session id";
        return false;
    }
    uint16_t cipherLen = 0;
    if (!r.u16(cipherLen) || cipherLen < 2 || (cipherLen & 1u) != 0) {
        error = "Invalid TLS ClientHello cipher list";
        return false;
    }
    bool hasSuite = false;
    for (uint16_t i = 0; i < cipherLen; i += 2) {
        uint16_t suite = 0;
        if (!r.u16(suite)) return false;
        if (suite == 0x1303) hasSuite = true;
    }
    if (!hasSuite) {
        error = "TLS client does not offer TLS_CHACHA20_POLY1305_SHA256";
        return false;
    }
    uint8_t compLen = 0;
    if (!r.u8(compLen) || compLen < 1) {
        error = "Invalid TLS ClientHello compression methods";
        return false;
    }
    bool hasNullComp = false;
    for (uint8_t i = 0; i < compLen; ++i) {
        uint8_t m = 0;
        if (!r.u8(m)) return false;
        if (m == 0) hasNullComp = true;
    }
    if (!hasNullComp) {
        error = "TLS client does not support null compression";
        return false;
    }
    if (r.remaining() == 0) {
        error = "TLS ClientHello is missing extensions";
        return false;
    }
    uint16_t extLen = 0;
    std::string extBytes;
    if (!r.u16(extLen) || !r.bytes(extLen, extBytes) || r.remaining() != 0) {
        error = "Malformed TLS ClientHello extensions";
        return false;
    }
    std::vector<std::pair<uint16_t, std::string>> exts;
    if (!splitExtensions(extBytes, exts)) {
        error = "Malformed TLS ClientHello extension list";
        return false;
    }
    bool supports13 = false;
    bool hasKeyShare = false;
    for (const auto& [etype, evalue] : exts) {
        if (etype == 0x002b) {
            uint8_t listLen = 0;
            BinReader vr(evalue);
            if (!vr.u8(listLen) || listLen < 2 || (listLen & 1u) != 0) return false;
            for (uint8_t i = 0; i < listLen; i += 2) {
                uint16_t version = 0;
                if (!vr.u16(version)) return false;
                if (version == 0x0304) supports13 = true;
            }
            if (vr.remaining() != 0) return false;
        } else if (etype == 0x0033) {
            BinReader kr(evalue);
            uint16_t listLen = 0;
            if (!kr.u16(listLen) || listLen != kr.remaining()) return false;
            while (kr.remaining() > 0) {
                uint16_t group = 0, keyLen = 0;
                std::string key;
                if (!kr.u16(group) || !kr.u16(keyLen) || !kr.bytes(keyLen, key)) return false;
                if (group == 0x001d) {
                    if (key.size() != 32) {
                        error = "Invalid X25519 key share length";
                        return false;
                    }
                    keyShare = key;
                    hasKeyShare = true;
                }
            }
        } else if (etype == 0x0000) {
            BinReader sr(evalue);
            uint16_t listLen = 0;
            if (!sr.u16(listLen) || listLen != sr.remaining() || listLen > 512) return false;
            while (sr.remaining() > 0) {
                uint8_t nameType = 0;
                uint16_t nameLen = 0;
                std::string name;
                if (!sr.u8(nameType) || !sr.u16(nameLen) || !sr.bytes(nameLen, name)) return false;
                if (nameType == 0) {
                    if (name.empty() || name.size() > 255) return false;
                    sni = name;
                    break;
                }
            }
        } else if (etype == 0x000d) {
            BinReader sr(evalue);
            uint16_t listLen = 0;
            if (!sr.u16(listLen) || listLen != sr.remaining() || (listLen & 1u) != 0) return false;
            while (sr.remaining() > 0) {
                uint16_t scheme = 0;
                if (!sr.u16(scheme)) return false;
                sigSchemes.push_back(scheme);
            }
        } else if (etype == 0x0010) {
            BinReader ar(evalue);
            uint16_t listLen = 0;
            if (!ar.u16(listLen) || listLen != ar.remaining() || listLen > 4096) return false;
            while (ar.remaining() > 0) {
                uint8_t len = 0;
                std::string proto;
                if (!ar.u8(len) || len == 0 || !ar.bytes(len, proto)) return false;
                alpn.push_back(std::move(proto));
            }
        }
    }
    if (!supports13) {
        error = "TLS client does not support TLS 1.3";
        return false;
    }
    if (!hasKeyShare) {
        error = "TLS client did not offer X25519 key share";
        return false;
    }
    return true;
}

bool parseServerHello(const std::string& msg, std::string& keyShare, std::string& error) {
    if (msg.size() < 4 || static_cast<uint8_t>(msg[0]) != 2) {
        error = "Malformed TLS ServerHello";
        return false;
    }
    BinReader r(msg);
    uint8_t type = 0;
    uint32_t length = 0;
    uint16_t legacyVersion = 0;
    std::string random;
    if (!r.u8(type) || !r.u24(length) || length != msg.size() - 4 ||
        !r.u16(legacyVersion) || !r.bytes(32, random)) {
        error = "Truncated TLS ServerHello";
        return false;
    }
    uint8_t sidLen = 0;
    std::string sid;
    if (!r.u8(sidLen) || sidLen > 32 || !r.bytes(sidLen, sid)) {
        error = "Invalid TLS ServerHello session id";
        return false;
    }
    uint16_t cipher = 0;
    uint8_t comp = 0;
    if (!r.u16(cipher) || cipher != 0x1303 || !r.u8(comp) || comp != 0) {
        error = "TLS server selected an unsupported cipher suite";
        return false;
    }
    uint16_t extLen = 0;
    std::string extBytes;
    if (!r.u16(extLen) || !r.bytes(extLen, extBytes) || r.remaining() != 0) {
        error = "Malformed TLS ServerHello extensions";
        return false;
    }
    std::vector<std::pair<uint16_t, std::string>> exts;
    if (!splitExtensions(extBytes, exts)) return false;
    bool versionOk = false;
    bool shareOk = false;
    for (const auto& [etype, evalue] : exts) {
        if (etype == 0x002b) {
            BinReader vr(evalue);
            uint16_t version = 0;
            if (!vr.u16(version) || version != 0x0304 || vr.remaining() != 0) {
                error = "TLS server did not select TLS 1.3";
                return false;
            }
            versionOk = true;
        } else if (etype == 0x0033) {
            BinReader kr(evalue);
            uint16_t group = 0, keyLen = 0;
            if (!kr.u16(group) || !kr.u16(keyLen) || group != 0x001d || keyLen != 32 ||
                !kr.bytes(keyLen, keyShare) || kr.remaining() != 0) {
                error = "TLS server returned an invalid X25519 key share";
                return false;
            }
            shareOk = true;
        }
    }
    if (!versionOk || !shareOk) {
        error = "TLS ServerHello is missing mandatory TLS 1.3 extensions";
        return false;
    }
    return true;
}

bool parseServerExtensions(const std::string& msg, std::string& alpn, std::string& error) {
    BinReader r(msg);
    uint8_t type = 0;
    uint32_t length = 0;
    if (!r.u8(type) || !r.u24(length) || length != msg.size() - 4 || type != 8) {
        error = "Malformed TLS EncryptedExtensions";
        return false;
    }
    uint16_t extLen = 0;
    std::string extBytes;
    if (!r.u16(extLen) || !r.bytes(extLen, extBytes) || r.remaining() != 0) {
        error = "Malformed TLS EncryptedExtensions list";
        return false;
    }
    std::vector<std::pair<uint16_t, std::string>> exts;
    if (!splitExtensions(extBytes, exts)) return false;
    for (const auto& [etype, evalue] : exts) {
        if (etype == 0x0010) {
            BinReader ar(evalue);
            uint16_t listLen = 0;
            uint8_t protoLen = 0;
            if (!ar.u16(listLen) || listLen != ar.remaining() || !ar.u8(protoLen) ||
                !ar.bytes(protoLen, alpn) || ar.remaining() != 0) {
                error = "Malformed TLS ALPN extension";
                return false;
            }
        }
    }
    return true;
}

bool verifyCertificateVerify(const std::string& msg, const X509Certificate& leaf,
                             const std::string& transcript, std::string& error) {
    BinReader r(msg);
    uint8_t type = 0;
    uint32_t length = 0;
    uint16_t scheme = 0, sigLen = 0;
    std::string sig;
    if (!r.u8(type) || !r.u24(length) || type != 15 || length != msg.size() - 4 ||
        !r.u16(scheme) || !r.u16(sigLen) || !r.bytes(sigLen, sig) || r.remaining() != 0) {
        error = "Malformed TLS CertificateVerify";
        return false;
    }
    std::string algorithm = algorithmForScheme(scheme);
    std::string expectedAlgorithm = leaf.publicKeyAlgorithm == "p256" ? "p256-sha256"
                                                                      : leaf.publicKeyAlgorithm;
    if (algorithm.empty() || algorithm != expectedAlgorithm) {
        error = "TLS CertificateVerify scheme does not match certificate key";
        return false;
    }
    std::string content(64, ' ');
    content += "TLS 1.3, server CertificateVerify";
    content.push_back('\0');
    content += transcriptHash(transcript);
    if (!cryptoSignatureVerify(algorithm, leaf.publicKey, content, sig)) {
        error = "TLS CertificateVerify signature verification failed";
        return false;
    }
    return true;
}

int connectTcp(const std::string& host, int port, int timeoutMs, std::string& error) {
    std::vector<ResolvedEndpoint> endpoints = resolveHostAddresses(host, port, false);
    if (endpoints.empty()) {
        error = "Cannot resolve TLS host";
        return -1;
    }
    int fd = -1;
    for (const ResolvedEndpoint& endpoint : endpoints) {
        fd = ::socket(endpoint.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        int nodelay = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        int flags = ::fcntl(fd, F_GETFL, 0);
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = ::connect(fd, reinterpret_cast<const sockaddr*>(&endpoint.address), endpoint.length);
        if (rc != 0 && errno == EINPROGRESS) {
            pollfd pfd{fd, POLLOUT, 0};
            int ready = ::poll(&pfd, 1, timeoutMs);
            int err = 0;
            socklen_t errLen = sizeof(err);
            if (ready > 0 && ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &errLen) == 0 && err == 0) {
                rc = 0;
            } else {
                rc = -1;
            }
        }
        ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
        if (rc == 0) break;
        ::close(fd);
        fd = -1;
    }
    if (fd < 0) error = "TLS TCP connection failed";
    return fd;
}

std::string trimAscii(const std::string& s) {
    size_t begin = 0, end = s.size();
    while (begin < end && (s[begin] == ' ' || s[begin] == '\t' || s[begin] == '\r' || s[begin] == '\n')) ++begin;
    while (end > begin && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) --end;
    return s.substr(begin, end - begin);
}

bool loadPemBlocks(const std::string& path, const std::string& label,
                   std::vector<std::string>& out, std::string& error) {
    std::string text;
    if (!nevaarize::stdio_io::readFile(path, text)) {
        error = "Cannot read PEM file";
        return false;
    }
    std::string beginMarker = "-----BEGIN " + label + "-----";
    std::string endMarker = "-----END " + label + "-----";
    size_t pos = 0;
    while (true) {
        size_t begin = text.find(beginMarker, pos);
        if (begin == std::string::npos) break;
        begin += beginMarker.size();
        size_t end = text.find(endMarker, begin);
        if (end == std::string::npos) {
            error = "Unterminated PEM block";
            return false;
        }
        std::string body = text.substr(begin, end - begin);
        std::string cleaned;
        for (char c : body) {
            if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
            cleaned.push_back(c);
        }
        std::string decoded;
        if (!base64Decode(cleaned, decoded) || decoded.empty()) {
            error = "Invalid PEM base64";
            return false;
        }
        out.push_back(std::move(decoded));
        pos = end + endMarker.size();
    }
    if (out.empty()) {
        error = "PEM block not found";
        return false;
    }
    return true;
}

} // namespace

std::vector<std::string> tlsLoadCertificates(const std::string& path, std::string& error) {
    std::vector<std::string> out;
    loadPemBlocks(path, "CERTIFICATE", out, error);
    return out;
}

std::string tlsLoadPrivateKey(const std::string& path, std::string& error) {
    std::vector<std::string> blocks;
    if (loadPemBlocks(path, "PRIVATE KEY", blocks, error) && !blocks.empty()) {
        std::string key;
        if (parseP256PrivateKey(blocks[0], key)) return key;
        error = "Unsupported private key format";
        return "";
    }
    error.clear();
    blocks.clear();
    if (loadPemBlocks(path, "EC PRIVATE KEY", blocks, error) && !blocks.empty()) {
        std::string key;
        if (parseP256PrivateKey(blocks[0], key)) return key;
        error = "Unsupported EC private key";
        return "";
    }
    return "";
}

bool tlsConnect(TLSConnection& conn, const std::string& host, int port, const TLSConfig& config,
                std::string& error) {
    conn = TLSConnection{};
    conn.fd = connectTcp(host, port, config.timeoutMs, error);
    if (conn.fd < 0) return false;
    std::string serverName = config.serverName.empty() ? host : config.serverName;
    std::string clientPriv = randomBytes(32);
    std::string clientPub = x25519PublicKey(clientPriv);
    std::string helloBody;
    appendU16(helloBody, 0x0303);
    helloBody += randomBytes(32);
    helloBody.push_back('\0');
    appendU16(helloBody, 2);
    appendU16(helloBody, 0x1303);
    helloBody.push_back('\1');
    helloBody.push_back('\0');
    std::string extensions;
    if (!serverName.empty()) {
        std::string nameList;
        nameList.push_back('\0');
        appendU16(nameList, static_cast<uint16_t>(serverName.size()));
        nameList += serverName;
        std::string sniData;
        appendU16(sniData, static_cast<uint16_t>(nameList.size()));
        sniData += nameList;
        appendExtension(extensions, 0x0000, sniData);
    }
    std::string groups;
    appendU16(groups, 2);
    appendU16(groups, 0x001d);
    appendExtension(extensions, 0x000a, groups);
    std::string sigs;
    appendU16(sigs, 4);
    appendU16(sigs, 0x0403);
    appendU16(sigs, 0x0807);
    appendExtension(extensions, 0x000d, sigs);
    std::string versions;
    versions.push_back('\2');
    appendU16(versions, 0x0304);
    appendExtension(extensions, 0x002b, versions);
    std::string shares;
    appendU16(shares, 36);
    appendU16(shares, 0x001d);
    appendU16(shares, 32);
    shares += clientPub;
    appendExtension(extensions, 0x0033, shares);
    if (!config.alpn.empty()) {
        std::string protocols;
        for (const std::string& p : config.alpn) {
            if (p.empty() || p.size() > 255) {
                error = "Invalid TLS ALPN protocol";
                return false;
            }
            protocols.push_back(static_cast<char>(p.size()));
            protocols += p;
        }
        std::string alpnData;
        appendU16(alpnData, static_cast<uint16_t>(protocols.size()));
        alpnData += protocols;
        appendExtension(extensions, 0x0010, alpnData);
    }
    appendU16(helloBody, static_cast<uint16_t>(extensions.size()));
    helloBody += extensions;
    std::string helloMsg = buildHandshake(1, helloBody);
    std::string transcript = helloMsg;
    if (!sendPlainRecord(conn.fd, 22, helloMsg, 0x0301, config.timeoutMs, error)) return false;

    std::string serverHelloMsg;
    while (serverHelloMsg.empty()) {
        uint8_t outerType = 0;
        std::string payload;
        if (!recvRecord(conn.fd, outerType, payload, config.timeoutMs, error)) return false;
        if (outerType == 20) continue;
        if (outerType == 21) {
            sendAlert(conn.fd, 80, config.timeoutMs);
            error = "TLS server sent alert before ServerHello";
            return false;
        }
        if (outerType != 22) {
            error = "Expected plaintext TLS ServerHello";
            return false;
        }
        conn.hsBuffer += payload;
        if (conn.hsBuffer.size() > kMaxHandshake) {
            error = "TLS handshake buffer overflow";
            return false;
        }
        if (parseHandshakeList(conn.hsBuffer, serverHelloMsg)) {
            conn.hsBuffer.erase(0, serverHelloMsg.size());
            break;
        }
    }
    std::string serverPub;
    if (!parseServerHello(serverHelloMsg, serverPub, error)) {
        sendAlert(conn.fd, 47, config.timeoutMs);
        return false;
    }
    transcript += serverHelloMsg;
    std::string shared = x25519SharedSecret(clientPriv, serverPub);
    bool allZero = true;
    for (unsigned char c : shared) if (c != 0) allZero = false;
    if (allZero) {
        error = "TLS X25519 shared secret is all zero";
        return false;
    }
    std::string clientHs, serverHs;
    deriveHandshakeSecrets(shared, transcript, clientHs, serverHs);
    conn.readKey = trafficKey(serverHs);
    conn.readIv = trafficIv(serverHs);
    conn.writeKey = trafficKey(clientHs);
    conn.writeIv = trafficIv(clientHs);
    conn.readSeq = 0;
    conn.writeSeq = 0;

    std::string pendingApp;
    std::string eeMsg, certMsg, cvMsg, finishedMsg;
    if (!readNextHandshake(conn, config.timeoutMs, eeMsg, error, pendingApp) ||
        !parseServerExtensions(eeMsg, conn.alpn, error) ||
        !readNextHandshake(conn, config.timeoutMs, certMsg, error, pendingApp)) {
        if (!error.empty()) sendAlert(conn.fd, 50, config.timeoutMs);
        return false;
    }
    transcript += eeMsg;
    std::vector<std::string> chain;
    if (!parseCertificateMessage(certMsg, chain, error)) {
        sendAlert(conn.fd, 42, config.timeoutMs);
        return false;
    }
    transcript += certMsg;
    if (config.rootsDer.empty()) {
        error = "TLS root CA bundle is required";
        sendAlert(conn.fd, 48, config.timeoutMs);
        return false;
    }
    std::string verifyError;
    if (!x509VerifyChain(chain, config.rootsDer, serverName, static_cast<int64_t>(std::time(nullptr)),
                         verifyError)) {
        error = "TLS certificate verification failed: " + verifyError;
        sendAlert(conn.fd, 48, config.timeoutMs);
        return false;
    }
    X509Certificate leaf;
    if (!x509Parse(chain[0], leaf, verifyError)) {
        error = "TLS leaf certificate parse failed: " + verifyError;
        sendAlert(conn.fd, 42, config.timeoutMs);
        return false;
    }
    if (!readNextHandshake(conn, config.timeoutMs, cvMsg, error, pendingApp) ||
        !verifyCertificateVerify(cvMsg, leaf, transcript, error)) {
        if (!error.empty()) sendAlert(conn.fd, 51, config.timeoutMs);
        return false;
    }
    transcript += cvMsg;
    if (!readNextHandshake(conn, config.timeoutMs, finishedMsg, error, pendingApp)) return false;
    {
        BinReader fr(finishedMsg);
        uint8_t ftype = 0;
        uint32_t flen = 0;
        std::string verifyData;
        if (!fr.u8(ftype) || !fr.u24(flen) || ftype != 20 || flen != 32 ||
            !fr.bytes(32, verifyData) || fr.remaining() != 0) {
            error = "Malformed TLS server Finished";
            return false;
        }
        std::string finishedKey = expandLabel(serverHs, "finished", "", 32);
        std::string expected = hmacSha256Raw(finishedKey, transcriptHash(transcript));
        if (!constantTimeEqual(verifyData, expected)) {
            error = "TLS server Finished verification failed";
            sendAlert(conn.fd, 51, config.timeoutMs);
            return false;
        }
    }
    transcript += finishedMsg;
    AppSecrets app = deriveApplicationSecrets(shared, transcript);
    std::string clientFinishedKey = expandLabel(clientHs, "finished", "", 32);
    std::string clientVerify = hmacSha256Raw(clientFinishedKey, transcriptHash(transcript));
    std::string clientFinished = buildHandshake(20, clientVerify);
    transcript += clientFinished;
    if (!sendEncrypted(conn, 22, clientFinished, config.timeoutMs, error)) return false;
    conn.readKey = trafficKey(app.serverSecret);
    conn.readIv = trafficIv(app.serverSecret);
    conn.writeKey = trafficKey(app.clientSecret);
    conn.writeIv = trafficIv(app.clientSecret);
    conn.readSeq = 0;
    conn.writeSeq = 0;
    conn.pendingApp = pendingApp;
    conn.established = true;
    conn.peerHost = serverName;
    return true;
}

bool tlsAccept(TLSConnection& conn, int acceptedFd, const TLSConfig& config, std::string& error) {
    conn = TLSConnection{};
    conn.fd = acceptedFd;
    conn.isServer = true;
    if (config.chainDer.empty() || config.privateKey32.size() != 32) {
        error = "TLS server requires certificate chain and P-256 private key";
        return false;
    }
    std::string clientHello;
    while (clientHello.empty()) {
        uint8_t outerType = 0;
        std::string payload;
        if (!recvRecord(conn.fd, outerType, payload, config.timeoutMs, error)) return false;
        if (outerType == 20) continue;
        if (outerType == 21) {
            error = "TLS client sent alert before ClientHello";
            return false;
        }
        if (outerType != 22) {
            error = "Expected plaintext TLS ClientHello";
            return false;
        }
        conn.hsBuffer += payload;
        if (conn.hsBuffer.size() > kMaxHandshake) {
            error = "TLS handshake buffer overflow";
            return false;
        }
        if (parseHandshakeList(conn.hsBuffer, clientHello)) {
            conn.hsBuffer.erase(0, clientHello.size());
            break;
        }
    }
    std::string sessionId, clientShare, sni;
    std::vector<std::string> clientAlpn;
    std::vector<uint16_t> sigSchemes;
    if (!parseClientHello(clientHello, sessionId, clientShare, sni, clientAlpn, sigSchemes, error)) {
        sendAlert(conn.fd, 50, config.timeoutMs);
        return false;
    }
    std::string transcript = clientHello;
    std::string serverPriv = randomBytes(32);
    std::string serverPub = x25519PublicKey(serverPriv);
    std::string shared = x25519SharedSecret(serverPriv, clientShare);
    bool allZero = true;
    for (unsigned char c : shared) if (c != 0) allZero = false;
    if (allZero) {
        error = "TLS X25519 shared secret is all zero";
        sendAlert(conn.fd, 47, config.timeoutMs);
        return false;
    }
    std::string helloBody;
    appendU16(helloBody, 0x0303);
    helloBody += randomBytes(32);
    helloBody.push_back(static_cast<char>(sessionId.size()));
    helloBody += sessionId;
    appendU16(helloBody, 0x1303);
    helloBody.push_back('\0');
    std::string exts;
    std::string versions;
    appendU16(versions, 0x0304);
    appendExtension(exts, 0x002b, versions);
    std::string share;
    appendU16(share, 0x001d);
    appendU16(share, 32);
    share += serverPub;
    appendExtension(exts, 0x0033, share);
    appendU16(helloBody, static_cast<uint16_t>(exts.size()));
    helloBody += exts;
    std::string serverHello = buildHandshake(2, helloBody);
    transcript += serverHello;
    if (!sendPlainRecord(conn.fd, 22, serverHello, 0x0303, config.timeoutMs, error)) return false;
    std::string clientHs, serverHs;
    deriveHandshakeSecrets(shared, transcript, clientHs, serverHs);
    conn.readKey = trafficKey(clientHs);
    conn.readIv = trafficIv(clientHs);
    conn.writeKey = trafficKey(serverHs);
    conn.writeIv = trafficIv(serverHs);
    conn.readSeq = 0;
    conn.writeSeq = 0;

    for (const std::string& proto : clientAlpn) {
        for (const std::string& wanted : config.alpn) {
            if (proto == wanted) {
                conn.alpn = proto;
                break;
            }
        }
        if (!conn.alpn.empty()) break;
    }
    if (!config.alpn.empty() && conn.alpn.empty()) {
        error = "TLS ALPN negotiation failed";
        sendAlert(conn.fd, 120, config.timeoutMs);
        return false;
    }
    std::string eeExts;
    if (!conn.alpn.empty()) {
        std::string protocol;
        protocol.push_back(static_cast<char>(conn.alpn.size()));
        protocol += conn.alpn;
        std::string alpnData;
        appendU16(alpnData, static_cast<uint16_t>(protocol.size()));
        alpnData += protocol;
        appendExtension(eeExts, 0x0010, alpnData);
    }
    std::string eeBody;
    appendU16(eeBody, static_cast<uint16_t>(eeExts.size()));
    eeBody += eeExts;
    std::string eeMsg = buildHandshake(8, eeBody);
    transcript += eeMsg;
    if (!sendEncrypted(conn, 22, eeMsg, config.timeoutMs, error)) return false;

    std::string certMsg = buildCertificateMessage(config.chainDer);
    if (certMsg.size() < 8) {
        error = "TLS certificate chain is empty";
        return false;
    }
    transcript += certMsg;
    if (!sendEncrypted(conn, 22, certMsg, config.timeoutMs, error)) return false;

    X509Certificate leaf;
    std::string parseError;
    if (!x509Parse(config.chainDer[0], leaf, parseError)) {
        error = "TLS server certificate parse failed: " + parseError;
        return false;
    }
    std::string cvContent(64, ' ');
    cvContent += "TLS 1.3, server CertificateVerify";
    cvContent.push_back('\0');
    cvContent += transcriptHash(transcript);
    std::string signature;
    std::string leafSignatureAlgorithm = leaf.publicKeyAlgorithm == "p256" ? "p256-sha256"
                                                                           : leaf.publicKeyAlgorithm;
    try {
        signature = cryptoSignatureSign(leafSignatureAlgorithm, config.privateKey32, cvContent);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    uint16_t scheme = 0;
    if (!signatureSchemeFor(leafSignatureAlgorithm, scheme)) {
        error = "Unsupported TLS server private key algorithm";
        return false;
    }
    std::string cvBody;
    appendU16(cvBody, scheme);
    appendU16(cvBody, static_cast<uint16_t>(signature.size()));
    cvBody += signature;
    std::string cvMsg = buildHandshake(15, cvBody);
    transcript += cvMsg;
    if (!sendEncrypted(conn, 22, cvMsg, config.timeoutMs, error)) return false;

    std::string serverFinishedKey = expandLabel(serverHs, "finished", "", 32);
    std::string serverVerify = hmacSha256Raw(serverFinishedKey, transcriptHash(transcript));
    std::string serverFinished = buildHandshake(20, serverVerify);
    transcript += serverFinished;
    if (!sendEncrypted(conn, 22, serverFinished, config.timeoutMs, error)) return false;
    AppSecrets app = deriveApplicationSecrets(shared, transcript);

    std::string clientFinished;
    std::string pendingApp;
    if (!readNextHandshake(conn, config.timeoutMs, clientFinished, error, pendingApp)) return false;
    {
        BinReader fr(clientFinished);
        uint8_t ftype = 0;
        uint32_t flen = 0;
        std::string verifyData;
        if (!fr.u8(ftype) || !fr.u24(flen) || ftype != 20 || flen != 32 ||
            !fr.bytes(32, verifyData) || fr.remaining() != 0) {
            error = "Malformed TLS client Finished";
            return false;
        }
        std::string finishedKey = expandLabel(clientHs, "finished", "", 32);
        std::string expected = hmacSha256Raw(finishedKey, transcriptHash(transcript));
        if (!constantTimeEqual(verifyData, expected)) {
            error = "TLS client Finished verification failed";
            sendAlert(conn.fd, 51, config.timeoutMs);
            return false;
        }
    }
    conn.readKey = trafficKey(app.clientSecret);
    conn.readIv = trafficIv(app.clientSecret);
    conn.writeKey = trafficKey(app.serverSecret);
    conn.writeIv = trafficIv(app.serverSecret);
    conn.readSeq = 0;
    conn.writeSeq = 0;
    conn.pendingApp = pendingApp;
    conn.established = true;
    conn.peerHost = sni;
    return true;
}

bool tlsWrite(TLSConnection& conn, const std::string& data, std::string& error) {
    if (!conn.established || conn.fd < 0 || conn.closed) {
        error = "TLS connection is not open";
        return false;
    }
    size_t offset = 0;
    while (offset < data.size()) {
        size_t chunk = std::min(kMaxRecordPlain, data.size() - offset);
        if (!sendEncrypted(conn, 23, data.substr(offset, chunk), 5000, error)) return false;
        offset += chunk;
    }
    return true;
}

std::string tlsRead(TLSConnection& conn, size_t maxBytes, bool& eof, std::string& error) {
    eof = false;
    if (!conn.established || conn.fd < 0 || conn.closed) {
        eof = true;
        error = "TLS connection is not open";
        return "";
    }
    if (!conn.pendingApp.empty()) {
        std::string out = conn.pendingApp.substr(0, maxBytes);
        conn.pendingApp.erase(0, out.size());
        return out;
    }
    while (true) {
        uint8_t outerType = 0;
        std::string payload;
        if (!recvRecord(conn.fd, outerType, payload, 5000, error)) {
            if (error == "TLS peer closed connection") {
                eof = true;
                error.clear();
            }
            return "";
        }
        if (outerType == 20) continue;
        if (outerType == 21) {
            uint8_t desc = payload.size() >= 2 ? static_cast<uint8_t>(payload[1]) : 80;
            if (desc == 0) {
                eof = true;
                return "";
            }
            error = alertMessage(desc);
            return "";
        }
        if (outerType != 23) {
            error = "Unexpected TLS application record type";
            return "";
        }
        std::string plain;
        uint8_t innerType = 0;
        if (!decryptIncoming(conn, payload, plain, innerType, 5000, error)) return "";
        if (innerType == 23) {
            if (plain.empty()) continue;
            std::string out = plain.substr(0, maxBytes);
            if (out.size() < plain.size()) conn.pendingApp = plain.substr(out.size());
            return out;
        }
        if (innerType == 21) {
            uint8_t desc = plain.size() >= 2 ? static_cast<uint8_t>(plain[1]) : 80;
            if (desc == 0) {
                eof = true;
                return "";
            }
            error = alertMessage(desc);
            return "";
        }
        if (innerType == 22) {
            // Post-handshake message such as NewSessionTicket or KeyUpdate; ignore bounded.
            if (plain.size() > kMaxHandshake) {
                error = "TLS post-handshake message exceeds bounds";
                return "";
            }
            if (plain.size() >= 4 && (plain[0] == 24 || plain[0] == 4 || plain[0] == 8)) continue;
            error = "Unsupported TLS post-handshake message";
            return "";
        }
        error = "Unexpected TLS inner content type";
        return "";
    }
}

void tlsClose(TLSConnection& conn) {
    if (conn.fd >= 0) {
        if (conn.established && !conn.closed) {
            std::string error;
            sendEncrypted(conn, 21, std::string("\0\0", 2), 1000, error);
        }
        ::shutdown(conn.fd, SHUT_WR);
        char drain[256];
        for (int i = 0; i < 4; ++i) {
            pollfd pfd{conn.fd, POLLIN, 0};
            int ready = ::poll(&pfd, 1, 20);
            if (ready <= 0) break;
            ssize_t n = ::recv(conn.fd, drain, sizeof(drain), MSG_DONTWAIT);
            if (n <= 0) break;
        }
        ::close(conn.fd);
    }
    conn.fd = -1;
    conn.closed = true;
    conn.established = false;
}


void tlsFuzzInput(const std::string& data) {
    if (data.size() < 4 || data.size() > 8192) return;
    std::string message;
    if (parseHandshakeList(data, message) && !message.empty()) {
        uint8_t type = static_cast<uint8_t>(message[0]);
        std::string error;
        if (type == 1) {
            std::string sessionId;
            std::string keyShare;
            std::string sni;
            std::vector<uint16_t> schemes;
            std::vector<std::string> alpn;
            parseClientHello(message, sessionId, keyShare, sni, alpn, schemes, error);
        } else if (type == 2) {
            std::string keyShare;
            parseServerHello(message, keyShare, error);
        } else if (type == 11) {
            std::vector<std::string> chain;
            parseCertificateMessage(message, chain, error);
        }
    }
    std::vector<std::pair<uint16_t, std::string>> extensions;
    splitExtensions(data, extensions);
    std::string certsError;
    std::vector<std::string> certs;
    // Exercise bounded record length and extension parsing without sockets.
    if (data.size() >= 5) {
        size_t length = (static_cast<size_t>(static_cast<uint8_t>(data[3])) << 8) |
                        static_cast<uint8_t>(data[4]);
        if (length > 0 && length <= kMaxRecordPayload && data.size() >= 5 + length) {
            (void)certs;
            (void)certsError;
        }
    }
}

} // namespace stdlib
} // namespace nevaarize
