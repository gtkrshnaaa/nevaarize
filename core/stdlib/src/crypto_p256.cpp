#include "crypto_asymmetric.hpp"
#include "big_uint256.hpp"
#include "crypto.hpp"

#include <array>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

using big::U256;

const U256& p256P() {
    static const U256 value = big::fromHex("ffffffff00000001000000000000000000000000ffffffffffffffffffffffff");
    return value;
}
const U256& p256N() {
    static const U256 value = big::fromHex("ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551");
    return value;
}
const U256& p256B() {
    static const U256 value = big::fromHex("5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b");
    return value;
}
const U256& p256Gx() {
    static const U256 value = big::fromHex("6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296");
    return value;
}
const U256& p256Gy() {
    static const U256 value = big::fromHex("4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5");
    return value;
}

struct Point {
    U256 x;
    U256 y;
    U256 z;
};

// (unused helpers removed)

U256 selectPointCoord(const U256& a, const U256& b, uint64_t mask) {
    U256 out;
    for (int i = 0; i < 4; ++i) out.w[i] = a.w[i] ^ (mask & (a.w[i] ^ b.w[i]));
    return out;
}

Point selectPoint(const Point& a, const Point& b, uint64_t mask) {
    return {selectPointCoord(a.x, b.x, mask), selectPointCoord(a.y, b.y, mask),
            selectPointCoord(a.z, b.z, mask)};
}

bool isZero(const U256& a) { return a.isZero(); }

U256 fpAdd(const U256& a, const U256& b) { return big::addMod(a, b, p256P()); }
U256 fpSub(const U256& a, const U256& b) { return big::subMod(a, b, p256P()); }
U256 fpMul(const U256& a, const U256& b) { return big::mulMod(a, b, p256P()); }
U256 fpSqr(const U256& a) { return fpMul(a, a); }
U256 fpInv(const U256& a) { return big::inverseMod(a, p256P()); }

Point pointInfinity() { return {U256{}, U256{}, U256{}}; }

Point pointDouble(const Point& p) {
    if (isZero(p.z)) return pointInfinity();
    U256 delta = fpSqr(p.z);
    U256 gamma = fpSqr(p.y);
    U256 beta = fpMul(p.x, gamma);
    U256 alpha = fpMul(big::fromU64(3), fpMul(fpSub(p.x, delta), fpAdd(p.x, delta)));
    U256 x3 = fpSub(fpSqr(alpha), big::addMod(beta, beta, p256P()));
    x3 = fpSub(x3, big::addMod(beta, beta, p256P()));
    x3 = fpSub(x3, big::addMod(beta, beta, p256P()));
    x3 = fpSub(x3, big::addMod(beta, beta, p256P()));
    U256 z3 = fpSub(fpSub(fpSqr(fpAdd(p.y, p.z)), gamma), delta);
    U256 fourBeta = big::addMod(big::addMod(beta, beta, p256P()),
                                big::addMod(beta, beta, p256P()), p256P());
    U256 y3 = fpSub(fpMul(alpha, fpSub(fourBeta, x3)),
                    fpMul(big::fromU64(8), fpSqr(gamma)));
    return {x3, y3, z3};
}

Point pointAdd(const Point& p, const Point& q) {
    if (isZero(p.z)) return q;
    if (isZero(q.z)) return p;
    U256 z1z1 = fpSqr(p.z);
    U256 z2z2 = fpSqr(q.z);
    U256 u1 = fpMul(p.x, z2z2);
    U256 u2 = fpMul(q.x, z1z1);
    U256 s1 = fpMul(p.y, fpMul(q.z, z2z2));
    U256 s2 = fpMul(q.y, fpMul(p.z, z1z1));
    U256 h = fpSub(u2, u1);
    U256 r = fpSub(s2, s1);
    if (isZero(h)) {
        if (isZero(r)) return pointDouble(p);
        return pointInfinity();
    }
    U256 twoH = big::addMod(h, h, p256P());
    U256 i = fpSqr(twoH);
    U256 j = fpMul(h, i);
    U256 twoR = big::addMod(r, r, p256P());
    U256 v = fpMul(u1, i);
    U256 x3 = fpSub(fpSqr(twoR), j);
    x3 = fpSub(fpSub(x3, v), v);
    U256 y3 = fpSub(fpMul(twoR, fpSub(v, x3)), fpMul(big::addMod(s1, s1, p256P()), j));
    U256 z3 = fpMul(fpSub(fpSub(fpSqr(fpAdd(p.z, q.z)), z1z1), z2z2), h);
    return {x3, y3, z3};
}

Point pointScalarMul(const U256& scalar, const Point& point) {
    Point result = pointInfinity();
    for (int i = 255; i >= 0; --i) {
        result = pointDouble(result);
        Point added = pointAdd(result, point);
        uint64_t mask = 0u - static_cast<uint64_t>(big::bit(scalar, static_cast<unsigned>(i)));
        result = selectPoint(result, added, mask);
    }
    return result;
}

bool pointAffine(const Point& p, U256& x, U256& y) {
    if (isZero(p.z)) return false;
    U256 zInv = fpInv(p.z);
    U256 zInv2 = fpSqr(zInv);
    x = fpMul(p.x, zInv2);
    y = fpMul(p.y, fpMul(zInv2, zInv));
    return true;
}

bool validPrivateKey(const std::string& priv32, U256& d) {
    if (priv32.size() != 32) return false;
    d = big::fromBytesBE(reinterpret_cast<const uint8_t*>(priv32.data()), 32);
    if (isZero(d) || big::compare(d, p256N()) >= 0) return false;
    return true;
}

Point basePoint() { return {p256Gx(), p256Gy(), big::fromU64(1)}; }

bool parsePublicKey(const std::string& pub, Point& out) {
    if (pub.size() != 65 || static_cast<uint8_t>(pub[0]) != 0x04) return false;
    U256 x = big::fromBytesBE(reinterpret_cast<const uint8_t*>(pub.data() + 1), 32);
    U256 y = big::fromBytesBE(reinterpret_cast<const uint8_t*>(pub.data() + 33), 32);
    if (big::compare(x, p256P()) >= 0 || big::compare(y, p256P()) >= 0) return false;
    U256 lhs = fpSqr(y);
    U256 rhs = fpAdd(fpSub(fpMul(fpSqr(x), x), fpMul(big::fromU64(3), x)), p256B());
    if (!big::equal(lhs, rhs)) return false;
    out = {x, y, big::fromU64(1)};
    return true;
}

std::string encodeDerInt(const U256& value) {
    uint8_t bytes[32];
    big::toBytesBE(value, bytes, 32);
    size_t start = 0;
    while (start + 1 < 32 && bytes[start] == 0) ++start;
    bool highBit = (bytes[start] & 0x80u) != 0;
    std::string out;
    out.push_back(0x02);
    out.push_back(static_cast<char>((32 - start) + (highBit ? 1 : 0)));
    if (highBit) out.push_back(0);
    out.append(reinterpret_cast<const char*>(bytes + start), 32 - start);
    return out;
}

std::string encodeDerSignature(const U256& r, const U256& s) {
    std::string body = encodeDerInt(r) + encodeDerInt(s);
    std::string out;
    out.push_back(0x30);
    out.push_back(static_cast<char>(body.size()));
    out += body;
    return out;
}

bool readDerLength(const uint8_t* data, size_t size, size_t& pos, size_t& length) {
    if (pos >= size) return false;
    uint8_t first = data[pos++];
    if ((first & 0x80u) == 0) {
        length = first;
        return length <= size - pos;
    }
    size_t count = first & 0x7Fu;
    if (count == 0 || count > 2 || count > size - pos) return false;
    length = 0;
    for (size_t i = 0; i < count; ++i) length = (length << 8) | data[pos++];
    return length <= size - pos;
}

bool readDerInt(const uint8_t* data, size_t size, size_t& pos, U256& out) {
    if (pos >= size || data[pos++] != 0x02) return false;
    size_t length = 0;
    if (!readDerLength(data, size, pos, length) || length == 0 || length > 33) return false;
    const uint8_t* value = data + pos;
    if ((value[0] & 0x80u) != 0) return false;
    if (length > 1 && value[0] == 0 && (value[1] & 0x80u) == 0) return false;
    size_t start = (length == 33 && value[0] == 0) ? 1 : 0;
    size_t intLen = length - start;
    if (intLen > 32) return false;
    std::array<uint8_t, 32> padded{};
    std::memcpy(padded.data() + (32 - intLen), value + start, intLen);
    out = big::fromBytesBE(padded.data(), 32);
    pos += length;
    return true;
}

bool parseDerSignature(const std::string& sig, U256& r, U256& s) {
    const uint8_t* data = reinterpret_cast<const uint8_t*>(sig.data());
    size_t pos = 0;
    if (sig.size() < 8 || data[pos++] != 0x30) return false;
    size_t seqLen = 0;
    if (!readDerLength(data, sig.size(), pos, seqLen) || seqLen != sig.size() - pos) return false;
    if (!readDerInt(data, sig.size(), pos, r) || !readDerInt(data, sig.size(), pos, s)) return false;
    if (pos != sig.size()) return false;
    if (isZero(r) || isZero(s) || big::compare(r, p256N()) >= 0 || big::compare(s, p256N()) >= 0) {
        return false;
    }
    return true;
}

U256 reduceModN(const U256& value) {
    U256 r = value;
    if (big::compare(r, p256N()) >= 0) r = big::subMod(r, p256N(), p256N());
    return r;
}

std::string sha256Bytes(const std::string& message) { return sha256Raw(message); }

} // namespace

std::string p256PublicKey(const std::string& privateKey) {
    U256 d;
    if (!validPrivateKey(privateKey, d)) throw std::runtime_error("Invalid P-256 private key");
    U256 x, y;
    if (!pointAffine(pointScalarMul(d, basePoint()), x, y)) {
        throw std::runtime_error("Invalid P-256 public key");
    }
    std::string out(65, '\0');
    out[0] = 0x04;
    big::toBytesBE(x, reinterpret_cast<uint8_t*>(out.data() + 1), 32);
    big::toBytesBE(y, reinterpret_cast<uint8_t*>(out.data() + 33), 32);
    return out;
}

std::string p256Sign(const std::string& privateKey, const std::string& message) {
    U256 d;
    if (!validPrivateKey(privateKey, d)) throw std::runtime_error("Invalid P-256 private key");
    std::string hash = sha256Bytes(message);
    U256 z = big::fromBytesBE(reinterpret_cast<const uint8_t*>(hash.data()), 32);
    std::string v(32, '\x01');
    std::string k(32, '\0');
    std::string privBytes = privateKey;
    std::string input = v + std::string(1, '\0') + privBytes + hash;
    k = hmacSha256Raw(k, input);
    v = hmacSha256Raw(k, v);
    input = v + std::string(1, '\x01') + privBytes + hash;
    k = hmacSha256Raw(k, input);
    v = hmacSha256Raw(k, v);
    for (int attempt = 0; attempt < 64; ++attempt) {
        v = hmacSha256Raw(k, v);
        U256 nonce = big::fromBytesBE(reinterpret_cast<const uint8_t*>(v.data()), 32);
        if (attempt > 0) {
            v = hmacSha256Raw(k, v);
            nonce = big::fromBytesBE(reinterpret_cast<const uint8_t*>(v.data()), 32);
        }
        if (!isZero(nonce) && big::compare(nonce, p256N()) < 0) {
            U256 rx, ry;
            if (pointAffine(pointScalarMul(nonce, basePoint()), rx, ry)) {
                U256 r = reduceModN(rx);
                if (!isZero(r)) {
                    U256 kInv = big::inverseMod(nonce, p256N());
                    U256 s = big::mulMod(kInv,
                        big::addMod(z, big::mulMod(r, d, p256N()), p256N()), p256N());
                    if (!isZero(s)) return encodeDerSignature(r, s);
                }
            }
        }
        k = hmacSha256Raw(k, v + std::string(1, '\0'));
        v = hmacSha256Raw(k, v);
    }
    throw std::runtime_error("P-256 signing failed");
}

bool p256Verify(const std::string& publicKey, const std::string& message,
                const std::string& derSignature) {
    Point q;
    if (!parsePublicKey(publicKey, q)) return false;
    U256 r, s;
    if (!parseDerSignature(derSignature, r, s)) return false;
    std::string hash = sha256Bytes(message);
    U256 z = big::fromBytesBE(reinterpret_cast<const uint8_t*>(hash.data()), 32);
    U256 w = big::inverseMod(s, p256N());
    U256 u1 = big::mulMod(z, w, p256N());
    U256 u2 = big::mulMod(r, w, p256N());
    Point p1 = pointScalarMul(u1, basePoint());
    Point p2 = pointScalarMul(u2, q);
    Point sum = pointAdd(p1, p2);
    U256 x, y;
    if (!pointAffine(sum, x, y)) return false;
    return big::equal(reduceModN(x), r);
}

} // namespace stdlib
} // namespace nevaarize
