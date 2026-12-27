/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Math.cpp - Nevaarize Math Standard Library Implementation
 */

#include "math.hpp"
#include "math_arsenal.hpp"
#include "runtime.hpp"
#include <cmath>
#include <limits>
#include <vector>

namespace ma = nevaarize::stdlib::math_arsenal;

namespace nevaarize {
namespace stdlib {

namespace {

double requireNumber(const std::vector<Value>& args, size_t index, const char* name) {
    if (index >= args.size() || !args[index].isNumericLike()) {
        throw RuntimeError(std::string("Math function ") + name + " requires numeric arguments");
    }
    return args[index].asDouble();
}

int64_t requireInt(const std::vector<Value>& args, size_t index, const char* name) {
    if (index >= args.size() || !args[index].isNumericLike()) {
        throw RuntimeError(std::string("Math function ") + name + " requires numeric arguments");
    }
    return args[index].isFloat() ? static_cast<int64_t>(args[index].floatVal) : args[index].intVal;
}

std::vector<double> requireDoubleVec(const std::vector<Value>& args, size_t index, const char* name) {
    if (index >= args.size() || !args[index].isArray() || !args[index].arrayVal) {
        throw RuntimeError(std::string("Math function ") + name + " requires array arguments");
    }
    std::vector<double> out;
    out.reserve(args[index].arrayVal->size());
    for (const Value& v : *args[index].arrayVal) {
        if (!v.isNumericLike()) {
            throw RuntimeError(std::string("Math function ") + name + " requires numeric array elements");
        }
        out.push_back(v.asDouble());
    }
    return out;
}

std::vector<std::vector<double>> requireDoubleMat(const std::vector<Value>& args, size_t index, const char* name) {
    if (index >= args.size() || !args[index].isArray() || !args[index].arrayVal) {
        throw RuntimeError(std::string("Math function ") + name + " requires matrix array arguments");
    }
    std::vector<std::vector<double>> out;
    out.reserve(args[index].arrayVal->size());
    for (const Value& row : *args[index].arrayVal) {
        if (!row.isArray() || !row.arrayVal) {
            throw RuntimeError(std::string("Math function ") + name + " requires 2D matrix rows");
        }
        std::vector<double> r;
        r.reserve(row.arrayVal->size());
        for (const Value& v : *row.arrayVal) {
            if (!v.isNumericLike()) {
                throw RuntimeError(std::string("Math function ") + name + " requires numeric matrix elements");
            }
            r.push_back(v.asDouble());
        }
        out.push_back(std::move(r));
    }
    return out;
}

Value toFloatArrayVal(const std::vector<double>& v) {
    std::vector<Value> arr;
    arr.reserve(v.size());
    for (double x : v) arr.push_back(Value::fromFloat(x));
    return Value::fromArray(std::move(arr));
}

Value toFloatMatVal(const std::vector<std::vector<double>>& mat) {
    std::vector<Value> outer;
    outer.reserve(mat.size());
    for (const auto& row : mat) outer.push_back(toFloatArrayVal(row));
    return Value::fromArray(std::move(outer));
}

Value toFftMapVal(const ma::ComplexPair& pair) {
    auto m = std::make_shared<MapInstance>();
    m->entries[Value::fromString("re")] = toFloatArrayVal(pair.re);
    m->entries[Value::fromString("im")] = toFloatArrayVal(pair.im);
    return Value::fromMap(std::move(m));
}

uint64_t& mathRngState() {
    static thread_local uint64_t state = 0x9E3779B97F4A7C15ULL;
    return state;
}

uint64_t mathRngNext() {
    uint64_t& state = mathRngState();
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return state * 2685821657736338717ULL;
}

} // namespace

std::unordered_map<std::string, NativeFunction> getMathLibrary() {
    std::unordered_map<std::string, NativeFunction> funcs;

    auto unary = [&](const char* name, double (*fn)(double), double nanValue = 0.0, bool useNan = false) {
        funcs[name] = [name, fn, nanValue, useNan](Evaluator&, const std::vector<Value>& args) -> Value {
            double value = requireNumber(args, 0, name);
            if (useNan && !std::isfinite(value)) return Value::fromFloat(nanValue);
            return Value::fromFloat(fn(value));
        };
    };

    unary("Abs", [](double x) { return std::abs(x); });
    unary("Sqrt", [](double x) { return std::sqrt(x); });
    unary("Floor", [](double x) { return std::floor(x); });
    unary("Ceil", [](double x) { return std::ceil(x); });
    unary("Round", [](double x) { return std::round(x); });
    unary("Sin", [](double x) { return std::sin(x); });
    unary("Cos", [](double x) { return std::cos(x); });
    unary("Tan", [](double x) { return std::tan(x); });
    unary("Asin", [](double x) { return std::asin(x); });
    unary("Acos", [](double x) { return std::acos(x); });
    unary("Atan", [](double x) { return std::atan(x); });
    unary("Log", [](double x) { return std::log(x); });
    unary("Log10", [](double x) { return std::log10(x); });
    unary("Exp", [](double x) { return std::exp(x); });

    funcs["Pow"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        double base = requireNumber(args, 0, "Pow");
        double exponent = requireNumber(args, 1, "Pow");
        return Value::fromFloat(std::pow(base, exponent));
    };
    funcs["Atan2"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        double y = requireNumber(args, 0, "Atan2");
        double x = requireNumber(args, 1, "Atan2");
        return Value::fromFloat(std::atan2(y, x));
    };
    funcs["Min"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        double a = requireNumber(args, 0, "Min");
        double b = requireNumber(args, 1, "Min");
        return Value::fromFloat(std::min(a, b));
    };
    funcs["Max"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        double a = requireNumber(args, 0, "Max");
        double b = requireNumber(args, 1, "Max");
        return Value::fromFloat(std::max(a, b));
    };
    funcs["Seed"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].isNumericLike()) {
            throw RuntimeError("Math function Seed requires a numeric argument");
        }
        uint64_t state = static_cast<uint64_t>(args[0].intVal);
        mathRngState() = state == 0 ? 0x9E3779B97F4A7C15ULL : state;
        return Value::fromInt(0);
    };
    funcs["Random"] = [](Evaluator&, const std::vector<Value>&) -> Value {
        double value = static_cast<double>(mathRngNext() >> 11) * (1.0 / 9007199254740992.0);
        return Value::fromFloat(value);
    };
    funcs["RandomInt"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].isNumericLike()) {
            throw RuntimeError("Math function RandomInt requires numeric arguments");
        }
        int64_t minVal = 0;
        int64_t maxVal = 100;
        if (args.size() >= 2) {
            minVal = static_cast<int64_t>(requireNumber(args, 0, "RandomInt"));
            maxVal = static_cast<int64_t>(requireNumber(args, 1, "RandomInt"));
        } else {
            maxVal = static_cast<int64_t>(requireNumber(args, 0, "RandomInt"));
        }
        if (minVal > maxVal) std::swap(minVal, maxVal);
        uint64_t span = static_cast<uint64_t>(maxVal) - static_cast<uint64_t>(minVal) + 1ULL;
        uint64_t r = mathRngNext();
        if (span == 0) return Value::fromInt(static_cast<int64_t>(r));
        return Value::fromInt(static_cast<int64_t>(static_cast<uint64_t>(minVal) + (r % span)));
    };
    funcs["PI"] = [](Evaluator&, const std::vector<Value>&) -> Value {
        return Value::fromFloat(3.14159265358979323846);
    };
    funcs["Pi"] = funcs["PI"];
    funcs["E"] = [](Evaluator&, const std::vector<Value>&) -> Value {
        return Value::fromFloat(2.71828182845904523536);
    };
    auto addConst = [&](const char* name, const char* lower) {
        funcs[name] = [lower](Evaluator&, const std::vector<Value>&) -> Value {
            double v = 0.0;
            ma::lookupConstant(lower, v);
            return Value::fromFloat(v);
        };
    };
    addConst("Tau", "tau");
    addConst("Ln2", "ln2");
    addConst("Ln10", "ln10");
    addConst("Sqrt2", "sqrt2");
    addConst("Inf", "inf");
    addConst("NaN", "nan");
    addConst("Eps", "eps");

    // Phase 1: Core numerics and IEEE-754 predicates
    unary("Log2", ma::log2Val);
    unary("Exp2", ma::exp2Val);
    unary("Expm1", ma::expm1Val);
    unary("Log1p", ma::log1pVal);
    unary("Cbrt", ma::cbrtVal);
    unary("Trunc", ma::truncVal);
    unary("Sign", ma::signVal);
    funcs["Hypot"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::hypotVal(requireNumber(a, 0, "Hypot"), requireNumber(a, 1, "Hypot"))); };
    funcs["Fma"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::fmaVal(requireNumber(a, 0, "Fma"), requireNumber(a, 1, "Fma"), requireNumber(a, 2, "Fma"))); };
    funcs["Clamp"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::clampVal(requireNumber(a, 0, "Clamp"), requireNumber(a, 1, "Clamp"), requireNumber(a, 2, "Clamp"))); };
    funcs["Lerp"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::lerpVal(requireNumber(a, 0, "Lerp"), requireNumber(a, 1, "Lerp"), requireNumber(a, 2, "Lerp"))); };
    funcs["CopySign"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::copySignVal(requireNumber(a, 0, "CopySign"), requireNumber(a, 1, "CopySign"))); };
    funcs["IsNaN"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromBool(ma::isNaNVal(requireNumber(a, 0, "IsNaN"))); };
    funcs["IsInf"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromBool(ma::isInfVal(requireNumber(a, 0, "IsInf"))); };
    funcs["IsFinite"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromBool(ma::isFiniteVal(requireNumber(a, 0, "IsFinite"))); };

    // Phase 2: Hyperbolic and special functions
    unary("Sinh", ma::sinhVal);
    unary("Cosh", ma::coshVal);
    unary("Tanh", ma::tanhVal);
    unary("Asinh", ma::asinhVal);
    unary("Acosh", ma::acoshVal);
    unary("Atanh", ma::atanhVal);
    unary("Erf", ma::erfVal);
    unary("Erfc", ma::erfcVal);
    unary("Gamma", ma::gammaVal);
    unary("Lgamma", ma::lgammaVal);
    funcs["Beta"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::betaVal(requireNumber(a, 0, "Beta"), requireNumber(a, 1, "Beta"))); };

    // Phase 3: Number theory, combinatorics, and hardware bit ops
    funcs["Gcd"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::gcdVal(requireInt(a, 0, "Gcd"), requireInt(a, 1, "Gcd"))); };
    funcs["Lcm"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::lcmVal(requireInt(a, 0, "Lcm"), requireInt(a, 1, "Lcm"))); };
    funcs["ModPow"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::modPowVal(requireInt(a, 0, "ModPow"), requireInt(a, 1, "ModPow"), requireInt(a, 2, "ModPow"))); };
    funcs["ModInv"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::modInvVal(requireInt(a, 0, "ModInv"), requireInt(a, 1, "ModInv"))); };
    funcs["IsPrime"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromBool(ma::isPrimeVal(requireInt(a, 0, "IsPrime"))); };
    funcs["NextPrime"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::nextPrimeVal(requireInt(a, 0, "NextPrime"))); };
    funcs["Factorial"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::factorialVal(requireInt(a, 0, "Factorial"))); };
    funcs["Perm"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::permVal(requireInt(a, 0, "Perm"), requireInt(a, 1, "Perm"))); };
    funcs["Comb"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::combVal(requireInt(a, 0, "Comb"), requireInt(a, 1, "Comb"))); };
    funcs["Popcnt"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::popcntVal(static_cast<uint64_t>(requireInt(a, 0, "Popcnt")))); };
    funcs["Clz"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::clzVal(static_cast<uint64_t>(requireInt(a, 0, "Clz")))); };
    funcs["Ctz"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromInt(ma::ctzVal(static_cast<uint64_t>(requireInt(a, 0, "Ctz")))); };

    // Phase 4: Statistics and SIMD linear algebra
    funcs["Sum"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::sumVec(requireDoubleVec(a, 0, "Sum"))); };
    funcs["Mean"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::meanVec(requireDoubleVec(a, 0, "Mean"))); };
    funcs["Variance"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::varianceVec(requireDoubleVec(a, 0, "Variance"))); };
    funcs["StdDev"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::stdDevVec(requireDoubleVec(a, 0, "StdDev"))); };
    funcs["Median"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::medianVec(requireDoubleVec(a, 0, "Median"))); };
    funcs["Quantile"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::quantileVec(requireDoubleVec(a, 0, "Quantile"), requireNumber(a, 1, "Quantile"))); };
    funcs["Covariance"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::covarianceVec(requireDoubleVec(a, 0, "Covariance"), requireDoubleVec(a, 1, "Covariance"))); };
    funcs["Correlation"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::correlationVec(requireDoubleVec(a, 0, "Correlation"), requireDoubleVec(a, 1, "Correlation"))); };
    funcs["Dot"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::dotVec(requireDoubleVec(a, 0, "Dot"), requireDoubleVec(a, 1, "Dot"))); };
    funcs["Norm"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::normVec(requireDoubleVec(a, 0, "Norm"))); };
    funcs["Normalize"] = [](Evaluator&, const std::vector<Value>& a) { return toFloatArrayVal(ma::normalizeVec(requireDoubleVec(a, 0, "Normalize"))); };
    funcs["Cross"] = [](Evaluator&, const std::vector<Value>& a) { return toFloatArrayVal(ma::crossVec3(requireDoubleVec(a, 0, "Cross"), requireDoubleVec(a, 1, "Cross"))); };
    funcs["MatMul"] = [](Evaluator&, const std::vector<Value>& a) { return toFloatMatVal(ma::matMul(requireDoubleMat(a, 0, "MatMul"), requireDoubleMat(a, 1, "MatMul"))); };
    funcs["MatTranspose"] = [](Evaluator&, const std::vector<Value>& a) { return toFloatMatVal(ma::matTranspose(requireDoubleMat(a, 0, "MatTranspose"))); };
    funcs["Det"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::matDet(requireDoubleMat(a, 0, "Det"))); };
    funcs["Solve"] = [](Evaluator&, const std::vector<Value>& a) { return toFloatArrayVal(ma::matSolve(requireDoubleMat(a, 0, "Solve"), requireDoubleVec(a, 1, "Solve"))); };

    // Phase 5: Numerical methods and FFT / IFFT
    funcs["Integrate"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::simpsonIntegrate(requireDoubleVec(a, 0, "Integrate"), requireNumber(a, 1, "Integrate"), requireNumber(a, 2, "Integrate"))); };
    funcs["Diff"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::centralDiff(requireNumber(a, 0, "Diff"), requireNumber(a, 1, "Diff"), requireNumber(a, 2, "Diff"))); };
    funcs["Root"] = [](Evaluator&, const std::vector<Value>& a) { return Value::fromFloat(ma::brentRootFromSamples(requireDoubleVec(a, 0, "Root"), requireDoubleVec(a, 1, "Root"))); };
    funcs["Fft"] = [](Evaluator&, const std::vector<Value>& a) { return toFftMapVal(ma::fftTransform(requireDoubleVec(a, 0, "Fft"), requireDoubleVec(a, 1, "Fft"), false)); };
    funcs["Ifft"] = [](Evaluator&, const std::vector<Value>& a) { return toFftMapVal(ma::fftTransform(requireDoubleVec(a, 0, "Ifft"), requireDoubleVec(a, 1, "Ifft"), true)); };

    return funcs;
}

} // namespace stdlib
} // namespace nevaarize
