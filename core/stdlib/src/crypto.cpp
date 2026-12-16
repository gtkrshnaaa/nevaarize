#include "crypto.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

namespace nevaarize {
namespace stdlib {

namespace {

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

inline uint32_t rotr32(uint32_t value, uint32_t bits) {
    return (value >> bits) | (value << (32 - bits));
}

void sha256Compress(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
               static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t temp1 = h + s1 + ch + kSha256K[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

int hexValue(unsigned char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

int base64Value(unsigned char ch) {
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

} // namespace

std::string cryptoRandomBytes(int64_t length) {
    if (length < 0 || length > (1ll << 20)) {
        throw std::invalid_argument("RandomBytes length must be between 0 and 1048576");
    }
    if (length == 0) return "";
    std::string out(static_cast<size_t>(length), '\0');
    size_t offset = 0;
#if defined(__linux__) && defined(SYS_getrandom)
    while (offset < out.size()) {
        long rc = ::syscall(SYS_getrandom, out.data() + offset, out.size() - offset, 0);
        if (rc > 0) {
            offset += static_cast<size_t>(rc);
            continue;
        }
        if (rc < 0 && errno == EINTR) continue;
        break;
    }
#endif
    if (offset < out.size()) {
        int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (fd < 0) throw std::runtime_error("Secure random source unavailable");
        while (offset < out.size()) {
            ssize_t n = ::read(fd, out.data() + offset, out.size() - offset);
            if (n > 0) {
                offset += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            ::close(fd);
            throw std::runtime_error("Failed to read secure random source");
        }
        ::close(fd);
    }
    return out;
}

std::string sha256Raw(const std::string& data) {
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    const auto* bytes = reinterpret_cast<const uint8_t*>(data.data());
    size_t offset = 0;
    while (offset + 64 <= data.size()) {
        sha256Compress(state, bytes + offset);
        offset += 64;
    }
    uint8_t tail[128] = {};
    size_t remainder = data.size() - offset;
    if (remainder > 0) std::memcpy(tail, bytes + offset, remainder);
    tail[remainder] = 0x80;
    size_t padded = remainder < 56 ? 64 : 128;
    uint64_t bitLength = static_cast<uint64_t>(data.size()) * 8ULL;
    for (int i = 0; i < 8; ++i) {
        tail[padded - 1 - i] = static_cast<uint8_t>(bitLength >> (i * 8));
    }
    sha256Compress(state, tail);
    if (padded == 128) sha256Compress(state, tail + 64);
    std::string out(32, '\0');
    for (int i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<char>((state[i] >> 24) & 0xFF);
        out[i * 4 + 1] = static_cast<char>((state[i] >> 16) & 0xFF);
        out[i * 4 + 2] = static_cast<char>((state[i] >> 8) & 0xFF);
        out[i * 4 + 3] = static_cast<char>(state[i] & 0xFF);
    }
    return out;
}

std::string sha256Hex(const std::string& data) {
    return hexEncode(sha256Raw(data));
}

std::string hmacSha256Raw(const std::string& key, const std::string& message) {
    uint8_t keyBlock[64] = {};
    if (key.size() > 64) {
        std::string digest = sha256Raw(key);
        std::memcpy(keyBlock, digest.data(), digest.size());
    } else if (!key.empty()) {
        std::memcpy(keyBlock, key.data(), key.size());
    }
    std::string inner;
    inner.resize(64 + message.size());
    for (int i = 0; i < 64; ++i) inner[i] = static_cast<char>(keyBlock[i] ^ 0x36);
    if (!message.empty()) std::memcpy(inner.data() + 64, message.data(), message.size());
    std::string innerDigest = sha256Raw(inner);
    std::string outer;
    outer.resize(64 + innerDigest.size());
    for (int i = 0; i < 64; ++i) outer[i] = static_cast<char>(keyBlock[i] ^ 0x5c);
    std::memcpy(outer.data() + 64, innerDigest.data(), innerDigest.size());
    return sha256Raw(outer);
}

std::string hmacSha256Hex(const std::string& key, const std::string& message) {
    return hexEncode(hmacSha256Raw(key, message));
}

std::string pbkdf2HmacSha256Raw(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length) {
    if (iterations < 1 || iterations > 2000000) {
        throw std::invalid_argument("PBKDF2 iterations must be between 1 and 2000000");
    }
    if (length < 0 || length > 1024) {
        throw std::invalid_argument("PBKDF2 derived length must be between 0 and 1024");
    }
    if (length == 0) return "";
    uint32_t blocks = static_cast<uint32_t>((length + 31) / 32);
    std::string output;
    output.reserve(static_cast<size_t>(blocks) * 32);
    for (uint32_t block = 1; block <= blocks; ++block) {
        std::string saltBlock = salt;
        saltBlock.push_back(static_cast<char>((block >> 24) & 0xFF));
        saltBlock.push_back(static_cast<char>((block >> 16) & 0xFF));
        saltBlock.push_back(static_cast<char>((block >> 8) & 0xFF));
        saltBlock.push_back(static_cast<char>(block & 0xFF));
        std::string u = hmacSha256Raw(password, saltBlock);
        std::string t = u;
        for (int64_t iteration = 1; iteration < iterations; ++iteration) {
            u = hmacSha256Raw(password, u);
            for (size_t i = 0; i < t.size() && i < u.size(); ++i) {
                t[i] = static_cast<char>(static_cast<unsigned char>(t[i]) ^
                                         static_cast<unsigned char>(u[i]));
            }
        }
        output.append(t);
    }
    output.resize(static_cast<size_t>(length));
    return output;
}

std::string pbkdf2HmacSha256Hex(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length) {
    return hexEncode(pbkdf2HmacSha256Raw(password, salt, iterations, length));
}

bool constantTimeEqual(const std::string& a, const std::string& b) {
    size_t maxLen = std::max(a.size(), b.size());
    unsigned int diff = (a.size() == b.size()) ? 0u : 1u;
    for (size_t i = 0; i < maxLen; ++i) {
        unsigned char left = i < a.size() ? static_cast<unsigned char>(a[i]) : 0u;
        unsigned char right = i < b.size() ? static_cast<unsigned char>(b[i]) : 0u;
        diff |= static_cast<unsigned int>(left ^ right);
    }
    return diff == 0u;
}

std::string hexEncode(const std::string& data) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.resize(data.size() * 2);
    for (size_t i = 0; i < data.size(); ++i) {
        unsigned char byte = static_cast<unsigned char>(data[i]);
        out[i * 2] = digits[byte >> 4];
        out[i * 2 + 1] = digits[byte & 0x0F];
    }
    return out;
}

bool hexDecode(const std::string& text, std::string& out) {
    out.clear();
    if ((text.size() & 1u) != 0) return false;
    out.resize(text.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        int hi = hexValue(static_cast<unsigned char>(text[i * 2]));
        int lo = hexValue(static_cast<unsigned char>(text[i * 2 + 1]));
        if (hi < 0 || lo < 0) {
            out.clear();
            return false;
        }
        out[i] = static_cast<char>((hi << 4) | lo);
    }
    return true;
}

std::string base64Encode(const std::string& data) {
    static const char* alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= data.size()) {
        unsigned int triple = (static_cast<unsigned int>(static_cast<unsigned char>(data[i])) << 16) |
                              (static_cast<unsigned int>(static_cast<unsigned char>(data[i + 1])) << 8) |
                              static_cast<unsigned int>(static_cast<unsigned char>(data[i + 2]));
        out.push_back(alphabet[(triple >> 18) & 0x3F]);
        out.push_back(alphabet[(triple >> 12) & 0x3F]);
        out.push_back(alphabet[(triple >> 6) & 0x3F]);
        out.push_back(alphabet[triple & 0x3F]);
        i += 3;
    }
    size_t remaining = data.size() - i;
    if (remaining == 1) {
        unsigned int value = static_cast<unsigned int>(static_cast<unsigned char>(data[i])) << 16;
        out.push_back(alphabet[(value >> 18) & 0x3F]);
        out.push_back(alphabet[(value >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (remaining == 2) {
        unsigned int value = (static_cast<unsigned int>(static_cast<unsigned char>(data[i])) << 16) |
                             (static_cast<unsigned int>(static_cast<unsigned char>(data[i + 1])) << 8);
        out.push_back(alphabet[(value >> 18) & 0x3F]);
        out.push_back(alphabet[(value >> 12) & 0x3F]);
        out.push_back(alphabet[(value >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

bool base64Decode(const std::string& text, std::string& out) {
    out.clear();
    if (text.empty()) return true;
    if ((text.size() % 4) != 0) return false;
    out.reserve((text.size() / 4) * 3);
    for (size_t i = 0; i < text.size(); i += 4) {
        unsigned char c0 = static_cast<unsigned char>(text[i]);
        unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
        unsigned char c2 = static_cast<unsigned char>(text[i + 2]);
        unsigned char c3 = static_cast<unsigned char>(text[i + 3]);
        bool lastGroup = (i + 4 == text.size());
        int v0 = base64Value(c0);
        int v1 = base64Value(c1);
        if (v0 < 0 || v1 < 0) {
            out.clear();
            return false;
        }
        if (c2 == '=') {
            if (!lastGroup || c3 != '=' || (v1 & 0x0F) != 0) {
                out.clear();
                return false;
            }
            out.push_back(static_cast<char>((v0 << 2) | (v1 >> 4)));
            continue;
        }
        int v2 = base64Value(c2);
        if (v2 < 0) {
            out.clear();
            return false;
        }
        if (c3 == '=') {
            if (!lastGroup || (v2 & 0x03) != 0) {
                out.clear();
                return false;
            }
            out.push_back(static_cast<char>((v0 << 2) | (v1 >> 4)));
            out.push_back(static_cast<char>(((v1 & 0x0F) << 4) | (v2 >> 2)));
            continue;
        }
        int v3 = base64Value(c3);
        if (v3 < 0) {
            out.clear();
            return false;
        }
        out.push_back(static_cast<char>((v0 << 2) | (v1 >> 4)));
        out.push_back(static_cast<char>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        out.push_back(static_cast<char>(((v2 & 0x03) << 6) | v3));
    }
    return true;
}

} // namespace stdlib
} // namespace nevaarize
