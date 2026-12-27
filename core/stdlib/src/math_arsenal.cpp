/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * math_arsenal.cpp - Phases 1-3 shared C++26 math kernels.
 */

#include "math_arsenal.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace nevaarize {
namespace stdlib {
namespace math_arsenal {

namespace {

constexpr double kPi    = 3.14159265358979323846;
constexpr double kTau   = 6.28318530717958647692;
constexpr double kE     = 2.71828182845904523536;
constexpr double kLn2   = 0.69314718055994530942;
constexpr double kLn10  = 2.30258509299404568402;
constexpr double kSqrt2 = 1.41421356237309504880;

uint64_t mulModU64(uint64_t a, uint64_t b, uint64_t mod) {
    unsigned __int128 prod = static_cast<unsigned __int128>(a) * static_cast<unsigned __int128>(b);
    return static_cast<uint64_t>(prod % mod);
}

uint64_t powModU64(uint64_t base, uint64_t exp, uint64_t mod) {
    if (mod == 1) return 0;
    uint64_t result = 1;
    base %= mod;
    while (exp > 0) {
        if (exp & 1ULL) result = mulModU64(result, base, mod);
        base = mulModU64(base, base, mod);
        exp >>= 1U;
    }
    return result;
}

} // namespace

// Phase 1: Constants
bool lookupConstant(const std::string& lowerName, double& outValue) {
    if (lowerName == "pi")    { outValue = kPi; return true; }
    if (lowerName == "tau")   { outValue = kTau; return true; }
    if (lowerName == "e")     { outValue = kE; return true; }
    if (lowerName == "ln2")   { outValue = kLn2; return true; }
    if (lowerName == "ln10")  { outValue = kLn10; return true; }
    if (lowerName == "sqrt2") { outValue = kSqrt2; return true; }
    if (lowerName == "inf")   { outValue = std::numeric_limits<double>::infinity(); return true; }
    if (lowerName == "nan")   { outValue = std::numeric_limits<double>::quiet_NaN(); return true; }
    if (lowerName == "eps")   { outValue = std::numeric_limits<double>::epsilon(); return true; }
    return false;
}

// Phase 1: Core numerics and IEEE-754 predicates
double log2Val(double x) { return std::log2(x); }
double exp2Val(double x) { return std::exp2(x); }
double expm1Val(double x) { return std::expm1(x); }
double log1pVal(double x) { return std::log1p(x); }
double cbrtVal(double x) { return std::cbrt(x); }
double hypotVal(double x, double y) { return std::hypot(x, y); }
double fmaVal(double a, double b, double c) { return std::fma(a, b, c); }
double truncVal(double x) { return std::trunc(x); }

double signVal(double x) {
    if (std::isnan(x)) return x;
    if (x > 0.0) return 1.0;
    if (x < 0.0) return -1.0;
    return x; // preserve +0.0 / -0.0
}

double clampVal(double x, double lo, double hi) {
    if (std::isnan(x) || std::isnan(lo) || std::isnan(hi)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (lo > hi) {
        double tmp = lo;
        lo = hi;
        hi = tmp;
    }
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

double lerpVal(double a, double b, double t) {
    return std::fma(t, b - a, a);
}

double copySignVal(double x, double y) { return std::copysign(x, y); }
bool isNaNVal(double x) { return std::isnan(x); }
bool isInfVal(double x) { return std::isinf(x); }
bool isFiniteVal(double x) { return std::isfinite(x); }

// Phase 2: Hyperbolic and special functions
double sinhVal(double x) { return std::sinh(x); }
double coshVal(double x) { return std::cosh(x); }
double tanhVal(double x) { return std::tanh(x); }
double asinhVal(double x) { return std::asinh(x); }
double acoshVal(double x) { return std::acosh(x); }
double atanhVal(double x) { return std::atanh(x); }
double erfVal(double x) { return std::erf(x); }
double erfcVal(double x) { return std::erfc(x); }
double gammaVal(double x) { return std::tgamma(x); }
double lgammaVal(double x) { return std::lgamma(x); }

double betaVal(double a, double b) {
    if (a <= 0.0 || b <= 0.0 || std::isnan(a) || std::isnan(b)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    double lg = std::lgamma(a) + std::lgamma(b) - std::lgamma(a + b);
    return std::exp(lg);
}

// Phase 3: Number theory, combinatorics, and hardware bit ops
int64_t gcdVal(int64_t a, int64_t b) {
    uint64_t ua = a < 0 ? (0ULL - static_cast<uint64_t>(a)) : static_cast<uint64_t>(a);
    uint64_t ub = b < 0 ? (0ULL - static_cast<uint64_t>(b)) : static_cast<uint64_t>(b);
    while (ub != 0) {
        uint64_t t = ua % ub;
        ua = ub;
        ub = t;
    }
    return static_cast<int64_t>(ua);
}

int64_t lcmVal(int64_t a, int64_t b) {
    if (a == 0 || b == 0) return 0;
    uint64_t ua = a < 0 ? (0ULL - static_cast<uint64_t>(a)) : static_cast<uint64_t>(a);
    uint64_t ub = b < 0 ? (0ULL - static_cast<uint64_t>(b)) : static_cast<uint64_t>(b);
    uint64_t g = static_cast<uint64_t>(gcdVal(a, b));
    if (g == 0) return 0;
    unsigned __int128 prod = static_cast<unsigned __int128>(ua / g) * static_cast<unsigned __int128>(ub);
    if (prod > static_cast<unsigned __int128>(std::numeric_limits<int64_t>::max())) {
        return -1;
    }
    return static_cast<int64_t>(prod);
}

int64_t modPowVal(int64_t base, int64_t exp, int64_t mod) {
    if (mod <= 0 || exp < 0) return -1;
    if (mod == 1) return 0;
    int64_t rem = base % mod;
    if (rem < 0) rem += mod;
    return static_cast<int64_t>(powModU64(static_cast<uint64_t>(rem),
                                          static_cast<uint64_t>(exp),
                                          static_cast<uint64_t>(mod)));
}

int64_t modInvVal(int64_t a, int64_t mod) {
    if (mod <= 1) return -1;
    __int128 t = 0, newT = 1;
    __int128 r = mod;
    __int128 newR = a % mod;
    if (newR < 0) newR += mod;
    while (newR != 0) {
        __int128 q = r / newR;
        __int128 tmpT = t - q * newT;
        t = newT;
        newT = tmpT;
        __int128 tmpR = r - q * newR;
        r = newR;
        newR = tmpR;
    }
    if (r != 1) return -1;
    if (t < 0) t += mod;
    return static_cast<int64_t>(t);
}

bool isPrimeVal(int64_t n) {
    if (n < 2) return false;
    static constexpr uint64_t smallPrimes[] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};
    uint64_t un = static_cast<uint64_t>(n);
    for (uint64_t p : smallPrimes) {
        if (un == p) return true;
        if (un % p == 0) return false;
    }
    uint64_t d = un - 1;
    unsigned int s = 0;
    while ((d & 1ULL) == 0) {
        d >>= 1U;
        ++s;
    }
    // Deterministic bases for all 64-bit integers.
    static constexpr uint64_t witnesses[] = {2, 325, 9375, 28178, 450775, 9780504, 1795265022};
    for (uint64_t a : witnesses) {
        if (a % un == 0) continue;
        uint64_t x = powModU64(a, d, un);
        if (x == 1 || x == un - 1) continue;
        bool composite = true;
        for (unsigned int r = 1; r < s; ++r) {
            x = mulModU64(x, x, un);
            if (x == un - 1) {
                composite = false;
                break;
            }
        }
        if (composite) return false;
    }
    return true;
}

int64_t nextPrimeVal(int64_t n) {
    if (n <= 2) return 2;
    int64_t cand = (n & 1LL) == 0 ? n + 1 : n;
    while (cand > 0 && !isPrimeVal(cand)) {
        if (cand > std::numeric_limits<int64_t>::max() - 2) return -1;
        cand += 2;
    }
    return cand > 0 ? cand : -1;
}

int64_t factorialVal(int64_t n) {
    if (n < 0 || n > 20) return -1;
    int64_t res = 1;
    for (int64_t i = 2; i <= n; ++i) res *= i;
    return res;
}

int64_t permVal(int64_t n, int64_t k) {
    if (n < 0 || k < 0 || k > n) return 0;
    unsigned __int128 res = 1;
    for (int64_t i = 0; i < k; ++i) {
        res *= static_cast<unsigned __int128>(n - i);
        if (res > static_cast<unsigned __int128>(std::numeric_limits<int64_t>::max())) return -1;
    }
    return static_cast<int64_t>(res);
}

int64_t combVal(int64_t n, int64_t k) {
    if (n < 0 || k < 0 || k > n) return 0;
    if (k > n - k) k = n - k;
    unsigned __int128 res = 1;
    for (int64_t i = 1; i <= k; ++i) {
        unsigned __int128 mult = static_cast<unsigned __int128>(n - k + i);
        unsigned __int128 g = static_cast<unsigned __int128>(gcdVal(static_cast<int64_t>(res % static_cast<unsigned __int128>(i)), i));
        unsigned __int128 divI = static_cast<unsigned __int128>(i) / g;
        res = (res / g) * (mult / divI);
        if (res > static_cast<unsigned __int128>(std::numeric_limits<int64_t>::max())) return -1;
    }
    return static_cast<int64_t>(res);
}

int64_t popcntVal(uint64_t x) {
    return static_cast<int64_t>(std::popcount(x));
}

int64_t clzVal(uint64_t x) {
    return static_cast<int64_t>(std::countl_zero(x));
}

int64_t ctzVal(uint64_t x) {
    return static_cast<int64_t>(std::countr_zero(x));
}

} // namespace math_arsenal
} // namespace stdlib
} // namespace nevaarize
