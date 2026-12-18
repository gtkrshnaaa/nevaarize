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

constexpr uint64_t kSha512K[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL,
    0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
    0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL,
    0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
    0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL,
    0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL,
    0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL,
    0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL,
    0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
    0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL,
    0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
    0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL,
    0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL,
    0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
    0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL,
    0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
    0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

inline uint64_t rotr64(uint64_t value, uint32_t bits) {
    return (value >> bits) | (value << (64 - bits));
}

inline uint64_t load64be(const uint8_t* data) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value = (value << 8) | data[i];
    return value;
}

inline void store64be(uint8_t* data, uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        data[i] = static_cast<uint8_t>(value >> (56 - i * 8));
    }
}

void sha512Compress(uint64_t state[8], const uint8_t block[128]) {
    uint64_t w[80];
    for (int i = 0; i < 16; ++i) w[i] = load64be(block + i * 8);
    for (int i = 16; i < 80; ++i) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint64_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 80; ++i) {
        uint64_t s1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t temp1 = h + s1 + ch + kSha512K[i] + w[i];
        uint64_t s0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t temp2 = s0 + maj;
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

inline uint32_t rotl32(uint32_t value, uint32_t bits) {
    return (value << bits) | (value >> (32 - bits));
}

inline uint32_t load32le(const uint8_t* data) {
    return static_cast<uint32_t>(data[0]) |
           (static_cast<uint32_t>(data[1]) << 8) |
           (static_cast<uint32_t>(data[2]) << 16) |
           (static_cast<uint32_t>(data[3]) << 24);
}

inline void store32le(uint8_t* data, uint32_t value) {
    data[0] = static_cast<uint8_t>(value & 0xFF);
    data[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    data[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
    data[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

inline void store64le(uint8_t* data, uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        data[i] = static_cast<uint8_t>((value >> (i * 8)) & 0xFF);
    }
}

inline void chachaQuarterRound(uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    a += b; d ^= a; d = rotl32(d, 16);
    c += d; b ^= c; b = rotl32(b, 12);
    a += b; d ^= a; d = rotl32(d, 8);
    c += d; b ^= c; b = rotl32(b, 7);
}

void chacha20Block(uint8_t out[64], const uint8_t key[32], uint32_t counter,
                   const uint8_t nonce[12]) {
    uint32_t state[16];
    state[0] = 0x61707865u;
    state[1] = 0x3320646eu;
    state[2] = 0x79622d32u;
    state[3] = 0x6b206574u;
    for (int i = 0; i < 8; ++i) state[4 + i] = load32le(key + i * 4);
    state[12] = counter;
    state[13] = load32le(nonce);
    state[14] = load32le(nonce + 4);
    state[15] = load32le(nonce + 8);
    uint32_t working[16];
    for (int i = 0; i < 16; ++i) working[i] = state[i];
    for (int round = 0; round < 10; ++round) {
        chachaQuarterRound(working[0], working[4], working[8], working[12]);
        chachaQuarterRound(working[1], working[5], working[9], working[13]);
        chachaQuarterRound(working[2], working[6], working[10], working[14]);
        chachaQuarterRound(working[3], working[7], working[11], working[15]);
        chachaQuarterRound(working[0], working[5], working[10], working[15]);
        chachaQuarterRound(working[1], working[6], working[11], working[12]);
        chachaQuarterRound(working[2], working[7], working[8], working[13]);
        chachaQuarterRound(working[3], working[4], working[9], working[14]);
    }
    for (int i = 0; i < 16; ++i) store32le(out + i * 4, working[i] + state[i]);
}

std::string chacha20Xor(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter,
                        const std::string& input) {
    std::string output(input.size(), '\0');
    uint8_t block[64];
    size_t offset = 0;
    while (offset < input.size()) {
        chacha20Block(block, key, counter++, nonce);
        size_t take = input.size() - offset < 64 ? input.size() - offset : 64;
        for (size_t i = 0; i < take; ++i) {
            output[offset + i] = static_cast<char>(
                static_cast<unsigned char>(input[offset + i]) ^ block[i]);
        }
        offset += take;
    }
    return output;
}

void poly1305Tag(uint8_t out[16], const uint8_t* message, size_t length,
                 const uint8_t key[32]) {
    constexpr uint32_t kLimbMask = 0x3ffffffu;
    uint32_t r0 = load32le(key) & kLimbMask;
    uint32_t r1 = (load32le(key + 3) >> 2) & 0x3ffff03u;
    uint32_t r2 = (load32le(key + 6) >> 4) & 0x3ffc0ffu;
    uint32_t r3 = (load32le(key + 9) >> 6) & 0x3f03fffu;
    uint32_t r4 = (load32le(key + 12) >> 8) & 0x00fffffu;
    uint32_t s1 = r1 * 5;
    uint32_t s2 = r2 * 5;
    uint32_t s3 = r3 * 5;
    uint32_t s4 = r4 * 5;
    uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;
    size_t offset = 0;
    while (offset < length) {
        uint8_t block[16] = {};
        size_t take = length - offset < 16 ? length - offset : 16;
        std::memcpy(block, message + offset, take);
        offset += take;
        if (take < 16) block[take] = 1;
        uint32_t hibit = take == 16 ? (1u << 24) : 0u;
        h0 += load32le(block) & kLimbMask;
        h1 += (load32le(block + 3) >> 2) & kLimbMask;
        h2 += (load32le(block + 6) >> 4) & kLimbMask;
        h3 += (load32le(block + 9) >> 6) & kLimbMask;
        h4 += (load32le(block + 12) >> 8) | hibit;

        uint64_t d0 = static_cast<uint64_t>(h0) * r0 +
                      static_cast<uint64_t>(h1) * s4 +
                      static_cast<uint64_t>(h2) * s3 +
                      static_cast<uint64_t>(h3) * s2 +
                      static_cast<uint64_t>(h4) * s1;
        uint64_t d1 = static_cast<uint64_t>(h0) * r1 +
                      static_cast<uint64_t>(h1) * r0 +
                      static_cast<uint64_t>(h2) * s4 +
                      static_cast<uint64_t>(h3) * s3 +
                      static_cast<uint64_t>(h4) * s2;
        uint64_t d2 = static_cast<uint64_t>(h0) * r2 +
                      static_cast<uint64_t>(h1) * r1 +
                      static_cast<uint64_t>(h2) * r0 +
                      static_cast<uint64_t>(h3) * s4 +
                      static_cast<uint64_t>(h4) * s3;
        uint64_t d3 = static_cast<uint64_t>(h0) * r3 +
                      static_cast<uint64_t>(h1) * r2 +
                      static_cast<uint64_t>(h2) * r1 +
                      static_cast<uint64_t>(h3) * r0 +
                      static_cast<uint64_t>(h4) * s4;
        uint64_t d4 = static_cast<uint64_t>(h0) * r4 +
                      static_cast<uint64_t>(h1) * r3 +
                      static_cast<uint64_t>(h2) * r2 +
                      static_cast<uint64_t>(h3) * r1 +
                      static_cast<uint64_t>(h4) * r0;
        uint64_t carry = d0 >> 26;
        h0 = static_cast<uint32_t>(d0 & kLimbMask);
        d1 += carry; carry = d1 >> 26; h1 = static_cast<uint32_t>(d1 & kLimbMask);
        d2 += carry; carry = d2 >> 26; h2 = static_cast<uint32_t>(d2 & kLimbMask);
        d3 += carry; carry = d3 >> 26; h3 = static_cast<uint32_t>(d3 & kLimbMask);
        d4 += carry; carry = d4 >> 26; h4 = static_cast<uint32_t>(d4 & kLimbMask);
        h0 += static_cast<uint32_t>(carry * 5);
        carry = h0 >> 26;
        h0 &= kLimbMask;
        h1 += static_cast<uint32_t>(carry);
    }
    uint32_t carry = h1 >> 26;
    h1 &= kLimbMask;
    h2 += carry;
    carry = h2 >> 26;
    h2 &= kLimbMask;
    h3 += carry;
    carry = h3 >> 26;
    h3 &= kLimbMask;
    h4 += carry;
    carry = h4 >> 26;
    h4 &= kLimbMask;
    h0 += carry * 5;
    carry = h0 >> 26;
    h0 &= kLimbMask;
    h1 += carry;

    uint32_t g0 = h0 + 5;
    carry = g0 >> 26;
    g0 &= kLimbMask;
    uint32_t g1 = h1 + carry;
    carry = g1 >> 26;
    g1 &= kLimbMask;
    uint32_t g2 = h2 + carry;
    carry = g2 >> 26;
    g2 &= kLimbMask;
    uint32_t g3 = h3 + carry;
    carry = g3 >> 26;
    g3 &= kLimbMask;
    uint32_t g4 = h4 + carry - (1u << 26);
    uint32_t mask = (g4 >> 31) - 1;
    g0 &= mask;
    g1 &= mask;
    g2 &= mask;
    g3 &= mask;
    g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0;
    h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3;
    h4 = (h4 & mask) | g4;

    uint32_t f0 = (h0 | (h1 << 26));
    uint32_t f1 = ((h1 >> 6) | (h2 << 20));
    uint32_t f2 = ((h2 >> 12) | (h3 << 14));
    uint32_t f3 = ((h3 >> 18) | (h4 << 8));
    uint64_t sum = static_cast<uint64_t>(f0) + load32le(key + 16);
    store32le(out, static_cast<uint32_t>(sum));
    sum = static_cast<uint64_t>(f1) + load32le(key + 20) + (sum >> 32);
    store32le(out + 4, static_cast<uint32_t>(sum));
    sum = static_cast<uint64_t>(f2) + load32le(key + 24) + (sum >> 32);
    store32le(out + 8, static_cast<uint32_t>(sum));
    sum = static_cast<uint64_t>(f3) + load32le(key + 28) + (sum >> 32);
    store32le(out + 12, static_cast<uint32_t>(sum));
}

constexpr size_t kMaxAeadPayloadBytes = 16 * 1024 * 1024;
constexpr size_t kMaxAeadAadBytes = 1024 * 1024;

void validateAeadInputs(const std::string& key, const std::string& nonce,
                        const std::string& aad) {
    if (key.size() != 32) {
        throw std::invalid_argument("ChaCha20-Poly1305 key must be 32 bytes");
    }
    if (nonce.size() != 12) {
        throw std::invalid_argument("ChaCha20-Poly1305 nonce must be 12 bytes");
    }
    if (aad.size() > kMaxAeadAadBytes) {
        throw std::invalid_argument("ChaCha20-Poly1305 AAD exceeds 1048576 bytes");
    }
}

void computeAeadTag(uint8_t tag[16], const uint8_t polyKey[32],
                    const std::string& ciphertext, const std::string& aad) {
    std::string macInput;
    macInput.reserve(aad.size() + ciphertext.size() + 64);
    macInput.append(aad);
    macInput.append((16 - (aad.size() % 16)) % 16, '\0');
    macInput.append(ciphertext);
    macInput.append((16 - (ciphertext.size() % 16)) % 16, '\0');
    uint8_t lengths[16];
    store64le(lengths, static_cast<uint64_t>(aad.size()));
    store64le(lengths + 8, static_cast<uint64_t>(ciphertext.size()));
    macInput.append(reinterpret_cast<const char*>(lengths), 16);
    poly1305Tag(tag, reinterpret_cast<const uint8_t*>(macInput.data()),
                macInput.size(), polyKey);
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

std::string sha512Raw(const std::string& data) {
    uint64_t state[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
        0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
        0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
    };
    const auto* bytes = reinterpret_cast<const uint8_t*>(data.data());
    size_t offset = 0;
    while (offset + 128 <= data.size()) {
        sha512Compress(state, bytes + offset);
        offset += 128;
    }
    uint8_t tail[256] = {};
    size_t remainder = data.size() - offset;
    if (remainder > 0) std::memcpy(tail, bytes + offset, remainder);
    tail[remainder] = 0x80;
    size_t padded = remainder < 112 ? 128 : 256;
    uint64_t lowBits = static_cast<uint64_t>(data.size()) << 3;
    uint64_t highBits = static_cast<uint64_t>(data.size()) >> 61;
    store64be(tail + padded - 16, highBits);
    store64be(tail + padded - 8, lowBits);
    sha512Compress(state, tail);
    if (padded == 256) sha512Compress(state, tail + 128);
    std::string out(64, '\0');
    for (int i = 0; i < 8; ++i) {
        uint8_t word[8];
        store64be(word, state[i]);
        std::memcpy(out.data() + i * 8, word, 8);
    }
    return out;
}

std::string sha512Hex(const std::string& data) {
    return hexEncode(sha512Raw(data));
}

std::string hmacSha512Raw(const std::string& key, const std::string& message) {
    uint8_t keyBlock[128] = {};
    if (key.size() > 128) {
        std::string digest = sha512Raw(key);
        std::memcpy(keyBlock, digest.data(), digest.size());
    } else if (!key.empty()) {
        std::memcpy(keyBlock, key.data(), key.size());
    }
    std::string inner;
    inner.resize(128 + message.size());
    for (int i = 0; i < 128; ++i) inner[i] = static_cast<char>(keyBlock[i] ^ 0x36);
    if (!message.empty()) std::memcpy(inner.data() + 128, message.data(), message.size());
    std::string innerDigest = sha512Raw(inner);
    std::string outer;
    outer.resize(128 + innerDigest.size());
    for (int i = 0; i < 128; ++i) outer[i] = static_cast<char>(keyBlock[i] ^ 0x5c);
    std::memcpy(outer.data() + 128, innerDigest.data(), innerDigest.size());
    return sha512Raw(outer);
}

std::string hmacSha512Hex(const std::string& key, const std::string& message) {
    return hexEncode(hmacSha512Raw(key, message));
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

std::string pbkdf2HmacSha512Raw(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length) {
    if (iterations < 1 || iterations > 2000000) {
        throw std::invalid_argument("PBKDF2 iterations must be between 1 and 2000000");
    }
    if (length < 0 || length > 1024) {
        throw std::invalid_argument("PBKDF2 derived length must be between 0 and 1024");
    }
    if (length == 0) return "";
    uint32_t blocks = static_cast<uint32_t>((length + 63) / 64);
    std::string output;
    output.reserve(static_cast<size_t>(blocks) * 64);
    for (uint32_t block = 1; block <= blocks; ++block) {
        std::string saltBlock = salt;
        saltBlock.push_back(static_cast<char>((block >> 24) & 0xFF));
        saltBlock.push_back(static_cast<char>((block >> 16) & 0xFF));
        saltBlock.push_back(static_cast<char>((block >> 8) & 0xFF));
        saltBlock.push_back(static_cast<char>(block & 0xFF));
        std::string u = hmacSha512Raw(password, saltBlock);
        std::string t = u;
        for (int64_t iteration = 1; iteration < iterations; ++iteration) {
            u = hmacSha512Raw(password, u);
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

std::string pbkdf2HmacSha512Hex(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length) {
    return hexEncode(pbkdf2HmacSha512Raw(password, salt, iterations, length));
}

std::string hkdfSha256(const std::string& ikm, const std::string& salt,
                       const std::string& info, int64_t length) {
    if (length < 0 || length > 1024) {
        throw std::invalid_argument("HKDF output length must be between 0 and 1024");
    }
    if (length == 0) return "";
    std::string effectiveSalt = salt.empty() ? std::string(32, '\0') : salt;
    std::string prk = hmacSha256Raw(effectiveSalt, ikm);
    std::string output;
    output.reserve(static_cast<size_t>(length));
    std::string previous;
    uint8_t counter = 1;
    while (output.size() < static_cast<size_t>(length)) {
        std::string input = previous + info + std::string(1, static_cast<char>(counter));
        previous = hmacSha256Raw(prk, input);
        size_t take = std::min(previous.size(), static_cast<size_t>(length) - output.size());
        output.append(previous.data(), take);
        ++counter;
    }
    return output;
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

std::string chacha20Poly1305Encrypt(const std::string& key, const std::string& nonce,
                                    const std::string& plaintext, const std::string& aad) {
    validateAeadInputs(key, nonce, aad);
    if (plaintext.size() > kMaxAeadPayloadBytes) {
        throw std::invalid_argument("ChaCha20-Poly1305 plaintext exceeds 16777216 bytes");
    }
    const auto* keyBytes = reinterpret_cast<const uint8_t*>(key.data());
    const auto* nonceBytes = reinterpret_cast<const uint8_t*>(nonce.data());
    uint8_t firstBlock[64];
    chacha20Block(firstBlock, keyBytes, 0, nonceBytes);
    uint8_t polyKey[32];
    std::memcpy(polyKey, firstBlock, 32);
    std::string ciphertext = chacha20Xor(keyBytes, nonceBytes, 1, plaintext);
    uint8_t tag[16];
    computeAeadTag(tag, polyKey, ciphertext, aad);
    std::string output = ciphertext;
    output.append(reinterpret_cast<const char*>(tag), 16);
    return output;
}

std::string chacha20Poly1305Decrypt(const std::string& key, const std::string& nonce,
                                    const std::string& ciphertextAndTag, const std::string& aad) {
    validateAeadInputs(key, nonce, aad);
    if (ciphertextAndTag.size() < 16) {
        throw std::invalid_argument("ChaCha20-Poly1305 input must include a 16-byte tag");
    }
    size_t ciphertextLength = ciphertextAndTag.size() - 16;
    if (ciphertextLength > kMaxAeadPayloadBytes) {
        throw std::invalid_argument("ChaCha20-Poly1305 ciphertext exceeds 16777216 bytes");
    }
    std::string ciphertext = ciphertextAndTag.substr(0, ciphertextLength);
    const auto* keyBytes = reinterpret_cast<const uint8_t*>(key.data());
    const auto* nonceBytes = reinterpret_cast<const uint8_t*>(nonce.data());
    uint8_t firstBlock[64];
    chacha20Block(firstBlock, keyBytes, 0, nonceBytes);
    uint8_t polyKey[32];
    std::memcpy(polyKey, firstBlock, 32);
    uint8_t expectedTag[16];
    computeAeadTag(expectedTag, polyKey, ciphertext, aad);
    const auto* suppliedTag = reinterpret_cast<const uint8_t*>(ciphertextAndTag.data() + ciphertextLength);
    uint8_t difference = 0;
    for (size_t i = 0; i < 16; ++i) difference |= static_cast<uint8_t>(suppliedTag[i] ^ expectedTag[i]);
    if (difference != 0) {
        throw std::runtime_error("ChaCha20-Poly1305 authentication failed");
    }
    return chacha20Xor(keyBytes, nonceBytes, 1, ciphertext);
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

std::string base64UrlEncode(const std::string& data) {
    std::string out = base64Encode(data);
    for (char& ch : out) {
        if (ch == '+') ch = '-';
        else if (ch == '/') ch = '_';
    }
    while (!out.empty() && out.back() == '=') out.pop_back();
    return out;
}

bool base64UrlDecode(const std::string& text, std::string& out) {
    out.clear();
    if (text.find('=') != std::string::npos) return false;
    if ((text.size() % 4) == 1) return false;
    std::string padded = text;
    for (char& ch : padded) {
        if (ch == '+') return false;
        if (ch == '/') return false;
        if (ch == '-') ch = '+';
        else if (ch == '_') ch = '/';
    }
    while (padded.size() % 4 != 0) padded.push_back('=');
    std::string decoded;
    if (!base64Decode(padded, decoded)) return false;
    if (base64UrlEncode(decoded) != text) return false;
    out = std::move(decoded);
    return true;
}

} // namespace stdlib
} // namespace nevaarize
