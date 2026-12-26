#include "crypto_asymmetric.hpp"
#include "big_uint256.hpp"
#include "crypto.hpp"
#include "curve25519.hpp"

#include <cstring>
#include <stdexcept>

namespace nevaarize {
namespace stdlib {
namespace {

using curve25519::Fe;
using big::U256;

const U256& edOrderL() {
    static const U256 value = big::fromHex("1000000000000000000000000000000014def9dea2f79cd65812631a5cf5d3ed");
    return value;
}

Fe feZero() { return Fe{}; }
Fe cAdd(const Fe& a, const Fe& b) { return curve25519::feAdd(a, b); }
Fe cSub(const Fe& a, const Fe& b) { return curve25519::feSub(a, b); }
Fe cMul(const Fe& a, const Fe& b) { return curve25519::feMul(a, b); }
Fe cSqr(const Fe& a) { return curve25519::feSquare(a); }
Fe cNeg(const Fe& a) { return cSub(feZero(), a); }
Fe cTwice(const Fe& a) { return cAdd(a, a); }

const Fe& feD() {
    static const Fe value = [] {
        Fe num = curve25519::feSmall(121665);
        Fe den = curve25519::feInverse(curve25519::feSmall(121666));
        return cNeg(cMul(num, den));
    }();
    return value;
}

struct Point {
    Fe X;
    Fe Y;
    Fe Z;
    Fe T;
};

Point identity() {
    return {feZero(), curve25519::feOne(), curve25519::feOne(), feZero()};
}

Point pointAdd(const Point& p, const Point& q) {
    Fe a = cMul(cSub(p.Y, p.X), cSub(q.Y, q.X));
    Fe b = cMul(cAdd(p.Y, p.X), cAdd(q.Y, q.X));
    Fe c = cMul(cTwice(cMul(cMul(p.T, q.T), feD())), curve25519::feOne());
    Fe d = cTwice(cMul(p.Z, q.Z));
    Fe e = cSub(b, a);
    Fe f = cSub(d, c);
    Fe g = cAdd(d, c);
    Fe h = cAdd(b, a);
    return {cMul(e, f), cMul(g, h), cMul(f, g), cMul(e, h)};
}

Point pointDouble(const Point& p) {
    Fe a = cSqr(p.X);
    Fe b = cSqr(p.Y);
    Fe c = cTwice(cSqr(p.Z));
    Fe d = cNeg(a);
    Fe e = cSub(cSub(cSqr(cAdd(p.X, p.Y)), a), b);
    Fe g = cAdd(d, b);
    Fe f = cSub(g, c);
    Fe h = cSub(d, b);
    return {cMul(e, f), cMul(g, h), cMul(f, g), cMul(e, h)};
}

Point selectPoint(const Point& a, const Point& b, uint64_t mask) {
    return {curve25519::feSelect(a.X, b.X, mask), curve25519::feSelect(a.Y, b.Y, mask),
            curve25519::feSelect(a.Z, b.Z, mask), curve25519::feSelect(a.T, b.T, mask)};
}

Point scalarMul(const U256& scalar, const Point& point) {
    Point result = identity();
    for (int i = 255; i >= 0; --i) {
        result = pointDouble(result);
        Point added = pointAdd(result, point);
        uint64_t mask = 0u - static_cast<uint64_t>(big::bit(scalar, static_cast<unsigned>(i)));
        result = selectPoint(result, added, mask);
    }
    return result;
}

bool decodePoint(const uint8_t input[32], Point& out) {
    uint8_t yBytes[32];
    std::memcpy(yBytes, input, 32);
    bool sign = (yBytes[31] & 0x80u) != 0;
    yBytes[31] &= 0x7Fu;
    Fe y = curve25519::feFromBytes(yBytes);
    Fe y2 = cSqr(y);
    Fe u = cSub(y2, curve25519::feOne());
    Fe v = cAdd(cMul(feD(), y2), curve25519::feOne());
    bool ok = false;
    Fe x = curve25519::feSqrtRatio(u, v, ok);
    if (!ok) return false;
    if (curve25519::feIsZero(x) && sign) return false;
    if (curve25519::feParity(x) != sign) x = cNeg(x);
    out = {x, y, curve25519::feOne(), cMul(x, y)};
    return true;
}

void encodePoint(const Point& p, uint8_t out[32]) {
    Fe zInv = curve25519::feInverse(p.Z);
    Fe x = cMul(p.X, zInv);
    Fe y = cMul(p.Y, zInv);
    curve25519::feCanonicalize(y, out);
    if (curve25519::feParity(x)) out[31] |= 0x80u;
}

Point basePoint() {
    static const Point point = [] {
        uint8_t encoded[32];
        std::memset(encoded, 0x66, 32);
        encoded[0] = 0x58;
        Point decoded;
        if (!decodePoint(encoded, decoded)) throw std::runtime_error("Invalid Ed25519 base point");
        return decoded;
    }();
    return point;
}

U256 reduce64(const std::string& hash) {
    std::string reversed(hash.rbegin(), hash.rend());
    return big::reduceBytes(reinterpret_cast<const uint8_t*>(reversed.data()),
                            reversed.size(), edOrderL());
}

U256 u256FromLE(const std::string& bytes) {
    return big::fromBytesLE(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
}

} // namespace

std::string ed25519PublicKey(const std::string& seed) {
    if (seed.size() != 32) throw std::runtime_error("Ed25519 seed must be 32 bytes");
    std::string hash = sha512Raw(seed);
    std::string scalarBytes = hash.substr(0, 32);
    scalarBytes[0] = static_cast<char>(static_cast<uint8_t>(scalarBytes[0]) & 248u);
    scalarBytes[31] = static_cast<char>((static_cast<uint8_t>(scalarBytes[31]) & 127u) | 64u);
    U256 scalar = u256FromLE(scalarBytes);
    Point pub = scalarMul(scalar, basePoint());
    std::string out(32, '\0');
    encodePoint(pub, reinterpret_cast<uint8_t*>(out.data()));
    return out;
}

std::string ed25519Sign(const std::string& seed, const std::string& message) {
    if (seed.size() != 32) throw std::runtime_error("Ed25519 seed must be 32 bytes");
    std::string hash = sha512Raw(seed);
    std::string scalarBytes = hash.substr(0, 32);
    scalarBytes[0] = static_cast<char>(static_cast<uint8_t>(scalarBytes[0]) & 248u);
    scalarBytes[31] = static_cast<char>((static_cast<uint8_t>(scalarBytes[31]) & 127u) | 64u);
    std::string prefix = hash.substr(32, 32);
    std::string scalarLE(scalarBytes.rbegin(), scalarBytes.rend());
    U256 a = big::reduceBytes(reinterpret_cast<const uint8_t*>(scalarLE.data()), 32, edOrderL());
    U256 r = reduce64(sha512Raw(prefix + message));
    Point rPoint = scalarMul(r, basePoint());
    std::string rEncoded(32, '\0');
    encodePoint(rPoint, reinterpret_cast<uint8_t*>(rEncoded.data()));
    std::string pub = ed25519PublicKey(seed);
    U256 k = reduce64(sha512Raw(rEncoded + pub + message));
    U256 s = big::addMod(r, big::mulMod(k, a, edOrderL()), edOrderL());
    std::string out = rEncoded;
    out.resize(64);
    big::toBytesLE(s, reinterpret_cast<uint8_t*>(out.data() + 32), 32);
    return out;
}

bool ed25519Verify(const std::string& publicKey, const std::string& message,
                   const std::string& signature) {
    if (publicKey.size() != 32 || signature.size() != 64) return false;
    U256 s = big::fromBytesLE(reinterpret_cast<const uint8_t*>(signature.data() + 32), 32);
    if (big::compare(s, edOrderL()) >= 0) return false;
    Point a;
    if (!decodePoint(reinterpret_cast<const uint8_t*>(publicKey.data()), a)) return false;
    Point rPoint;
    if (!decodePoint(reinterpret_cast<const uint8_t*>(signature.data()), rPoint)) return false;
    std::string rBytes = signature.substr(0, 32);
    U256 k = reduce64(sha512Raw(rBytes + publicKey + message));
    Point lhs = scalarMul(s, basePoint());
    Point rhs = pointAdd(rPoint, scalarMul(k, a));
    uint8_t lhsEncoded[32], rhsEncoded[32];
    encodePoint(lhs, lhsEncoded);
    encodePoint(rhs, rhsEncoded);
    if (std::memcmp(lhsEncoded, rhsEncoded, 32) != 0) return false;
    return true;
}

} // namespace stdlib
} // namespace nevaarize
