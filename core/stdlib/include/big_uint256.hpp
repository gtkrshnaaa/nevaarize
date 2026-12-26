/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * big_uint256.hpp - Bounded 256-bit arithmetic helpers for asymmetric crypto.
 */

#ifndef NEVAARIZE_STDLIB_BIG_UINT256_HPP
#define NEVAARIZE_STDLIB_BIG_UINT256_HPP

#include <array>
#include <cstdint>
#include <cstring>
#include <string>

namespace nevaarize {
namespace stdlib {
namespace big {

struct U256 {
    uint64_t w[4] = {0, 0, 0, 0};

    bool isZero() const { return (w[0] | w[1] | w[2] | w[3]) == 0; }
};

inline bool bit(const U256& a, unsigned index) {
    return index < 256 && ((a.w[index >> 6] >> (index & 63)) & 1u) != 0;
}

inline int compare(const U256& a, const U256& b) {
    for (int i = 3; i >= 0; --i) {
        if (a.w[i] < b.w[i]) return -1;
        if (a.w[i] > b.w[i]) return 1;
    }
    return 0;
}

inline bool equal(const U256& a, const U256& b) { return compare(a, b) == 0; }

inline U256 fromU64(uint64_t value) {
    U256 out;
    out.w[0] = value;
    return out;
}

inline U256 addRaw(const U256& a, const U256& b, uint64_t& carry) {
    U256 out;
    unsigned __int128 sum = 0;
    carry = 0;
    for (int i = 0; i < 4; ++i) {
        sum = static_cast<unsigned __int128>(a.w[i]) + b.w[i] + carry;
        out.w[i] = static_cast<uint64_t>(sum);
        carry = static_cast<uint64_t>(sum >> 64);
    }
    return out;
}

inline U256 subRaw(const U256& a, const U256& b, uint64_t& borrow) {
    U256 out;
    unsigned __int128 borrowIn = 0;
    for (int i = 0; i < 4; ++i) {
        unsigned __int128 lhs = a.w[i];
        unsigned __int128 rhs = static_cast<unsigned __int128>(b.w[i]) + borrowIn;
        out.w[i] = static_cast<uint64_t>(lhs - rhs);
        borrowIn = lhs < rhs ? 1 : 0;
    }
    borrow = static_cast<uint64_t>(borrowIn);
    return out;
}

inline U256 addMod(const U256& a, const U256& b, const U256& mod) {
    uint64_t carry = 0;
    U256 sum = addRaw(a, b, carry);
    if (carry || compare(sum, mod) >= 0) {
        uint64_t borrow = 0;
        sum = subRaw(sum, mod, borrow);
    }
    return sum;
}

inline U256 subMod(const U256& a, const U256& b, const U256& mod) {
    if (compare(a, b) >= 0) {
        uint64_t borrow = 0;
        return subRaw(a, b, borrow);
    }
    uint64_t borrow = 0;
    U256 diff = subRaw(b, a, borrow);
    return subMod(mod, diff, mod);
}

inline U256 mulMod(const U256& a, const U256& b, const U256& mod) {
    U256 acc;
    for (int i = 255; i >= 0; --i) {
        acc = addMod(acc, acc, mod);
        if (bit(a, static_cast<unsigned>(i))) acc = addMod(acc, b, mod);
    }
    return acc;
}

inline U256 powMod(U256 base, U256 exponent, const U256& mod) {
    U256 result = fromU64(1);
    for (int i = 255; i >= 0; --i) {
        result = mulMod(result, result, mod);
        if (bit(exponent, static_cast<unsigned>(i))) result = mulMod(result, base, mod);
    }
    return result;
}

inline U256 inverseMod(const U256& value, const U256& mod) {
    U256 exponent = subMod(mod, fromU64(2), mod);
    return powMod(value, exponent, mod);
}

inline U256 fromBytesBE(const uint8_t* data, size_t length) {
    U256 out;
    for (size_t i = 0; i < length && i < 32; ++i) {
        size_t pos = length - 1 - i;
        out.w[i >> 3] |= static_cast<uint64_t>(data[pos]) << ((i & 7) * 8);
    }
    return out;
}

inline U256 fromBytesLE(const uint8_t* data, size_t length) {
    U256 out;
    for (size_t i = 0; i < length && i < 32; ++i) {
        out.w[i >> 3] |= static_cast<uint64_t>(data[i]) << ((i & 7) * 8);
    }
    return out;
}

inline void toBytesBE(U256 value, uint8_t* out, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        size_t shift = (length - 1 - i) * 8;
        out[i] = shift < 256 ? static_cast<uint8_t>(value.w[shift >> 6] >> (shift & 63)) : 0;
    }
}

inline void toBytesLE(U256 value, uint8_t* out, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        size_t shift = i * 8;
        out[i] = shift < 256 ? static_cast<uint8_t>(value.w[shift >> 6] >> (shift & 63)) : 0;
    }
}

inline U256 fromHex(const char* text) {
    U256 out;
    size_t len = std::strlen(text);
    for (size_t i = 0; i < len; ++i) {
        char c = text[len - 1 - i];
        unsigned nibble = 0;
        if (c >= '0' && c <= '9') nibble = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') nibble = static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') nibble = static_cast<unsigned>(c - 'A' + 10);
        if (i < 64) out.w[i >> 4] |= static_cast<uint64_t>(nibble) << ((i & 15) * 4);
    }
    return out;
}

inline U256 reduceBytes(const uint8_t* data, size_t length, const U256& mod) {
    U256 r;
    for (size_t i = 0; i < length; ++i) {
        uint8_t byte = data[i];
        for (int b = 7; b >= 0; --b) {
            r = addMod(r, r, mod);
            if ((byte >> b) & 1u) r = addMod(r, fromU64(1), mod);
        }
    }
    return r;
}

} // namespace big
} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_BIG_UINT256_HPP
