/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * jit_math_bridge.cpp - JIT C bridge for G009 high-performance math arsenal.
 */

#include "jit_internal.hpp"
#include "math_arsenal.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace ma = nevaarize::stdlib::math_arsenal;

namespace {

inline double toDouble(uint64_t bits, int64_t type) {
    if (type == 0) return static_cast<double>(static_cast<int64_t>(bits));
    if (type == 1) {
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(double));
        return d;
    }
    if (type == 2) return (bits & 0xFF) != 0 ? 1.0 : 0.0;
    jit_raise_runtime_error("Math functions require numeric arguments");
    return 0.0;
}

inline int64_t toInt(uint64_t bits, int64_t type) {
    if (type == 0) return static_cast<int64_t>(bits);
    if (type == 1) {
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(double));
        return static_cast<int64_t>(d);
    }
    if (type == 2) return (bits & 0xFF) != 0 ? 1 : 0;
    jit_raise_runtime_error("Math functions require numeric arguments");
    return 0;
}

inline uint64_t fromDouble(double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof(double));
    return bits;
}

std::vector<double> toDoubleVec(void* ptr) {
    std::vector<double> out;
    if (!ptr) return out;
    JITArray* arr = jit_array_from_data(ptr);
    if (!arr || arr->magic != JIT_ARRAY_MAGIC || arr->size <= 0) return out;
    out.reserve(static_cast<size_t>(arr->size));
    for (int64_t i = 0; i < arr->size; ++i) {
        uint8_t et = jit_array_elem_type(arr, i);
        int64_t raw = jit_array_load_value(arr, i);
        if (et == 1) {
            double d = 0.0;
            std::memcpy(&d, &raw, sizeof(double));
            out.push_back(d);
        } else {
            out.push_back(static_cast<double>(raw));
        }
    }
    return out;
}

std::vector<std::vector<double>> toDoubleMat(void* ptr) {
    std::vector<std::vector<double>> out;
    if (!ptr) return out;
    JITArray* arr = jit_array_from_data(ptr);
    if (!arr || arr->magic != JIT_ARRAY_MAGIC || arr->size <= 0) return out;
    out.reserve(static_cast<size_t>(arr->size));
    for (int64_t i = 0; i < arr->size; ++i) {
        if (jit_array_elem_type(arr, i) != 5) return {};
        void* rowPtr = reinterpret_cast<void*>(static_cast<intptr_t>(jit_array_load_value(arr, i)));
        out.push_back(toDoubleVec(rowPtr));
    }
    return out;
}

void* makeFloatArray(const std::vector<double>& v, bool& failed) {
    void* arr = jit_try_alloc_typed_array(static_cast<int64_t>(v.size()), 1);
    if (!arr) {
        failed = true;
        return nullptr;
    }
    for (size_t i = 0; i < v.size(); ++i) {
        uint64_t bits = fromDouble(v[i]);
        arr = jit_array_set_typed(arr, static_cast<int64_t>(i), static_cast<int64_t>(bits), 1);
    }
    return arr;
}

void* makeFloatMatrix(const std::vector<std::vector<double>>& mat) {
    void* outer = jit_try_alloc_typed_array(static_cast<int64_t>(mat.size()), 5);
    if (!outer) jit_raise_runtime_error("Math matrix allocation failed");
    bool failed = false;
    for (size_t i = 0; i < mat.size(); ++i) {
        void* row = makeFloatArray(mat[i], failed);
        if (failed) jit_raise_runtime_error("Math matrix row allocation failed");
        outer = jit_array_set_typed(outer, static_cast<int64_t>(i),
                                    reinterpret_cast<int64_t>(row), 5);
    }
    return outer;
}

void* makeFftMap(const ma::ComplexPair& pair) {
    bool failed = false;
    void* reArr = makeFloatArray(pair.re, failed);
    if (failed) jit_raise_runtime_error("Math FFT allocation failed");
    void* imArr = makeFloatArray(pair.im, failed);
    if (failed) jit_raise_runtime_error("Math FFT allocation failed");
    void* kRe = jit_try_alloc_string_copy("re", 2);
    void* kIm = jit_try_alloc_string_copy("im", 2);
    if (!kRe || !kIm) jit_raise_runtime_error("Math FFT key allocation failed");
    void* map = jit_try_alloc_map(2);
    if (!map) jit_raise_runtime_error("Math FFT map allocation failed");
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(kRe), reinterpret_cast<int64_t>(reArr), 4, 5);
    map = jit_map_set_typed(map, reinterpret_cast<int64_t>(kIm), reinterpret_cast<int64_t>(imArr), 4, 5);
    return map;
}

} // namespace

// Phase 1: Core numerics and IEEE-754 predicates
extern "C" uint64_t jit_math_log2(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::log2Val(toDouble(b, t)));
}
extern "C" uint64_t jit_math_exp2(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::exp2Val(toDouble(b, t)));
}
extern "C" uint64_t jit_math_expm1(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::expm1Val(toDouble(b, t)));
}
extern "C" uint64_t jit_math_log1p(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::log1pVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_cbrt(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::cbrtVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_hypot(uint64_t ab, int64_t at, uint64_t bb, int64_t bt) {
    JITExecutionGuard guard;
    return fromDouble(ma::hypotVal(toDouble(ab, at), toDouble(bb, bt)));
}
extern "C" uint64_t jit_math_fma(uint64_t ab, int64_t at, uint64_t bb, int64_t bt, uint64_t cb, int64_t ct) {
    JITExecutionGuard guard;
    return fromDouble(ma::fmaVal(toDouble(ab, at), toDouble(bb, bt), toDouble(cb, ct)));
}
extern "C" uint64_t jit_math_trunc(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::truncVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_sign(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::signVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_clamp(uint64_t xb, int64_t xt, uint64_t lb, int64_t lt, uint64_t hb, int64_t ht) {
    JITExecutionGuard guard;
    return fromDouble(ma::clampVal(toDouble(xb, xt), toDouble(lb, lt), toDouble(hb, ht)));
}
extern "C" uint64_t jit_math_lerp(uint64_t ab, int64_t at, uint64_t bb, int64_t bt, uint64_t tb, int64_t tt) {
    JITExecutionGuard guard;
    return fromDouble(ma::lerpVal(toDouble(ab, at), toDouble(bb, bt), toDouble(tb, tt)));
}
extern "C" uint64_t jit_math_copysign(uint64_t xb, int64_t xt, uint64_t yb, int64_t yt) {
    JITExecutionGuard guard;
    return fromDouble(ma::copySignVal(toDouble(xb, xt), toDouble(yb, yt)));
}
extern "C" int64_t jit_math_isnan(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::isNaNVal(toDouble(b, t)) ? 1 : 0;
}
extern "C" int64_t jit_math_isinf(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::isInfVal(toDouble(b, t)) ? 1 : 0;
}
extern "C" int64_t jit_math_isfinite(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::isFiniteVal(toDouble(b, t)) ? 1 : 0;
}

// Phase 2: Hyperbolic and special functions
extern "C" uint64_t jit_math_sinh(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::sinhVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_cosh(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::coshVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_tanh(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::tanhVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_asinh(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::asinhVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_acosh(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::acoshVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_atanh(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::atanhVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_erf(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::erfVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_erfc(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::erfcVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_gamma(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::gammaVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_lgamma(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return fromDouble(ma::lgammaVal(toDouble(b, t)));
}
extern "C" uint64_t jit_math_beta(uint64_t ab, int64_t at, uint64_t bb, int64_t bt) {
    JITExecutionGuard guard;
    return fromDouble(ma::betaVal(toDouble(ab, at), toDouble(bb, bt)));
}

// Phase 3: Number theory, combinatorics, and hardware bit ops
extern "C" int64_t jit_math_gcd(uint64_t ab, int64_t at, uint64_t bb, int64_t bt) {
    JITExecutionGuard guard;
    return ma::gcdVal(toInt(ab, at), toInt(bb, bt));
}
extern "C" int64_t jit_math_lcm(uint64_t ab, int64_t at, uint64_t bb, int64_t bt) {
    JITExecutionGuard guard;
    return ma::lcmVal(toInt(ab, at), toInt(bb, bt));
}
extern "C" int64_t jit_math_modpow(uint64_t bb, int64_t bt, uint64_t eb, int64_t et, uint64_t mb, int64_t mt) {
    JITExecutionGuard guard;
    return ma::modPowVal(toInt(bb, bt), toInt(eb, et), toInt(mb, mt));
}
extern "C" int64_t jit_math_modinv(uint64_t ab, int64_t at, uint64_t mb, int64_t mt) {
    JITExecutionGuard guard;
    return ma::modInvVal(toInt(ab, at), toInt(mb, mt));
}
extern "C" int64_t jit_math_isprime(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::isPrimeVal(toInt(b, t)) ? 1 : 0;
}
extern "C" int64_t jit_math_nextprime(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::nextPrimeVal(toInt(b, t));
}
extern "C" int64_t jit_math_factorial(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::factorialVal(toInt(b, t));
}
extern "C" int64_t jit_math_perm(uint64_t nb, int64_t nt, uint64_t kb, int64_t kt) {
    JITExecutionGuard guard;
    return ma::permVal(toInt(nb, nt), toInt(kb, kt));
}
extern "C" int64_t jit_math_comb(uint64_t nb, int64_t nt, uint64_t kb, int64_t kt) {
    JITExecutionGuard guard;
    return ma::combVal(toInt(nb, nt), toInt(kb, kt));
}
extern "C" int64_t jit_math_popcnt(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::popcntVal(static_cast<uint64_t>(toInt(b, t)));
}
extern "C" int64_t jit_math_clz(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::clzVal(static_cast<uint64_t>(toInt(b, t)));
}
extern "C" int64_t jit_math_ctz(uint64_t b, int64_t t) {
    JITExecutionGuard guard;
    return ma::ctzVal(static_cast<uint64_t>(toInt(b, t)));
}

// Phase 4: Statistics and SIMD linear algebra
extern "C" uint64_t jit_math_sum(void* ptr) {
    JITExecutionGuard guard;
    return fromDouble(ma::sumVec(toDoubleVec(ptr)));
}
extern "C" uint64_t jit_math_mean(void* ptr) {
    JITExecutionGuard guard;
    return fromDouble(ma::meanVec(toDoubleVec(ptr)));
}
extern "C" uint64_t jit_math_variance(void* ptr) {
    JITExecutionGuard guard;
    return fromDouble(ma::varianceVec(toDoubleVec(ptr)));
}
extern "C" uint64_t jit_math_stddev(void* ptr) {
    JITExecutionGuard guard;
    return fromDouble(ma::stdDevVec(toDoubleVec(ptr)));
}
extern "C" uint64_t jit_math_median(void* ptr) {
    JITExecutionGuard guard;
    return fromDouble(ma::medianVec(toDoubleVec(ptr)));
}
extern "C" uint64_t jit_math_quantile(void* ptr, uint64_t qb, int64_t qt) {
    JITExecutionGuard guard;
    return fromDouble(ma::quantileVec(toDoubleVec(ptr), toDouble(qb, qt)));
}
extern "C" uint64_t jit_math_covariance(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    return fromDouble(ma::covarianceVec(toDoubleVec(aPtr), toDoubleVec(bPtr)));
}
extern "C" uint64_t jit_math_correlation(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    return fromDouble(ma::correlationVec(toDoubleVec(aPtr), toDoubleVec(bPtr)));
}
extern "C" uint64_t jit_math_dot(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    return fromDouble(ma::dotVec(toDoubleVec(aPtr), toDoubleVec(bPtr)));
}
extern "C" uint64_t jit_math_norm(void* ptr) {
    JITExecutionGuard guard;
    return fromDouble(ma::normVec(toDoubleVec(ptr)));
}
extern "C" void* jit_math_normalize(void* ptr) {
    JITExecutionGuard guard;
    bool failed = false;
    void* out = makeFloatArray(ma::normalizeVec(toDoubleVec(ptr)), failed);
    if (failed) jit_raise_runtime_error("Math normalize allocation failed");
    return out;
}
extern "C" void* jit_math_cross(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    bool failed = false;
    void* out = makeFloatArray(ma::crossVec3(toDoubleVec(aPtr), toDoubleVec(bPtr)), failed);
    if (failed) jit_raise_runtime_error("Math cross allocation failed");
    return out;
}
extern "C" void* jit_math_matmul(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    return makeFloatMatrix(ma::matMul(toDoubleMat(aPtr), toDoubleMat(bPtr)));
}
extern "C" void* jit_math_mattranspose(void* aPtr) {
    JITExecutionGuard guard;
    return makeFloatMatrix(ma::matTranspose(toDoubleMat(aPtr)));
}
extern "C" uint64_t jit_math_det(void* aPtr) {
    JITExecutionGuard guard;
    return fromDouble(ma::matDet(toDoubleMat(aPtr)));
}
extern "C" void* jit_math_solve(void* aPtr, void* bPtr) {
    JITExecutionGuard guard;
    bool failed = false;
    void* out = makeFloatArray(ma::matSolve(toDoubleMat(aPtr), toDoubleVec(bPtr)), failed);
    if (failed) jit_raise_runtime_error("Math solve allocation failed");
    return out;
}

// Phase 5: Numerical methods and FFT / IFFT
extern "C" uint64_t jit_math_integrate(void* ysPtr, uint64_t ab, int64_t at, uint64_t bb, int64_t bt) {
    JITExecutionGuard guard;
    return fromDouble(ma::simpsonIntegrate(toDoubleVec(ysPtr), toDouble(ab, at), toDouble(bb, bt)));
}
extern "C" uint64_t jit_math_diff(uint64_t pb, int64_t pt, uint64_t mb, int64_t mt, uint64_t hb, int64_t ht) {
    JITExecutionGuard guard;
    return fromDouble(ma::centralDiff(toDouble(pb, pt), toDouble(mb, mt), toDouble(hb, ht)));
}
extern "C" uint64_t jit_math_root(void* xsPtr, void* ysPtr) {
    JITExecutionGuard guard;
    return fromDouble(ma::brentRootFromSamples(toDoubleVec(xsPtr), toDoubleVec(ysPtr)));
}
extern "C" void* jit_math_fft(void* rePtr, void* imPtr) {
    JITExecutionGuard guard;
    return makeFftMap(ma::fftTransform(toDoubleVec(rePtr), toDoubleVec(imPtr), false));
}
extern "C" void* jit_math_ifft(void* rePtr, void* imPtr) {
    JITExecutionGuard guard;
    return makeFftMap(ma::fftTransform(toDoubleVec(rePtr), toDoubleVec(imPtr), true));
}
