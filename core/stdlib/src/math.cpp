/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Math.cpp - Nevaarize Math Standard Library Implementation
 */

#include "math.hpp"
#include "runtime.hpp"
#include <cmath>
#include <limits>

namespace nevaarize {
namespace stdlib {

namespace {

double requireNumber(const std::vector<Value>& args, size_t index, const char* name) {
    if (index >= args.size() || !args[index].isNumericLike()) {
        throw RuntimeError(std::string("Math function ") + name + " requires numeric arguments");
    }
    return args[index].asDouble();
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
    funcs["E"] = [](Evaluator&, const std::vector<Value>&) -> Value {
        return Value::fromFloat(2.71828182845904523536);
    };

    return funcs;
}

} // namespace stdlib
} // namespace nevaarize
