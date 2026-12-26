/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * curve25519.hpp - Bounded GF(2^255-19) field arithmetic for X25519 and Ed25519.
 */

#ifndef NEVAARIZE_STDLIB_CURVE25519_HPP
#define NEVAARIZE_STDLIB_CURVE25519_HPP

#include <array>
#include <cstddef>
#include <cstdint>

namespace nevaarize {
namespace stdlib {
namespace curve25519 {

using u64 = uint64_t;
using u128 = unsigned __int128;
constexpr u64 kMask51 = (1ull << 51) - 1u;

struct Fe {
    u64 v[5] = {0, 0, 0, 0, 0};
};

inline Fe feOne() {
    Fe out;
    out.v[0] = 1;
    return out;
}

inline Fe feSmall(u64 value) {
    Fe out;
    out.v[0] = value;
    return out;
}

inline Fe feAdd(const Fe& a, const Fe& b) {
    Fe out;
    for (int i = 0; i < 5; ++i) out.v[i] = a.v[i] + b.v[i];
    return out;
}

inline Fe feSub(const Fe& a, const Fe& b) {
    constexpr u64 kTwoP0 = 2 * ((1ull << 51) - 19);
    constexpr u64 kTwoP = 2 * ((1ull << 51) - 1);
    Fe out;
    out.v[0] = a.v[0] + kTwoP0 - b.v[0];
    for (int i = 1; i < 5; ++i) out.v[i] = a.v[i] + kTwoP - b.v[i];
    return out;
}

inline void feCarry(Fe& a) {
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < 4; ++i) {
            u64 c = a.v[i] >> 51;
            a.v[i] &= kMask51;
            a.v[i + 1] += c;
        }
        u64 c = a.v[4] >> 51;
        a.v[4] &= kMask51;
        a.v[0] += c * 19u;
    }
}

inline Fe feMul(const Fe& a, const Fe& b) {
    u128 t0 = static_cast<u128>(a.v[0]) * b.v[0] +
              19u * (static_cast<u128>(a.v[1]) * b.v[4] +
                     static_cast<u128>(a.v[2]) * b.v[3] +
                     static_cast<u128>(a.v[3]) * b.v[2] +
                     static_cast<u128>(a.v[4]) * b.v[1]);
    u128 t1 = static_cast<u128>(a.v[0]) * b.v[1] +
              static_cast<u128>(a.v[1]) * b.v[0] +
              19u * (static_cast<u128>(a.v[2]) * b.v[4] +
                     static_cast<u128>(a.v[3]) * b.v[3] +
                     static_cast<u128>(a.v[4]) * b.v[2]);
    u128 t2 = static_cast<u128>(a.v[0]) * b.v[2] +
              static_cast<u128>(a.v[1]) * b.v[1] +
              static_cast<u128>(a.v[2]) * b.v[0] +
              19u * (static_cast<u128>(a.v[3]) * b.v[4] +
                     static_cast<u128>(a.v[4]) * b.v[3]);
    u128 t3 = static_cast<u128>(a.v[0]) * b.v[3] +
              static_cast<u128>(a.v[1]) * b.v[2] +
              static_cast<u128>(a.v[2]) * b.v[1] +
              static_cast<u128>(a.v[3]) * b.v[0] +
              19u * (static_cast<u128>(a.v[4]) * b.v[4]);
    u128 t4 = static_cast<u128>(a.v[0]) * b.v[4] +
              static_cast<u128>(a.v[1]) * b.v[3] +
              static_cast<u128>(a.v[2]) * b.v[2] +
              static_cast<u128>(a.v[3]) * b.v[1] +
              static_cast<u128>(a.v[4]) * b.v[0];

    u64 c = static_cast<u64>(t0 >> 51);
    u128 r0 = (t0 & kMask51) + 0;
    t1 += c;
    c = static_cast<u64>(t1 >> 51);
    t1 &= kMask51;
    t2 += c;
    c = static_cast<u64>(t2 >> 51);
    t2 &= kMask51;
    t3 += c;
    c = static_cast<u64>(t3 >> 51);
    t3 &= kMask51;
    t4 += c;
    c = static_cast<u64>(t4 >> 51);
    t4 &= kMask51;
    r0 += static_cast<u128>(c) * 19u;
    c = static_cast<u64>(r0 >> 51);
    r0 &= kMask51;
    t1 += c;

    Fe out;
    out.v[0] = static_cast<u64>(r0);
    out.v[1] = static_cast<u64>(t1);
    out.v[2] = static_cast<u64>(t2);
    out.v[3] = static_cast<u64>(t3);
    out.v[4] = static_cast<u64>(t4);
    feCarry(out);
    return out;
}

inline Fe feSquare(const Fe& a) { return feMul(a, a); }

inline Fe feMulSmall(const Fe& a, u64 value) {
    return feMul(a, feSmall(value));
}

inline Fe fePowPm2(const Fe& a) {
    static const char* kExponent =
        "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffeb";
    Fe result = feOne();
    Fe base = a;
    for (size_t i = 0; i < 64; ++i) {
        char c = kExponent[i];
        unsigned nibble = c >= 'a' ? static_cast<unsigned>(c - 'a' + 10)
                                   : static_cast<unsigned>(c - '0');
        for (int b = 3; b >= 0; --b) {
            result = feSquare(result);
            if ((nibble >> b) & 1u) result = feMul(result, base);
        }
    }
    return result;
}

inline Fe feInverse(const Fe& a) { return fePowPm2(a); }

inline void feCanonicalize(Fe a, uint8_t out[32]) {
    feCarry(a);
    u64 q = (a.v[0] + 19u) >> 51;
    q = (a.v[1] + q) >> 51;
    q = (a.v[2] + q) >> 51;
    q = (a.v[3] + q) >> 51;
    q = (a.v[4] + q) >> 51;
    a.v[0] += 19u * q;
    for (int i = 0; i < 4; ++i) {
        a.v[i + 1] += a.v[i] >> 51;
        a.v[i] &= kMask51;
    }
    a.v[4] &= kMask51;

    for (int i = 0; i < 32; ++i) out[i] = 0;
    u128 acc = 0;
    unsigned bits = 0;
    size_t index = 0;
    for (int i = 0; i < 5; ++i) {
        acc |= static_cast<u128>(a.v[i]) << bits;
        bits += 51;
        while (bits >= 8 && index < 32) {
            out[index++] = static_cast<uint8_t>(acc);
            acc >>= 8;
            bits -= 8;
        }
    }
    if (index < 32) out[index++] = static_cast<uint8_t>(acc);
}

inline Fe feFromBytes(const uint8_t in[32]) {
    Fe out;
    u128 acc = 0;
    unsigned bits = 0;
    size_t index = 0;
    for (int i = 0; i < 5; ++i) {
        while (bits < 51 && index < 32) {
            acc |= static_cast<u128>(in[index++]) << bits;
            bits += 8;
        }
        out.v[i] = static_cast<u64>(acc & kMask51);
        acc >>= 51;
        bits -= 51;
    }
    return out;
}

inline Fe feSelect(const Fe& a, const Fe& b, u64 mask) {
    Fe out;
    for (int i = 0; i < 5; ++i) {
        out.v[i] = a.v[i] ^ (mask & (a.v[i] ^ b.v[i]));
    }
    return out;
}

inline void feCswap(Fe& a, Fe& b, u64 swap) {
    u64 mask = 0u - (swap & 1u);
    for (int i = 0; i < 5; ++i) {
        u64 x = a.v[i];
        u64 y = b.v[i];
        a.v[i] = x ^ (mask & (x ^ y));
        b.v[i] = y ^ (mask & (x ^ y));
    }
}

inline bool feIsZero(const Fe& a) {
    uint8_t bytes[32];
    feCanonicalize(a, bytes);
    uint8_t acc = 0;
    for (int i = 0; i < 32; ++i) acc |= bytes[i];
    return acc == 0;
}

inline bool feEqual(const Fe& a, const Fe& b) {
    uint8_t ab[32], bb[32];
    feCanonicalize(a, ab);
    feCanonicalize(b, bb);
    uint8_t diff = 0;
    for (int i = 0; i < 32; ++i) diff |= static_cast<uint8_t>(ab[i] ^ bb[i]);
    return diff == 0;
}

inline bool feParity(const Fe& a) {
    uint8_t bytes[32];
    feCanonicalize(a, bytes);
    return (bytes[0] & 1u) != 0;
}

inline Fe feSqrtRatio(const Fe& u, const Fe& v, bool& ok) {
    Fe exp;
    // (p + 3) / 8 = 2^252 - 2
    exp.v[4] = 0;
    exp.v[3] = (1ull << 60) - 1u;
    exp.v[2] = ~0ull;
    exp.v[1] = ~0ull;
    exp.v[0] = ~0ull - 1u;
    Fe z = feMul(u, feInverse(v));
    Fe x = feOne();
    Fe base = z;
    for (int i = 255; i >= 0; --i) {
        x = feSquare(x);
        bool bit = i < 256 && ((exp.v[i >> 6] >> (i & 63)) & 1u) != 0;
        if (bit) x = feMul(x, base);
    }
    Fe check = feSquare(x);
    if (feEqual(check, z)) {
        ok = true;
        return x;
    }
    // sqrt(-1) = 2^((p-1)/4) = 2^(2^253 - 5).
    Fe sqrtM1 = feSmall(2);
    Fe e;
    e.v[3] = (1ull << 61) - 1u;
    e.v[2] = ~0ull;
    e.v[1] = ~0ull;
    e.v[0] = ~0ull - 4u;
    e.v[4] = 0;
    Fe res = feOne();
    Fe base2 = sqrtM1;
    for (int i = 252; i >= 0; --i) {
        res = feSquare(res);
        if (i < 256 && ((e.v[i >> 6] >> (i & 63)) & 1u) != 0) res = feMul(res, base2);
    }
    x = feMul(x, res);
    check = feSquare(x);
    ok = feEqual(check, z);
    return x;
}

} // namespace curve25519
} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_CURVE25519_HPP
