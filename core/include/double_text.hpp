#ifndef NEVAARIZE_DOUBLE_TEXT_HPP
#define NEVAARIZE_DOUBLE_TEXT_HPP

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace nevaarize::double_text {

inline void appendUnsignedDigits(std::string& out, uint64_t value, int minWidth = 1) {
    char digits[24];
    int count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (count < minWidth) digits[count++] = '0';
    while (count > 0) out.push_back(digits[--count]);
}

class DecimalBigInt {
public:
    static constexpr uint32_t kBase = 1000000000u;

    void setU64(uint64_t value) {
        limbs_.clear();
        while (value != 0) {
            limbs_.push_back(static_cast<uint32_t>(value % kBase));
            value /= kBase;
        }
        if (limbs_.empty()) limbs_.push_back(0);
    }

    void setDecimalDigits(const std::string& digits) {
        limbs_.clear();
        size_t end = digits.size();
        while (end > 0) {
            size_t start = end > 9 ? end - 9 : 0;
            uint32_t part = 0;
            for (size_t i = start; i < end; ++i) {
                part = part * 10u + static_cast<uint32_t>(digits[i] - '0');
            }
            limbs_.push_back(part);
            end = start;
        }
        if (limbs_.empty()) limbs_.push_back(0);
    }

    int compare(const DecimalBigInt& other) const {
        if (limbs_.size() != other.limbs_.size()) {
            return limbs_.size() < other.limbs_.size() ? -1 : 1;
        }
        for (size_t i = limbs_.size(); i-- > 0;) {
            if (limbs_[i] != other.limbs_[i]) {
                return limbs_[i] < other.limbs_[i] ? -1 : 1;
            }
        }
        return 0;
    }

    void multiplySmall(uint32_t factor) {
        uint64_t carry = 0;
        for (uint32_t& limb : limbs_) {
            uint64_t product = static_cast<uint64_t>(limb) * factor + carry;
            limb = static_cast<uint32_t>(product % kBase);
            carry = product / kBase;
        }
        while (carry != 0) {
            limbs_.push_back(static_cast<uint32_t>(carry % kBase));
            carry /= kBase;
        }
    }

    void multiplyPowerOfFive(int exponent) {
        static constexpr uint32_t kFivePow[13] = {
            1u, 5u, 25u, 125u, 625u, 3125u, 15625u, 78125u,
            390625u, 1953125u, 9765625u, 48828125u, 244140625u
        };
        while (exponent >= 12) {
            multiplySmall(kFivePow[12]);
            exponent -= 12;
        }
        if (exponent > 0) multiplySmall(kFivePow[exponent]);
    }

    void multiplyPowerOfTwo(int exponent) {
        constexpr uint32_t kTwoPow29 = 536870912u;
        while (exponent >= 29) {
            multiplySmall(kTwoPow29);
            exponent -= 29;
        }
        if (exponent > 0) multiplySmall(1u << exponent);
    }

    std::string toString() const {
        std::string out = std::to_string(limbs_.back());
        char buffer[16];
        for (size_t i = limbs_.size() - 1; i-- > 0;) {
            uint32_t value = limbs_[i];
            for (int j = 8; j >= 0; --j) {
                buffer[j] = static_cast<char>('0' + value % 10);
                value /= 10;
            }
            out.append(buffer, 9);
        }
        return out;
    }

private:
    std::vector<uint32_t> limbs_;
};

inline void decomposeDouble(double value, bool& negative, uint64_t& mantissa, int& exponent2) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    negative = (bits >> 63) != 0;
    int rawExponent = static_cast<int>((bits >> 52) & 0x7FFu);
    uint64_t fraction = bits & ((1ULL << 52) - 1);
    if (rawExponent == 0) {
        mantissa = fraction;
        exponent2 = -1074;
    } else {
        mantissa = (1ULL << 52) | fraction;
        exponent2 = rawExponent - 1075;
    }
}

inline void formatExactDecimalParts(uint64_t mantissa, int exponent2, std::string& digits,
                                    int& fractionalDigits) {
    DecimalBigInt big;
    big.setU64(mantissa);
    if (exponent2 >= 0) {
        big.multiplyPowerOfTwo(exponent2);
        fractionalDigits = 0;
    } else {
        int power = -exponent2;
        big.multiplyPowerOfFive(power);
        fractionalDigits = power;
    }
    digits = big.toString();
}

inline void decodePositiveBits(uint64_t bits, uint64_t& mantissa, int& exponent2) {
    int rawExponent = static_cast<int>((bits >> 52) & 0x7FFu);
    uint64_t fraction = bits & ((1ULL << 52) - 1);
    if (rawExponent == 0) {
        mantissa = fraction;
        exponent2 = -1074;
    } else {
        mantissa = (1ULL << 52) | fraction;
        exponent2 = rawExponent - 1075;
    }
}

inline int compareDecimalBinary(const std::string& digits, long long exponent10,
                                uint64_t binaryMantissa, int binaryExponent2) {
    DecimalBigInt left;
    DecimalBigInt right;
    left.setDecimalDigits(digits);
    right.setU64(binaryMantissa);
    long long leftExponent2 = exponent10;
    long long rightExponent2 = binaryExponent2;
    if (exponent10 >= 0) {
        if (exponent10 > 10000) return 1;
        left.multiplyPowerOfFive(static_cast<int>(exponent10));
    } else {
        long long power = -exponent10;
        if (power > 10000) return -1;
        right.multiplyPowerOfFive(static_cast<int>(power));
    }
    long long difference = leftExponent2 - rightExponent2;
    if (difference > 0) {
        if (difference > 5000) return 1;
        left.multiplyPowerOfTwo(static_cast<int>(difference));
    } else if (difference < 0) {
        if (-difference > 5000) return -1;
        right.multiplyPowerOfTwo(static_cast<int>(-difference));
    }
    return left.compare(right);
}

inline void midpointBits(uint64_t bitsA, uint64_t bitsB, uint64_t& mantissa, int& exponent2) {
    uint64_t mantA = 0, mantB = 0;
    int expA = -1074, expB = -1074;
    if (bitsA != 0) decodePositiveBits(bitsA, mantA, expA);
    if (bitsB != 0) decodePositiveBits(bitsB, mantB, expB);
    int common = expA < expB ? expA : expB;
    uint64_t shiftedA = mantA << (expA - common);
    uint64_t shiftedB = mantB << (expB - common);
    mantissa = shiftedA + shiftedB;
    exponent2 = common - 1;
}

inline std::string formatSpecial(double value) {
    bool negative = std::signbit(value);
    if (std::isnan(value)) return negative ? "-nan" : "nan";
    return negative ? "-inf" : "inf";
}

inline std::string formatGeneral(double value, int precision) {
    if (!std::isfinite(value)) return formatSpecial(value);
    int significant = precision < 1 ? 1 : precision;
    bool negative = std::signbit(value);
    uint64_t mantissa = 0;
    int exponent2 = 0;
    decomposeDouble(value, negative, mantissa, exponent2);
    if (mantissa == 0) return negative ? "-0" : "0";

    std::string raw;
    int fractionalDigits = 0;
    formatExactDecimalParts(mantissa, exponent2, raw, fractionalDigits);
    int decimalExponent = static_cast<int>(raw.size()) - fractionalDigits - 1;
    int keep = std::min<int>(significant, static_cast<int>(raw.size()));
    std::string rounded = raw.substr(0, static_cast<size_t>(keep));
    bool roundUp = false;
    if (static_cast<int>(raw.size()) > significant) {
        char next = raw[static_cast<size_t>(significant)];
        if (next > '5') {
            roundUp = true;
        } else if (next == '5') {
            bool anyNonZero = false;
            for (size_t i = static_cast<size_t>(significant) + 1; i < raw.size(); ++i) {
                if (raw[i] != '0') { anyNonZero = true; break; }
            }
            roundUp = anyNonZero || ((rounded.back() - '0') & 1) != 0;
        }
    } else if (keep < significant) {
        rounded.append(static_cast<size_t>(significant - keep), '0');
    }
    if (roundUp) {
        int index = static_cast<int>(rounded.size()) - 1;
        while (index >= 0 && rounded[static_cast<size_t>(index)] == '9') {
            rounded[static_cast<size_t>(index)] = '0';
            --index;
        }
        if (index >= 0) {
            ++rounded[static_cast<size_t>(index)];
        } else {
            rounded.insert(rounded.begin(), '1');
            rounded.pop_back();
            ++decimalExponent;
        }
    }

    std::string out;
    if (negative) out.push_back('-');
    bool scientific = decimalExponent < -4 || decimalExponent >= significant;
    if (scientific) {
        out.push_back(rounded[0]);
        std::string fraction = rounded.substr(1);
        while (!fraction.empty() && fraction.back() == '0') fraction.pop_back();
        if (!fraction.empty()) {
            out.push_back('.');
            out += fraction;
        }
        out.push_back('e');
        out.push_back(decimalExponent < 0 ? '-' : '+');
        int magnitude = decimalExponent < 0 ? -decimalExponent : decimalExponent;
        appendUnsignedDigits(out, static_cast<uint64_t>(magnitude), magnitude < 10 ? 2 : 1);
    } else if (decimalExponent >= 0) {
        size_t integerCount = static_cast<size_t>(decimalExponent + 1);
        if (integerCount >= rounded.size()) {
            out += rounded;
            out.append(integerCount - rounded.size(), '0');
        } else {
            out.append(rounded, 0, integerCount);
            std::string fraction = rounded.substr(integerCount);
            while (!fraction.empty() && fraction.back() == '0') fraction.pop_back();
            if (!fraction.empty()) {
                out.push_back('.');
                out += fraction;
            }
        }
    } else {
        out += "0.";
        out.append(static_cast<size_t>(-decimalExponent - 1), '0');
        std::string fraction = rounded;
        while (!fraction.empty() && fraction.back() == '0') fraction.pop_back();
        out += fraction;
    }
    return out;
}

inline std::string formatFixed(double value, int precision) {
    if (!std::isfinite(value)) return formatSpecial(value);
    int places = precision < 0 ? 6 : precision;
    bool negative = std::signbit(value);
    uint64_t mantissa = 0;
    int exponent2 = 0;
    decomposeDouble(value, negative, mantissa, exponent2);
    std::string integerPart = "0";
    std::string fractionPart;
    if (mantissa != 0) {
        std::string raw;
        int fractionalDigits = 0;
        formatExactDecimalParts(mantissa, exponent2, raw, fractionalDigits);
        if (raw.size() > static_cast<size_t>(fractionalDigits)) {
            size_t split = raw.size() - static_cast<size_t>(fractionalDigits);
            integerPart = raw.substr(0, split);
            fractionPart = raw.substr(split);
        } else {
            integerPart = "0";
            fractionPart.assign(static_cast<size_t>(fractionalDigits) - raw.size(), '0');
            fractionPart += raw;
        }
    }
    if (static_cast<int>(fractionPart.size()) > places) {
        size_t cut = static_cast<size_t>(places);
        char next = fractionPart[cut];
        bool roundUp = false;
        if (next > '5') {
            roundUp = true;
        } else if (next == '5') {
            bool anyNonZero = false;
            for (size_t i = cut + 1; i < fractionPart.size(); ++i) {
                if (fractionPart[i] != '0') { anyNonZero = true; break; }
            }
            bool odd = false;
            if (places > 0) odd = ((fractionPart[cut - 1] - '0') & 1) != 0;
            else odd = ((integerPart.back() - '0') & 1) != 0;
            roundUp = anyNonZero || odd;
        }
        fractionPart.resize(cut);
        if (roundUp) {
            int index = static_cast<int>(fractionPart.size()) - 1;
            bool carry = true;
            while (index >= 0 && carry) {
                char& ch = fractionPart[static_cast<size_t>(index)];
                if (ch == '9') ch = '0';
                else { ++ch; carry = false; }
                --index;
            }
            if (carry) {
                int intIndex = static_cast<int>(integerPart.size()) - 1;
                while (intIndex >= 0 && carry) {
                    char& ch = integerPart[static_cast<size_t>(intIndex)];
                    if (ch == '9') ch = '0';
                    else { ++ch; carry = false; }
                    --intIndex;
                }
                if (carry) integerPart.insert(integerPart.begin(), '1');
            }
        }
    } else if (static_cast<int>(fractionPart.size()) < places) {
        fractionPart.append(static_cast<size_t>(places) - fractionPart.size(), '0');
    }
    std::string out;
    if (negative) out.push_back('-');
    out += integerPart;
    if (places > 0) {
        out.push_back('.');
        out += fractionPart;
    }
    return out;
}

inline char lowerAscii(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

inline bool matchesIgnoreCase(const char* data, size_t size, size_t pos, const char* word) {
    size_t len = std::strlen(word);
    if (pos + len > size) return false;
    for (size_t i = 0; i < len; ++i) {
        if (lowerAscii(data[pos + i]) != word[i]) return false;
    }
    return true;
}

inline bool parseDoubleScan(const char* data, size_t size, size_t& consumed,
                            double& out, bool& outOfRange) {
    consumed = 0;
    outOfRange = false;
    if (!data || size == 0) return false;
    size_t pos = 0;
    bool negative = false;
    if (data[pos] == '+' || data[pos] == '-') {
        negative = data[pos] == '-';
        ++pos;
        if (pos >= size) return false;
    }
    if (pos < size && (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\n' ||
                       data[pos] == '\r' || data[pos] == '\v' || data[pos] == '\f')) {
        return false;
    }
    if (pos < size && data[pos] == '0' && pos + 1 < size &&
        (data[pos + 1] == 'x' || data[pos + 1] == 'X')) {
        return false;
    }
    if (matchesIgnoreCase(data, size, pos, "infinity") ||
        matchesIgnoreCase(data, size, pos, "inf")) {
        size_t length = matchesIgnoreCase(data, size, pos, "infinity") ? 8 : 3;
        consumed = pos + length;
        out = negative ? -std::numeric_limits<double>::infinity()
                       : std::numeric_limits<double>::infinity();
        return true;
    }
    if (matchesIgnoreCase(data, size, pos, "nan")) {
        consumed = pos + 3;
        out = std::numeric_limits<double>::quiet_NaN();
        return true;
    }

    std::string digits;
    std::string digitsAll;
    size_t significantDigits = 0;
    int keptDigits = 0;
    uint64_t mantissa = 0;
    int fractionalDigits = 0;
    bool sawDigit = false;
    bool sawDot = false;
    bool started = false;
    while (pos < size) {
        char ch = data[pos];
        if (ch >= '0' && ch <= '9') {
            sawDigit = true;
            int digit = ch - '0';
            if (sawDot) ++fractionalDigits;
            if (!started && digit == 0) {
                ++pos;
                continue;
            }
            started = true;
            digitsAll.push_back(ch);
            ++significantDigits;
            if (keptDigits < 19) {
                mantissa = mantissa * 10 + static_cast<uint64_t>(digit);
                ++keptDigits;
            }
            ++pos;
        } else if (ch == '.' && !sawDot) {
            sawDot = true;
            ++pos;
        } else {
            break;
        }
    }
    if (!sawDigit) return false;
    long long explicitExponent = 0;
    if (pos < size && (data[pos] == 'e' || data[pos] == 'E')) {
        size_t expPos = pos + 1;
        bool expNegative = false;
        if (expPos < size && (data[expPos] == '+' || data[expPos] == '-')) {
            expNegative = data[expPos] == '-';
            ++expPos;
        }
        if (expPos >= size || data[expPos] < '0' || data[expPos] > '9') return false;
        long long magnitude = 0;
        while (expPos < size && data[expPos] >= '0' && data[expPos] <= '9') {
            if (magnitude < 1000000) magnitude = magnitude * 10 + (data[expPos] - '0');
            ++expPos;
        }
        explicitExponent = expNegative ? -magnitude : magnitude;
        pos = expPos;
    }
    consumed = pos;
    if (mantissa == 0) {
        out = negative ? -0.0 : 0.0;
        return true;
    }
    long long exponent10 = explicitExponent - static_cast<long long>(fractionalDigits);
    long long approximateExponent = exponent10 +
        (static_cast<long long>(significantDigits) - keptDigits);
    if (approximateExponent > 400) {
        outOfRange = true;
        return false;
    }
    if (approximateExponent < -400) {
        outOfRange = true;
        return false;
    }
    static constexpr long double kPow10[19] = {
        1e0L, 1e1L, 1e2L, 1e3L, 1e4L, 1e5L, 1e6L, 1e7L, 1e8L, 1e9L,
        1e10L, 1e11L, 1e12L, 1e13L, 1e14L, 1e15L, 1e16L, 1e17L, 1e18L
    };
    long double value = static_cast<long double>(mantissa);
    int exponent = static_cast<int>(approximateExponent);
    while (exponent >= 18) {
        value *= kPow10[18];
        exponent -= 18;
    }
    while (exponent <= -18) {
        value /= kPow10[18];
        exponent += 18;
    }
    if (exponent > 0) value *= kPow10[exponent];
    else if (exponent < 0) value /= kPow10[-exponent];
    double approximate = static_cast<double>(value);
    if (std::isinf(approximate)) {
        outOfRange = true;
        return false;
    }
    uint64_t candidateBits = 0;
    std::memcpy(&candidateBits, &approximate, sizeof(candidateBits));
    candidateBits &= ~(1ULL << 63);
    constexpr uint64_t kInfinityBits = 0x7FF0000000000000ULL;
    constexpr uint64_t kMaxFiniteBits = 0x7FEFFFFFFFFFFFFFULL;
    if (candidateBits == 0) {
        outOfRange = true;
        return false;
    }
    uint64_t candidateMantissa = 0;
    int candidateExponent = 0;
    decodePositiveBits(candidateBits, candidateMantissa, candidateExponent);
    int comparison = compareDecimalBinary(digitsAll, exponent10, candidateMantissa, candidateExponent);
    if (comparison > 0) {
        if (candidateBits >= kMaxFiniteBits) {
            outOfRange = true;
            return false;
        }
        uint64_t midMantissa = 0;
        int midExponent = 0;
        midpointBits(candidateBits, candidateBits + 1, midMantissa, midExponent);
        int midCmp = compareDecimalBinary(digitsAll, exponent10, midMantissa, midExponent);
        if (midCmp > 0 || (midCmp == 0 && (candidateBits & 1ULL) != 0)) {
            ++candidateBits;
        }
    } else if (comparison < 0) {
        uint64_t midMantissa = 0;
        int midExponent = 0;
        midpointBits(candidateBits - 1, candidateBits, midMantissa, midExponent);
        int midCmp = compareDecimalBinary(digitsAll, exponent10, midMantissa, midExponent);
        if (midCmp < 0 || (midCmp == 0 && (candidateBits & 1ULL) != 0)) {
            --candidateBits;
        }
    }
    if (candidateBits == 0 || candidateBits >= kInfinityBits) {
        outOfRange = true;
        return false;
    }
    if (negative) candidateBits |= (1ULL << 63);
    std::memcpy(&out, &candidateBits, sizeof(out));
    return true;
}

inline bool parseDoubleDecimal(std::string_view text, double& out, bool& outOfRange) {
    size_t consumed = 0;
    if (!parseDoubleScan(text.data(), text.size(), consumed, out, outOfRange)) return false;
    return consumed == text.size();
}

inline bool parseDoublePrefix(const char* begin, double& out, const char*& endPtr) {
    if (!begin || !*begin) return false;
    size_t length = std::strlen(begin);
    size_t consumed = 0;
    bool outOfRange = false;
    if (!parseDoubleScan(begin, length, consumed, out, outOfRange)) return false;
    endPtr = begin + consumed;
    return true;
}

} // namespace nevaarize::double_text

#endif
