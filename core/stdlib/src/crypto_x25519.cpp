#include "crypto_asymmetric.hpp"
#include "crypto.hpp"
#include "curve25519.hpp"

#include <cstring>
#include <stdexcept>

namespace nevaarize {
namespace stdlib {
namespace {

using curve25519::Fe;

Fe feMul121665(const Fe& a) {
    return curve25519::feMulSmall(a, 121665u);
}

} // namespace

std::string x25519PublicKey(const std::string& privateKey) {
    if (privateKey.size() != 32) throw std::runtime_error("X25519 private key must be 32 bytes");
    return x25519SharedSecret(privateKey, [] {
        std::string base(32, '\0');
        base[0] = 9;
        return base;
    }());
}

std::string x25519SharedSecret(const std::string& privateKey, const std::string& peerPublicKey) {
    if (privateKey.size() != 32) throw std::runtime_error("X25519 private key must be 32 bytes");
    if (peerPublicKey.size() != 32) throw std::runtime_error("X25519 public key must be 32 bytes");
    uint8_t scalar[32];
    std::memcpy(scalar, privateKey.data(), 32);
    scalar[0] &= 248;
    scalar[31] &= 127;
    scalar[31] |= 64;

    uint8_t point[32];
    std::memcpy(point, peerPublicKey.data(), 32);
    Fe x1 = curve25519::feFromBytes(point);
    Fe x2 = curve25519::feOne();
    Fe z2;
    Fe x3 = x1;
    Fe z3 = curve25519::feOne();
    uint64_t swap = 0;
    for (int t = 254; t >= 0; --t) {
        uint64_t kt = (scalar[t >> 3] >> (t & 7)) & 1u;
        swap ^= kt;
        curve25519::feCswap(x2, x3, swap);
        curve25519::feCswap(z2, z3, swap);
        swap = kt;
        Fe a = curve25519::feAdd(x2, z2);
        Fe aa = curve25519::feSquare(a);
        Fe b = curve25519::feSub(x2, z2);
        Fe bb = curve25519::feSquare(b);
        Fe e = curve25519::feSub(aa, bb);
        Fe c = curve25519::feAdd(x3, z3);
        Fe d = curve25519::feSub(x3, z3);
        Fe da = curve25519::feMul(d, a);
        Fe cb = curve25519::feMul(c, b);
        x3 = curve25519::feSquare(curve25519::feAdd(da, cb));
        z3 = curve25519::feMul(x1, curve25519::feSquare(curve25519::feSub(da, cb)));
        x2 = curve25519::feMul(aa, bb);
        z2 = curve25519::feMul(e, curve25519::feAdd(aa, feMul121665(e)));
    }
    curve25519::feCswap(x2, x3, swap);
    curve25519::feCswap(z2, z3, swap);
    Fe result = curve25519::feMul(x2, curve25519::feInverse(z2));
    std::string out(32, '\0');
    curve25519::feCanonicalize(result, reinterpret_cast<uint8_t*>(out.data()));
    return out;
}

} // namespace stdlib
} // namespace nevaarize
