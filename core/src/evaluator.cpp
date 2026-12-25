/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Evaluator.cpp - Native C++26 Reference AST Evaluator Oracle
 *
 * Implements exact Nevaarize language semantics in pure C++26 without JIT
 * code generation so differential tests can cross-check JIT output against
 * an independent native oracle.
 */

#include "evaluator.hpp"
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"
#include "thread_stack.hpp"
#include "grammar.hpp"
#include "console.hpp"
#include "stdio_io.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "harness.hpp"
#include "job_store.hpp"
#include "io.hpp"
#include "math.hpp"
#include "time.hpp"
#include "string.hpp"
#include "json.hpp"
#include "csv.hpp"
#include "claw.hpp"
#include "ai.hpp"
#include "buffer.hpp"
#include "views.hpp"
#include "system.hpp"
#include "net.hpp"
#include "sync.hpp"
#include "orchestrator.hpp"
#include "regex_engine.hpp"
#include "simd.hpp"
#include "crypto.hpp"
#include "path_util.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#if defined(__linux__)
#include <pthread.h>
#endif
#include <unordered_set>

namespace nevaarize {

Evaluator::Evaluator() {
    int64_t configured = parseI64Env("NEVAARIZE_EVALUATOR_MAX_CALL_DEPTH", 16384);
    maxCallDepth = configured < 0 ? 0 : configured;
#if defined(__linux__)
    void* stackAddr = nullptr;
    size_t stackSize = 0;
    if (queryCurrentThreadStack(stackAddr, stackSize) &&
        stackAddr != nullptr && stackSize > 0) {
        constexpr size_t kSafetyMargin = 1024 * 1024;
        uintptr_t low = reinterpret_cast<uintptr_t>(stackAddr);
        stackGuardLow = low + (stackSize > kSafetyMargin * 2 ? kSafetyMargin : stackSize / 2);
    }
#endif
}

std::string Evaluator::formatValue(const Value& val) {
    switch (val.type) {
        case ValueType::NIL:
            return "nil";
        case ValueType::BOOL:
            return val.boolVal ? "1" : "0";
        case ValueType::INT:
            return nevaarize::formatDecimal(val.intVal);
        case ValueType::FLOAT: {
            double d = val.floatVal;
            if (std::isfinite(d) && d >= -9007199254740992.0 && d <= 9007199254740992.0 &&
                d == static_cast<double>(static_cast<int64_t>(d))) {
                return nevaarize::stdio_io::formatDoubleFixed1(d);
            }
            return nevaarize::stdio_io::formatDoubleDefault(d);
        }
        case ValueType::STRING:
            return val.stringVal ? *val.stringVal : "";
        case ValueType::ARRAY:
        case ValueType::MAP:
        case ValueType::STRUCT_INSTANCE:
        case ValueType::FUNCTION:
        case ValueType::NATIVE_FUNCTION:
        case ValueType::ASYNC_HANDLE:
            return val.toString();
        default:
            return "<unknown>";
    }
}

void Evaluator::updateLocation(const AST& ast, const ASTNode& node) {
    if (frames.empty()) return;
    EvalFrame& frame = frames.back();
    auto fileIt = astFiles.find(&ast);
    if (fileIt != astFiles.end() && !fileIt->second.empty()) {
        frame.file = fileIt->second;
    } else if (!sourcePath.empty()) {
        frame.file = sourcePath;
    } else {
        frame.file = "<input>";
    }
    frame.line = node.line;
    frame.column = node.column;
}

std::string Evaluator::formatTrace() const {
    std::string out;
    size_t count = 0;
    EvalFrame previous;
    bool hasPrevious = false;
    for (auto it = frames.rbegin(); it != frames.rend() && count < 16; ++it) {
        const EvalFrame& frame = *it;
        if (frame.line <= 0 && frame.column <= 0) continue;
        if (hasPrevious && previous.function == frame.function &&
            previous.line == frame.line && previous.column == frame.column) {
            continue;
        }
        out += "  at ";
        out += frame.function.empty() ? "<unknown>" : frame.function;
        out += " (";
        out += frame.file.empty() ? "<input>" : frame.file;
        if (frame.line > 0) {
            out += ":";
            out += std::to_string(frame.line);
            if (frame.column > 0) {
                out += ":";
                out += std::to_string(frame.column);
            }
        }
        out += ")\n";
        previous = frame;
        hasPrevious = true;
        ++count;
    }
    return out;
}

void Evaluator::execute(const AST& ast) {
    if (ast.root() == INVALID_NODE) return;
    const ASTNode& root = ast.get(ast.root());
    frames.clear();
    EvalFrame topFrame;
    topFrame.function = "<top-level>";
    topFrame.file = sourcePath.empty() ? "<input>" : sourcePath;
    frames.push_back(topFrame);
    astFiles[&ast] = topFrame.file;
    try {
        for (NodeIndex child : root.children) {
            executeStatement(ast, child, context.globalEnv);
        }
    } catch (const ThrownValueSignal& sig) {
        nevaarize::console::err << "Unhandled Exception: " << formatValue(sig.value) << nevaarize::console::endl;
        std::string trace = !sig.trace.empty() ? sig.trace : formatTrace();
        if (!trace.empty()) nevaarize::console::err << trace;
        frames.clear();
        throw RuntimeError("Unhandled Nevaarize exception");
    } catch (const RuntimeError& err) {
        std::string trace = !err.trace.empty() ? err.trace : formatTrace();
        std::string message = err.what();
        if (!trace.empty()) {
            message += "\n";
            message += trace;
        }
        frames.clear();
        throw RuntimeError(message, err.line, err.column);
    } catch (...) {
        frames.clear();
        throw;
    }
}

Value Evaluator::invokeFunction(const FunctionDef& fn, const std::vector<Value>& args) {
    if (maxCallDepth > 0 && callDepth >= maxCallDepth) {
        throw RuntimeError("Maximum call stack depth exceeded");
    }
#if defined(__linux__)
    if (stackGuardLow != 0 &&
        reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) <= stackGuardLow) {
        throw RuntimeError("Maximum call stack depth exceeded");
    }
#endif
    callDepth++;
    auto localEnv = std::make_shared<Environment>(fn.closure ? fn.closure : context.globalEnv);
    for (size_t i = 0; i < fn.params.size(); ++i) {
        localEnv->define(fn.params[i], i < args.size() ? args[i] : Value::nil());
    }

    EvalFrame callFrame;
    callFrame.function = fn.name;
    callFrame.file = sourcePath.empty() ? "<input>" : sourcePath;
    if (fn.moduleAST) {
        auto fileIt = astFiles.find(fn.moduleAST.get());
        if (fileIt != astFiles.end() && !fileIt->second.empty()) callFrame.file = fileIt->second;
    }
    frames.push_back(callFrame);

    Value result = Value::nil();
    activeGlobalReads.emplace_back();
    try {
        try {
            if (fn.moduleAST && fn.bodyIndex != INVALID_NODE) {
                executeStatement(*fn.moduleAST, fn.bodyIndex, localEnv);
            }
        } catch (const ReturnException& ret) {
            result = ret.value;
        }
    } catch (const RuntimeError& err) {
        RuntimeError propagated = err;
        if (propagated.trace.empty()) propagated.trace = formatTrace();
        activeGlobalReads.pop_back();
        callDepth--;
        frames.pop_back();
        throw propagated;
    } catch (...) {
        activeGlobalReads.pop_back();
        callDepth--;
        frames.pop_back();
        throw;
    }
    activeGlobalReads.pop_back();
    callDepth--;
    frames.pop_back();
    return result;
}

Value Evaluator::evalUnary(UnaryOp op, const Value& operand) {
    switch (op) {
        case UnaryOp::NEG:
            if (operand.isFloat()) return Value::fromFloat(-operand.floatVal);
            if (operand.isInt()) {
                return Value::fromInt(static_cast<int64_t>(0ULL - static_cast<uint64_t>(operand.intVal)));
            }
            throw RuntimeError("Unary negation requires numeric operand");
        case UnaryOp::NOT:
            return Value::fromInt(operand.isTruthy() ? 0 : 1);
        case UnaryOp::BIT_NOT:
            if (!operand.isInt()) throw RuntimeError("Bitwise NOT requires integer operand");
            return Value::fromInt(static_cast<int64_t>(~static_cast<uint64_t>(operand.intVal)));
        default:
            throw RuntimeError("Unsupported unary operator");
    }
}

Value Evaluator::evalBinary(BinaryOp op, const Value& lhs, const Value& rhs) {
    auto isNumericLike = [](const Value& v) { return v.isNumber() || v.isBool(); };
    if (op == BinaryOp::ADD && (lhs.isString() || rhs.isString())) {
        return Value::fromString(formatValue(lhs) + formatValue(rhs));
    }

    if (lhs.isString() && rhs.isString()) {
        const std::string& a = lhs.stringVal ? *lhs.stringVal : "";
        const std::string& b = rhs.stringVal ? *rhs.stringVal : "";
        switch (op) {
            case BinaryOp::EQ:  return Value::fromInt(a == b ? 1 : 0);
            case BinaryOp::NEQ: return Value::fromInt(a != b ? 1 : 0);
            case BinaryOp::LT:  return Value::fromInt(a < b ? 1 : 0);
            case BinaryOp::LTE: return Value::fromInt(a <= b ? 1 : 0);
            case BinaryOp::GT:  return Value::fromInt(a > b ? 1 : 0);
            case BinaryOp::GTE: return Value::fromInt(a >= b ? 1 : 0);
            default:
                throw RuntimeError("Unsupported string binary operation");
        }
    }

    if (!isNumericLike(lhs) || !isNumericLike(rhs)) {
        if (op == BinaryOp::EQ || op == BinaryOp::NEQ) {
            bool equal = (lhs.type == rhs.type) && (lhs == rhs);
            return Value::fromInt((op == BinaryOp::EQ) == equal ? 1 : 0);
        }
        if (lhs.isString() || rhs.isString()) {
            throw RuntimeError("Unsupported string binary operation");
        }
        throw RuntimeError("Operands must be numeric for arithmetic comparison");
    }

    auto numericDouble = [](const Value& v) -> double {
        if (v.isFloat()) return v.floatVal;
        if (v.isBool()) return v.boolVal ? 1.0 : 0.0;
        return static_cast<double>(v.intVal);
    };

    if (lhs.isFloat() || rhs.isFloat()) {
        double a = numericDouble(lhs);
        double b = numericDouble(rhs);
        switch (op) {
            case BinaryOp::ADD: return Value::fromFloat(a + b);
            case BinaryOp::SUB: return Value::fromFloat(a - b);
            case BinaryOp::MUL: return Value::fromFloat(a * b);
            case BinaryOp::DIV: return Value::fromFloat(a / b);
            case BinaryOp::EQ:  return Value::fromInt(a == b ? 1 : 0);
            case BinaryOp::NEQ: return Value::fromInt(a != b ? 1 : 0);
            case BinaryOp::LT:  return Value::fromInt(a < b ? 1 : 0);
            case BinaryOp::LTE: return Value::fromInt(a <= b ? 1 : 0);
            case BinaryOp::GT:  return Value::fromInt(a > b ? 1 : 0);
            case BinaryOp::GTE: return Value::fromInt(a >= b ? 1 : 0);
            default:
                throw RuntimeError("Unsupported float binary operation");
        }
    }

    int64_t a = lhs.isBool() ? (lhs.boolVal ? 1 : 0) : lhs.intVal;
    int64_t b = rhs.isBool() ? (rhs.boolVal ? 1 : 0) : rhs.intVal;
    uint64_t ua = static_cast<uint64_t>(a);
    uint64_t ub = static_cast<uint64_t>(b);

    switch (op) {
        case BinaryOp::ADD: return Value::fromInt(static_cast<int64_t>(ua + ub));
        case BinaryOp::SUB: return Value::fromInt(static_cast<int64_t>(ua - ub));
        case BinaryOp::MUL: return Value::fromInt(static_cast<int64_t>(ua * ub));
        case BinaryOp::DIV:
            if (b == 0) throw RuntimeError("Division by zero");
            if (a == std::numeric_limits<int64_t>::min() && b == -1) {
                throw RuntimeError("Signed integer division overflow");
            }
            return Value::fromInt(a / b);
        case BinaryOp::MOD:
            if (b == 0) throw RuntimeError("Division by zero");
            if (a == std::numeric_limits<int64_t>::min() && b == -1) {
                throw RuntimeError("Signed integer division overflow");
            }
            return Value::fromInt(a % b);
        case BinaryOp::BIT_AND: return Value::fromInt(static_cast<int64_t>(ua & ub));
        case BinaryOp::BIT_OR:  return Value::fromInt(static_cast<int64_t>(ua | ub));
        case BinaryOp::BIT_XOR: return Value::fromInt(static_cast<int64_t>(ua ^ ub));
        case BinaryOp::SHL:     return Value::fromInt(static_cast<int64_t>(ua << (ub & 63ULL)));
        case BinaryOp::SHR:     return Value::fromInt(static_cast<int64_t>(ua >> (ub & 63ULL)));
        case BinaryOp::EQ:      return Value::fromInt(a == b ? 1 : 0);
        case BinaryOp::NEQ:     return Value::fromInt(a != b ? 1 : 0);
        case BinaryOp::LT:      return Value::fromInt(a < b ? 1 : 0);
        case BinaryOp::LTE:     return Value::fromInt(a <= b ? 1 : 0);
        case BinaryOp::GT:      return Value::fromInt(a > b ? 1 : 0);
        case BinaryOp::GTE:     return Value::fromInt(a >= b ? 1 : 0);
        default:
            throw RuntimeError("Unsupported binary operator");
    }
}

void Evaluator::ensureMap(const Value& v, const char* opName) {
    if (!v.isMap() || !v.mapVal) {
        throw RuntimeError(std::string("Expected map in ") + opName);
    }
}

void Evaluator::ensureArray(const Value& v, const char* opName) {
    if (!v.isArray() || !v.arrayVal) {
        throw RuntimeError(std::string("Expected array in ") + opName);
    }
}

std::vector<Value> Evaluator::evaluateArgs(const AST& ast, const ASTNode& node,
                                           const std::shared_ptr<Environment>& env) {
    std::vector<Value> args;
    args.reserve(node.children.size());
    for (NodeIndex child : node.children) {
        args.push_back(evaluateExpression(ast, child, env));
    }
    return args;
}

static bool evaluatorIsValidUtf8(const std::string& text) {
    const unsigned char* data = reinterpret_cast<const unsigned char*>(text.data());
    size_t len = text.size();
    size_t i = 0;
    while (i < len) {
        unsigned char c = data[i];
        if (c <= 0x7F) {
            i += 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= len || (data[i + 1] & 0xC0) != 0x80) return false;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= len) return false;
            unsigned char c1 = data[i + 1], c2 = data[i + 2];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 >= 0xA0) return false;
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= len) return false;
            unsigned char c1 = data[i + 1], c2 = data[i + 2], c3 = data[i + 3];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 >= 0x90) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

static std::string evaluatorTrim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && nevaarize::ascii::isSpace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && nevaarize::ascii::isSpace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

static std::string evaluatorRepeatString(const std::string& unit, int64_t count) {
    if (count <= 0 || unit.empty()) return "";
    if (static_cast<size_t>(count) > std::numeric_limits<size_t>::max() / unit.size()) {
        throw RuntimeError("String repetition length overflow");
    }
    std::string out;
    out.reserve(unit.size() * static_cast<size_t>(count));
    for (int64_t i = 0; i < count; ++i) out.append(unit);
    return out;
}

static std::string evaluatorStringifyValue(const Value& v, int depth, std::unordered_set<const void*>& active) {
    if (depth > 128) return "...";
    switch (v.type) {
        case ValueType::NIL: return "nil";
        case ValueType::BOOL: return v.boolVal ? "true" : "false";
        case ValueType::INT: return nevaarize::formatDecimal(v.intVal);
        case ValueType::FLOAT: {
            double d = v.floatVal;
            if (std::isfinite(d) && d >= -9007199254740992.0 && d <= 9007199254740992.0 &&
                d == static_cast<double>(static_cast<int64_t>(d))) {
                return nevaarize::stdio_io::formatDoubleFixed1(d);
            }
            return nevaarize::stdio_io::formatDoubleDefault(d);
        }
        case ValueType::STRING: return v.stringVal ? *v.stringVal : "";
        case ValueType::ARRAY: {
            if (!v.arrayVal) return "[]";
            if (!active.insert(v.arrayVal.get()).second) return "[...]";
            std::string out = "[";
            for (size_t i = 0; i < v.arrayVal->size(); ++i) {
                if (i > 0) out += ", ";
                out += evaluatorStringifyValue((*v.arrayVal)[i], depth + 1, active);
            }
            out += "]";
            active.erase(v.arrayVal.get());
            return out;
        }
        case ValueType::MAP: {
            if (!v.mapVal) return "{}";
            if (!active.insert(v.mapVal.get()).second) return "{...}";
            std::string out = "{";
            bool first = true;
            for (const auto& [key, val] : v.mapVal->entries) {
                if (!first) out += ", ";
                first = false;
                out += evaluatorStringifyValue(key, depth + 1, active);
                out += ": ";
                out += evaluatorStringifyValue(val, depth + 1, active);
            }
            out += "}";
            active.erase(v.mapVal.get());
            return out;
        }
        case ValueType::STRUCT_INSTANCE:
            return "[Struct]";
        default:
            return v.toString();
    }
}

static std::string evaluatorStringifyScalar(const Value& v) {
    std::unordered_set<const void*> active;
    return evaluatorStringifyValue(v, 0, active);
}

Value Evaluator::convertBuiltin(const std::string& name, const Value& value) {
    if (name == "int") {
        switch (value.type) {
            case ValueType::INT: return value;
            case ValueType::BOOL: return Value::fromInt(value.boolVal ? 1 : 0);
            case ValueType::FLOAT: {
                double d = value.floatVal;
                if (!std::isfinite(d) || d >= 9223372036854775808.0 || d < -9223372036854775808.0) {
                    throw RuntimeError("Cannot convert non-finite or out-of-range float to int");
                }
                return Value::fromInt(static_cast<int64_t>(d));
            }
            case ValueType::STRING: {
                if (!value.stringVal || value.stringVal->empty()) {
                    throw RuntimeError("Cannot convert empty or invalid string to int");
                }
                const std::string& text = *value.stringVal;
                int64_t parsed = 0;
                if (!nevaarize::parseSignedDecimal(text, parsed)) {
                    throw RuntimeError("Invalid integer string");
                }
                return Value::fromInt(parsed);
            }
            default:
                throw RuntimeError("Cannot convert value to int");
        }
    }
    if (name == "float") {
        switch (value.type) {
            case ValueType::FLOAT: return value;
            case ValueType::INT: return Value::fromFloat(static_cast<double>(value.intVal));
            case ValueType::BOOL: return Value::fromFloat(value.boolVal ? 1.0 : 0.0);
            case ValueType::STRING: {
                if (!value.stringVal || value.stringVal->empty()) {
                    throw RuntimeError("Cannot convert empty or invalid string to float");
                }
                const std::string& text = *value.stringVal;
                double parsed = 0.0;
                if (!nevaarize::stdio_io::parseDoubleStrict(text, parsed)) {
                    throw RuntimeError("Invalid float string");
                }
                return Value::fromFloat(parsed);
            }
            default:
                throw RuntimeError("Cannot convert value to float");
        }
    }
    if (name == "str") {
        if (value.type == ValueType::STRING) return value;
        return Value::fromString(evaluatorStringifyScalar(value));
    }
    throw RuntimeError("Unknown conversion builtin: " + name);
}

Value Evaluator::evalCoreMemberCall(const std::string& memberName, const Value& target,
                                    const std::vector<Value>& args) {
    if (memberName == "size" || memberName == "length") {
        if (target.isArray() && target.arrayVal) return Value::fromInt(static_cast<int64_t>(target.arrayVal->size()));
        if (target.isMap() && target.mapVal) return Value::fromInt(static_cast<int64_t>(target.mapVal->entries.size()));
        if (target.isString() && target.stringVal) return Value::fromInt(static_cast<int64_t>(target.stringVal->size()));
        return Value::fromInt(0);
    }
    if (memberName == "byteLength") {
        if (target.isString() && target.stringVal) return Value::fromInt(static_cast<int64_t>(target.stringVal->size()));
        return Value::fromInt(0);
    }
    if (memberName == "push" && target.isArray() && target.arrayVal) {
        if (!args.empty()) target.arrayVal->push_back(args[0]);
        return target;
    }
    if (memberName == "pop" && target.isArray() && target.arrayVal) {
        if (target.arrayVal->empty()) return Value::nil();
        Value last = target.arrayVal->back();
        target.arrayVal->pop_back();
        return last;
    }
    if (memberName == "has" && target.isMap() && target.mapVal) {
        if (args.empty()) return Value::fromInt(0);
        return Value::fromInt(target.mapVal->entries.count(args[0]) ? 1 : 0);
    }
    if (memberName == "remove" && target.isMap() && target.mapVal) {
        if (args.empty()) return Value::fromInt(0);
        return Value::fromInt(static_cast<int64_t>(target.mapVal->entries.erase(args[0])));
    }
    if (memberName == "remove" && target.isArray() && target.arrayVal) {
        if (args.empty() || !args[0].isInt()) return Value::fromInt(0);
        int64_t index = args[0].intVal;
        if (index < 0) index += static_cast<int64_t>(target.arrayVal->size());
        if (index < 0 || static_cast<size_t>(index) >= target.arrayVal->size()) return Value::fromInt(0);
        target.arrayVal->erase(target.arrayVal->begin() + index);
        return Value::fromInt(1);
    }
    if (memberName == "keys" && target.isMap() && target.mapVal) {
        std::vector<Value> keys;
        keys.reserve(target.mapVal->entries.size());
        for (const auto& kv : target.mapVal->entries) keys.push_back(kv.first);
        return Value::fromArray(std::move(keys));
    }
    if (memberName == "values" && target.isMap() && target.mapVal) {
        std::vector<Value> values;
        values.reserve(target.mapVal->entries.size());
        for (const auto& kv : target.mapVal->entries) values.push_back(kv.second);
        return Value::fromArray(std::move(values));
    }
    if (memberName == "sum" && target.isArray() && target.arrayVal) {
        double sum = 0.0;
        for (const auto& v : *target.arrayVal) sum += v.asDouble();
        return Value::fromFloat(sum);
    }
    if (memberName == "max" && target.isArray() && target.arrayVal) {
        if (target.arrayVal->empty()) return Value::fromFloat(0.0);
        double best = (*target.arrayVal)[0].asDouble();
        for (const auto& v : *target.arrayVal) best = std::max(best, v.asDouble());
        return Value::fromFloat(best);
    }
    if (memberName == "min" && target.isArray() && target.arrayVal) {
        if (target.arrayVal->empty()) return Value::fromFloat(0.0);
        double best = (*target.arrayVal)[0].asDouble();
        for (const auto& v : *target.arrayVal) best = std::min(best, v.asDouble());
        return Value::fromFloat(best);
    }
    if (memberName == "mean" && target.isArray() && target.arrayVal) {
        if (target.arrayVal->empty()) return Value::fromFloat(0.0);
        double sum = 0.0;
        for (const auto& v : *target.arrayVal) sum += v.asDouble();
        return Value::fromFloat(sum / static_cast<double>(target.arrayVal->size()));
    }
    if (memberName == "argmax" && target.isArray() && target.arrayVal) {
        int64_t bestIdx = 0;
        double best = target.arrayVal->empty() ? 0.0 : (*target.arrayVal)[0].asDouble();
        for (size_t i = 1; i < target.arrayVal->size(); ++i) {
            double x = (*target.arrayVal)[i].asDouble();
            if (x > best) { best = x; bestIdx = static_cast<int64_t>(i); }
        }
        return Value::fromInt(bestIdx);
    }
    if (memberName == "argmin" && target.isArray() && target.arrayVal) {
        int64_t bestIdx = 0;
        double best = target.arrayVal->empty() ? 0.0 : (*target.arrayVal)[0].asDouble();
        for (size_t i = 1; i < target.arrayVal->size(); ++i) {
            double x = (*target.arrayVal)[i].asDouble();
            if (x < best) { best = x; bestIdx = static_cast<int64_t>(i); }
        }
        return Value::fromInt(bestIdx);
    }
    if (target.isArray() && target.arrayVal &&
        (memberName == "add" || memberName == "sub" || memberName == "mul" ||
         memberName == "dot" || memberName == "scale")) {
        auto containsFloat = [](const Value& v) -> bool {
            if (!v.isArray() || !v.arrayVal) return false;
            for (const auto& item : *v.arrayVal) if (item.isFloat()) return true;
            return false;
        };
        if (memberName == "dot") {
            if (args.empty() || !args[0].isArray() || !args[0].arrayVal) return Value::fromFloat(0.0);
            const auto& b = *args[0].arrayVal;
            size_t n = std::min(target.arrayVal->size(), b.size());
            double sum = 0.0;
            for (size_t i = 0; i < n; ++i) sum += (*target.arrayVal)[i].asDouble() * b[i].asDouble();
            return Value::fromFloat(sum);
        }
        if (memberName == "scale") {
            if (args.empty()) return target;
            bool useFloat = containsFloat(target) || args[0].isFloat();
            std::vector<Value> out;
            out.reserve(target.arrayVal->size());
            for (const auto& item : *target.arrayVal) {
                if (useFloat) out.push_back(Value::fromFloat(item.asDouble() * args[0].asDouble()));
                else out.push_back(Value::fromInt(item.intVal * args[0].intVal));
            }
            return Value::fromArray(std::move(out));
        }
        if (args.empty() || !args[0].isArray() || !args[0].arrayVal) return Value::fromArray({});
        const auto& b = *args[0].arrayVal;
        size_t n = std::min(target.arrayVal->size(), b.size());
        bool useFloat = containsFloat(target) || containsFloat(args[0]);
        std::vector<Value> out;
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            if (useFloat) {
                double av = (*target.arrayVal)[i].asDouble();
                double bv = b[i].asDouble();
                double r = memberName == "add" ? av + bv : (memberName == "sub" ? av - bv : av * bv);
                out.push_back(Value::fromFloat(r));
            } else {
                int64_t av = (*target.arrayVal)[i].intVal;
                int64_t bv = b[i].intVal;
                int64_t r = memberName == "add" ? av + bv : (memberName == "sub" ? av - bv : av * bv);
                out.push_back(Value::fromInt(r));
            }
        }
        return Value::fromArray(std::move(out));
    }
    if (target.isArray() && target.arrayVal && memberName == "join") {
        std::string delim = (!args.empty() && args[0].isString() && args[0].stringVal) ? *args[0].stringVal : "";
        std::string out;
        for (size_t i = 0; i < target.arrayVal->size(); ++i) {
            if (i > 0) out += delim;
            const Value& item = (*target.arrayVal)[i];
            if (item.isString() && item.stringVal) out += *item.stringVal;
        }
        return Value::fromString(std::move(out));
    }
    if (target.isString() && target.stringVal) {
        const std::string& text = *target.stringVal;
        auto argString = [&](size_t index) -> std::string {
            if (index >= args.size()) return "";
            if (args[index].isString() && args[index].stringVal) return *args[index].stringVal;
            if (args[index].isNil()) return "";
            return evaluatorStringifyScalar(args[index]);
        };
        if (memberName == "toUpperCase" || memberName == "ToUpperCase") {
            std::string out = text;
            for (char& ch : out) ch = static_cast<char>(nevaarize::ascii::toUpper(static_cast<unsigned char>(ch)));
            return Value::fromString(std::move(out));
        }
        if (memberName == "toLowerCase" || memberName == "ToLowerCase") {
            std::string out = text;
            for (char& ch : out) ch = static_cast<char>(nevaarize::ascii::toLower(static_cast<unsigned char>(ch)));
            return Value::fromString(std::move(out));
        }
        if (memberName == "trim" || memberName == "Trim") {
            return Value::fromString(evaluatorTrim(text));
        }
        if (memberName == "split" || memberName == "Split") {
            std::string delim = argString(0);
            std::vector<Value> parts;
            if (delim.empty()) {
                for (char c : text) parts.push_back(Value::fromString(std::string(1, c)));
            } else {
                size_t scan = 0;
                size_t segmentStart = 0;
                while (scan + delim.size() <= text.size()) {
                    if (text.compare(scan, delim.size(), delim) == 0) {
                        parts.push_back(Value::fromString(text.substr(segmentStart, scan - segmentStart)));
                        scan += delim.size();
                        segmentStart = scan;
                    } else {
                        ++scan;
                    }
                }
                parts.push_back(Value::fromString(text.substr(segmentStart)));
            }
            return Value::fromArray(std::move(parts));
        }
        if (memberName == "replace" || memberName == "Replace") {
            std::string from = argString(0);
            std::string to = args.size() >= 2 ? argString(1) : "";
            if (from.empty()) return Value::fromString(text);
            std::string out;
            size_t scan = 0;
            size_t segmentStart = 0;
            while (scan + from.size() <= text.size()) {
                if (text.compare(scan, from.size(), from) == 0) {
                    out.append(text, segmentStart, scan - segmentStart);
                    out += to;
                    scan += from.size();
                    segmentStart = scan;
                } else {
                    ++scan;
                }
            }
            out.append(text, segmentStart, std::string::npos);
            return Value::fromString(std::move(out));
        }
        if (memberName == "substring" || memberName == "Substring") {
            int64_t start = args.size() > 0 ? args[0].intVal : 0;
            int64_t length = args.size() > 1 ? args[1].intVal : 0;
            if (start < 0) start = 0;
            if (start >= static_cast<int64_t>(text.size())) return Value::fromString("");
            if (length < 0) length = 0;
            size_t actual = static_cast<size_t>(std::min<int64_t>(length, static_cast<int64_t>(text.size()) - start));
            return Value::fromString(text.substr(static_cast<size_t>(start), actual));
        }
        if (memberName == "charAt" || memberName == "CharAt") {
            int64_t index = args.empty() ? -1 : args[0].intVal;
            if (index < 0 || static_cast<size_t>(index) >= text.size()) return Value::fromString("");
            return Value::fromString(text.substr(static_cast<size_t>(index), 1));
        }
        if (memberName == "charCodeAt" || memberName == "CharCodeAt") {
            int64_t index = args.empty() ? -1 : args[0].intVal;
            if (index < 0 || static_cast<size_t>(index) >= text.size()) return Value::fromInt(-1);
            return Value::fromInt(static_cast<int64_t>(static_cast<unsigned char>(text[static_cast<size_t>(index)])));
        }
        if (memberName == "contains" || memberName == "Contains") {
            return Value::fromInt(text.find(argString(0)) != std::string::npos ? 1 : 0);
        }
        if (memberName == "indexOf" || memberName == "IndexOf") {
            size_t pos = text.find(argString(0));
            return Value::fromInt(pos == std::string::npos ? -1 : static_cast<int64_t>(pos));
        }
        if (memberName == "startsWith" || memberName == "StartsWith") {
            std::string prefix = argString(0);
            return Value::fromInt(text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0 ? 1 : 0);
        }
        if (memberName == "endsWith" || memberName == "EndsWith") {
            std::string suffix = argString(0);
            return Value::fromInt(text.size() >= suffix.size() &&
                                  text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0 ? 1 : 0);
        }
        if (memberName == "repeat" || memberName == "Repeat") {
            int64_t count = args.empty() ? 0 : args[0].intVal;
            return Value::fromString(evaluatorRepeatString(text, count));
        }
        if (memberName == "isValidUtf8" || memberName == "IsValidUtf8") {
            return Value::fromInt(evaluatorIsValidUtf8(text) ? 1 : 0);
        }
    }
    throw RuntimeError("Unsupported method in reference evaluator: " + memberName);
}

Value Evaluator::evalMemberCall(const AST& ast, const ASTNode& node, const ASTNode& callee,
                                const std::shared_ptr<Environment>& env, bool& handled) {
    handled = true;
    if (callee.left == INVALID_NODE) {
        handled = false;
        return Value::nil();
    }
    Value target = evaluateExpression(ast, callee.left, env);
    std::vector<Value> args = evaluateArgs(ast, node, env);
    return evalCoreMemberCall(callee.name, target, args);
}

static uint64_t& evaluatorRngState() {
    static thread_local uint64_t state = 0x9E3779B97F4A7C15ULL;
    return state;
}

static uint64_t evaluatorRngNext() {
    uint64_t& state = evaluatorRngState();
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return state * 2685821657736338717ULL;
}

static int evaluatorDecodeUtf8(const unsigned char* data, size_t len, size_t pos, uint32_t& cp) {
    if (pos >= len) return 0;
    unsigned char c = data[pos];
    if (c <= 0x7F) { cp = c; return 1; }
    if (c >= 0xC2 && c <= 0xDF) {
        if (pos + 1 >= len || (data[pos + 1] & 0xC0) != 0x80) return -1;
        cp = ((c & 0x1F) << 6) | (data[pos + 1] & 0x3F);
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        if (pos + 2 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return -1;
        if (c == 0xE0 && c1 < 0xA0) return -1;
        if (c == 0xED && c1 >= 0xA0) return -1;
        cp = ((c & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (pos + 3 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2], c3 = data[pos + 3];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return -1;
        if (c == 0xF0 && c1 < 0x90) return -1;
        if (c == 0xF4 && c1 >= 0x90) return -1;
        cp = ((c & 0x07) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
        return 4;
    }
    return -1;
}

static std::string evaluatorLower(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
    return name;
}

static std::string evaluatorJsonEscape(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(hex[(c >> 4) & 0xF]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

static void evaluatorAppendJson(std::string& out, const Value& val, int depth) {
    size_t limit = maxJsonDepthLimit();
    if (limit != 0 && static_cast<size_t>(depth) > limit) { out += "null"; return; }
    if (val.isNil()) { out += "null"; return; }
    if (val.isBool()) { out += val.boolVal ? "true" : "false"; return; }
    if (val.isInt()) { out += nevaarize::formatDecimal(val.intVal); return; }
    if (val.isFloat()) {
        if (!std::isfinite(val.floatVal)) { out += "null"; return; }
        std::string number = nevaarize::stdio_io::formatDoublePrecision(val.floatVal, 17);
        if (number.find('.') == std::string::npos && number.find('e') == std::string::npos &&
            number.find('E') == std::string::npos) {
            number += ".0";
        }
        out += number;
        return;
    }
    if (val.isString()) { out += evaluatorJsonEscape(val.stringVal ? *val.stringVal : ""); return; }
    if (val.isArray()) {
        out.push_back('[');
        if (val.arrayVal) {
            for (size_t i = 0; i < val.arrayVal->size(); ++i) {
                if (i > 0) out += ", ";
                evaluatorAppendJson(out, (*val.arrayVal)[i], depth + 1);
            }
        }
        out.push_back(']');
        return;
    }
    if (val.isMap()) {
        out.push_back('{');
        if (val.mapVal) {
            std::vector<std::pair<std::string, const Value*>> fields;
            fields.reserve(val.mapVal->entries.size());
            for (const auto& [k, v] : val.mapVal->entries) {
                std::string key = (k.isString() && k.stringVal) ? *k.stringVal : evaluatorStringifyScalar(k);
                fields.emplace_back(std::move(key), &v);
            }
            std::sort(fields.begin(), fields.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (size_t i = 0; i < fields.size(); ++i) {
                if (i > 0) out += ", ";
                out += evaluatorJsonEscape(fields[i].first);
                out += ": ";
                evaluatorAppendJson(out, *fields[i].second, depth + 1);
            }
        }
        out.push_back('}');
        return;
    }
    out += "null";
}

static std::string evaluatorJsonStringify(const Value& value) {
    std::string out;
    evaluatorAppendJson(out, value, 0);
    return out;
}

static std::shared_ptr<MapInstance> makeValueMap() {
    return std::make_shared<MapInstance>();
}

static Value valueStringArray(const std::vector<std::string>& items) {
    std::vector<Value> values;
    values.reserve(items.size());
    for (const auto& item : items) values.push_back(Value::fromString(item));
    return Value::fromArray(std::move(values));
}

Value Evaluator::evalStdlibCall(const AST& ast, const ASTNode& node, const std::string& moduleName,
                                const std::string& method, const std::shared_ptr<Environment>& env) {
    std::vector<Value> args = evaluateArgs(ast, node, env);
    auto argString = [&](size_t index) -> std::string {
        if (index >= args.size() || args[index].isNil()) return "";
        if (args[index].isString() && args[index].stringVal) return *args[index].stringVal;
        return evaluatorStringifyScalar(args[index]);
    };
    auto argInt = [&](size_t index, int64_t fallback = 0) -> int64_t {
        if (index >= args.size()) return fallback;
        return args[index].intVal;
    };
    std::string lowerMethod = evaluatorLower(method);

    if (moduleName == "regex") {
        std::string pattern = argString(0);
        std::string subject = argString(1);
        auto result = nevaarize::stdlib::regexFullMatch(pattern, subject);
        if (lowerMethod == "isvalid") {
            std::string error;
            return Value::fromInt(nevaarize::stdlib::regexValidatePattern(pattern, error) ? 1 : 0);
        }
        if (lowerMethod == "ismatch") {
            auto search = nevaarize::stdlib::regexSearch(pattern, subject);
            if (!search.ok) throw RuntimeError(search.error);
            return Value::fromInt(search.matched ? 1 : 0);
        }
        if (lowerMethod == "fullmatch") {
            if (!result.ok) throw RuntimeError(result.error);
            return Value::fromInt(result.matched ? 1 : 0);
        }
        if (lowerMethod == "find") {
            auto search = nevaarize::stdlib::regexSearch(pattern, subject);
            if (!search.ok) throw RuntimeError(search.error);
            if (!search.matched) return Value::fromString("");
            return Value::fromString(subject.substr(search.start, search.end - search.start));
        }
        if (lowerMethod == "replaceall") {
            std::string output;
            std::string error;
            if (!nevaarize::stdlib::regexReplaceAll(pattern, subject, argString(2), output, error)) {
                throw RuntimeError(error);
            }
            return Value::fromString(std::move(output));
        }
        throw RuntimeError("Unknown regex method: " + method);
    }

    if (moduleName == "string") {
        if (lowerMethod == "codepointcount") {
            std::string text = argString(0);
            const unsigned char* bytes = reinterpret_cast<const unsigned char*>(text.data());
            int64_t count = 0;
            size_t pos = 0;
            while (pos < text.size()) {
                uint32_t cp = 0;
                int step = evaluatorDecodeUtf8(bytes, text.size(), pos, cp);
                pos += step > 0 ? static_cast<size_t>(step) : 1;
                ++count;
            }
            return Value::fromInt(count);
        }
        if (lowerMethod == "codepointat") {
            std::string text = argString(0);
            int64_t offset = argInt(1);
            if (offset < 0 || static_cast<size_t>(offset) >= text.size()) return Value::fromInt(-1);
            uint32_t cp = 0;
            int step = evaluatorDecodeUtf8(reinterpret_cast<const unsigned char*>(text.data()),
                                           text.size(), static_cast<size_t>(offset), cp);
            return Value::fromInt(step > 0 ? static_cast<int64_t>(cp) : -1);
        }
        if (lowerMethod == "fromcodepoint") {
            int64_t codepoint = argInt(0);
            if (codepoint < 0 || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
                throw RuntimeError("Invalid Unicode code point");
            }
            uint32_t cp = static_cast<uint32_t>(codepoint);
            std::string out;
            if (cp <= 0x7F) {
                out.push_back(static_cast<char>(cp));
            } else if (cp <= 0x7FF) {
                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else if (cp <= 0xFFFF) {
                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            return Value::fromString(std::move(out));
        }
        if (lowerMethod == "viewroot") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().root(argString(0)));
        if (lowerMethod == "viewslice") {
            return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().slice(argInt(0), argInt(1), argInt(2)));
        }
        if (lowerMethod == "viewlength") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().length(argInt(0)));
        if (lowerMethod == "viewbyteat") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().byteAt(argInt(0), argInt(1)));
        if (lowerMethod == "viewtostring") {
            std::string out;
            if (!nevaarize::stdlib::TextViewManager::instance().materialize(argInt(0), out)) return Value::fromString("");
            return Value::fromString(std::move(out));
        }
        if (lowerMethod == "viewfree") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().release(argInt(0)));
        if (lowerMethod == "viewactivecount") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().activeCount());
        if (lowerMethod == "join") {
            if (args.empty()) return Value::fromString("");
            std::vector<Value> joinArgs;
            if (args.size() > 1) joinArgs.push_back(args[1]);
            return evalCoreMemberCall("join", args[0], joinArgs);
        }
        if (args.empty()) throw RuntimeError("Missing string argument for std.string." + method);
        std::vector<Value> rest(args.begin() + 1, args.end());
        return evalCoreMemberCall(method, args[0], rest);
    }

    if (moduleName == "math") {
        if (lowerMethod == "seed") {
            uint64_t state = static_cast<uint64_t>(argInt(0));
            evaluatorRngState() = state == 0 ? 0x9E3779B97F4A7C15ULL : state;
            return Value::fromInt(0);
        }
        if (lowerMethod == "random") {
            double value = static_cast<double>(evaluatorRngNext() >> 11) * (1.0 / 9007199254740992.0);
            return Value::fromFloat(value);
        }
        if (lowerMethod == "randomint") {
            int64_t minVal = 0;
            int64_t maxVal = 100;
            if (args.size() >= 2) {
                if (!args[0].isNumericLike() || !args[1].isNumericLike()) {
                    throw RuntimeError("Math function RandomInt requires numeric arguments");
                }
                minVal = args[0].intVal;
                maxVal = args[1].intVal;
            } else if (args.size() == 1) {
                if (!args[0].isNumericLike()) {
                    throw RuntimeError("Math function RandomInt requires numeric arguments");
                }
                maxVal = args[0].intVal;
            }
            if (minVal > maxVal) std::swap(minVal, maxVal);
            uint64_t span = static_cast<uint64_t>(maxVal) - static_cast<uint64_t>(minVal) + 1ULL;
            uint64_t r = evaluatorRngNext();
            if (span == 0) return Value::fromInt(static_cast<int64_t>(r));
            return Value::fromInt(static_cast<int64_t>(static_cast<uint64_t>(minVal) + (r % span)));
        }
    }

    if (moduleName == "json") {
        if (lowerMethod == "parsejson") return nevaarize::stdlib::parseJSONFile(argString(0), "");
        if (lowerMethod == "parsejsonstring") return nevaarize::stdlib::parseJSONString(argString(0));
        if (lowerMethod == "isvalid") {
            nevaarize::stdlib::parseJSONString(argString(0));
            return Value::fromInt(nevaarize::stdlib::lastJSONError().empty() ? 1 : 0);
        }
        if (lowerMethod == "lasterror") return Value::fromString(nevaarize::stdlib::lastJSONError());
        if (lowerMethod == "pointerget") {
            if (args.size() < 2 || !args[1].isString() || !args[1].stringVal) {
                nevaarize::stdlib::clearJSONError();
                nevaarize::stdlib::setJSONError(0, "JSON pointer must be a string");
                return Value::nil();
            }
            try {
                return nevaarize::stdlib::jsonPointerGet(
                    args.size() > 0 ? args[0] : Value::nil(), *args[1].stringVal);
            } catch (const std::exception& e) {
                throw RuntimeError(e.what());
            }
        }
        if (lowerMethod == "mergepatch") {
            try {
                return nevaarize::stdlib::jsonMergePatch(
                    args.size() > 0 ? args[0] : Value::nil(),
                    args.size() > 1 ? args[1] : Value::nil());
            } catch (const std::exception& e) {
                throw RuntimeError(e.what());
            }
        }
        if (lowerMethod == "stringify") {
            if (args.empty() || args[0].isNil()) return Value::fromString("null");
            return Value::fromString(evaluatorJsonStringify(args[0]));
        }
        if (lowerMethod == "streamcreate") return Value::fromInt(nevaarize::stdlib::jsonStreamCreate());
        if (lowerMethod == "streamfree") return Value::fromInt(nevaarize::stdlib::jsonStreamFree(argInt(0)));
        if (lowerMethod == "streamreset") return Value::fromInt(nevaarize::stdlib::jsonStreamReset(argInt(0)));
        if (lowerMethod == "streamfeed") return Value::fromInt(nevaarize::stdlib::jsonStreamFeed(argInt(0), argString(1)));
        if (lowerMethod == "streamfinish") return Value::fromInt(nevaarize::stdlib::jsonStreamFinish(argInt(0)));
        if (lowerMethod == "streamstatus") return Value::fromInt(nevaarize::stdlib::jsonStreamStatus(argInt(0)));
        if (lowerMethod == "streamtokencount") return Value::fromInt(nevaarize::stdlib::jsonStreamTokenCount(argInt(0)));
        if (lowerMethod == "streamerror") return Value::fromString(nevaarize::stdlib::jsonStreamError(argInt(0)));
        if (lowerMethod == "streamvalue") return nevaarize::stdlib::jsonStreamValue(argInt(0));
        if (lowerMethod == "scantoken") return nevaarize::stdlib::scanJSONToken(argString(0), static_cast<size_t>(std::max<int64_t>(0, argInt(1))));
        if (lowerMethod == "tokenize") return nevaarize::stdlib::tokenizeJSON(argString(0));
    }

    if (moduleName == "ai") {
        auto tensorTotal = [](int64_t r, int64_t c) -> int64_t {
            if (r < 0 || c < 0) throw RuntimeError("Tensor dimensions cannot be negative");
            if (r == 0) return 0;
            if (c == 0) return r;
            if (r > (1LL << 40) / c) throw RuntimeError("Tensor shape overflows addressable memory");
            return r * c;
        };
        auto toNumbers = [](const Value& v) -> std::vector<double> {
            std::vector<double> out;
            if (v.isArray() && v.arrayVal) {
                out.reserve(v.arrayVal->size());
                for (const auto& item : *v.arrayVal) out.push_back(item.asDouble());
            }
            return out;
        };
        auto toFloatArray = [](const std::vector<double>& values) -> Value {
            std::vector<Value> out;
            out.reserve(values.size());
            for (double value : values) out.push_back(Value::fromFloat(static_cast<float>(value)));
            return Value::fromArray(std::move(out));
        };
        if (lowerMethod == "zeros" || lowerMethod == "ones" || lowerMethod == "full" ||
            lowerMethod == "randn" || lowerMethod == "randu") {
            int64_t r = args.size() > 0 ? args[0].intVal : 0;
            int64_t c = args.size() > 1 ? args[1].intVal : 0;
            if (lowerMethod == "full" && args.size() == 2) {
                r = args[0].intVal;
                c = 0;
            }
            int64_t total = tensorTotal(r, c);
            if (total > (1LL << 40)) throw RuntimeError("Tensor shape overflows addressable memory");
            double fill = 0.0;
            if (lowerMethod == "ones") fill = 1.0;
            else if (lowerMethod == "full") {
                if (args.size() >= 3) fill = args[2].asDouble();
                else if (args.size() == 2) fill = args[1].asDouble();
            }
            std::vector<Value> out;
            out.reserve(static_cast<size_t>(total));
            for (int64_t i = 0; i < total; ++i) {
                double value = fill;
                if (lowerMethod == "randn" || lowerMethod == "randu") {
                    value = static_cast<double>(evaluatorRngNext() >> 11) * (1.0 / 9007199254740992.0);
                    if (lowerMethod == "randn") value = value * 2.0 - 1.0;
                }
                out.push_back(Value::fromFloat(static_cast<float>(value)));
            }
            return Value::fromArray(std::move(out));
        }
        if (lowerMethod == "add" || lowerMethod == "sub" || lowerMethod == "mul" || lowerMethod == "div") {
            if (args.size() < 2) throw RuntimeError("Tensor operation requires two arrays");
            auto a = toNumbers(args[0]);
            auto b = toNumbers(args[1]);
            size_t total = 0;
            if (a.empty() || b.empty()) {
                if (a.size() != b.size()) throw RuntimeError("Tensor shape mismatch in nn." + method);
                total = 0;
            } else if (a.size() == b.size()) {
                total = a.size();
            } else if (a.size() > b.size() && a.size() % b.size() == 0) {
                total = a.size();
            } else if (b.size() > a.size() && b.size() % a.size() == 0) {
                total = b.size();
            } else {
                throw RuntimeError("Tensor shape mismatch in nn." + method);
            }
            std::vector<double> out(total);
            for (size_t i = 0; i < total; ++i) {
                double av = a.size() == total ? a[i] : a[i % a.size()];
                double bv = b.size() == total ? b[i] : b[i % b.size()];
                if (lowerMethod == "add") out[i] = av + bv;
                else if (lowerMethod == "sub") out[i] = av - bv;
                else if (lowerMethod == "mul") out[i] = av * bv;
                else out[i] = (bv != 0.0) ? (av / bv) : 0.0;
            }
            return toFloatArray(out);
        }
        if (lowerMethod == "scale") {
            auto a = toNumbers(args.size() > 0 ? args[0] : Value::nil());
            double scalar = args.size() > 1 ? args[1].asDouble() : 1.0;
            for (auto& value : a) value *= scalar;
            return toFloatArray(a);
        }
        if (lowerMethod == "sum" || lowerMethod == "mean" || lowerMethod == "max" || lowerMethod == "min" ||
            lowerMethod == "argmax" || lowerMethod == "argmin") {
            auto a = toNumbers(args.size() > 0 ? args[0] : Value::nil());
            if (lowerMethod == "sum") {
                double sum = 0.0;
                for (double v : a) sum += v;
                return Value::fromFloat(sum);
            }
            if (lowerMethod == "mean") {
                if (a.empty()) return Value::fromFloat(0.0);
                double sum = 0.0;
                for (double v : a) sum += v;
                return Value::fromFloat(sum / static_cast<double>(a.size()));
            }
            if (a.empty()) {
                if (lowerMethod == "argmax" || lowerMethod == "argmin") return Value::fromInt(-1);
                return Value::fromFloat(0.0);
            }
            if (lowerMethod == "max") return Value::fromFloat(*std::max_element(a.begin(), a.end()));
            if (lowerMethod == "min") return Value::fromFloat(*std::min_element(a.begin(), a.end()));
            if (lowerMethod == "argmax") {
                return Value::fromInt(static_cast<int64_t>(std::max_element(a.begin(), a.end()) - a.begin()));
            }
            return Value::fromInt(static_cast<int64_t>(std::min_element(a.begin(), a.end()) - a.begin()));
        }
        if (lowerMethod == "dot") {
            auto a = toNumbers(args.size() > 0 ? args[0] : Value::nil());
            auto b = toNumbers(args.size() > 1 ? args[1] : Value::nil());
            if (a.size() != b.size()) return Value::fromFloat(0.0);
            double sum = 0.0;
            for (size_t i = 0; i < a.size(); ++i) sum += a[i] * b[i];
            return Value::fromFloat(sum);
        }
        if (lowerMethod == "matmul") {
            if (args.size() < 2) throw RuntimeError("Tensor matmul requires two arrays");
            auto a = toNumbers(args[0]);
            auto b = toNumbers(args[1]);
            int64_t m = args.size() >= 5 ? args[2].intVal : 0;
            int64_t k = args.size() >= 5 ? args[3].intVal : 0;
            int64_t n = args.size() >= 5 ? args[4].intVal : 0;
            if (m <= 0 || k <= 0 || n <= 0) {
                int64_t sz = static_cast<int64_t>(std::min(a.size(), b.size()));
                int64_t dim = static_cast<int64_t>(std::sqrt(static_cast<double>(sz)));
                if (dim > 0 && dim * dim == sz) { m = dim; k = dim; n = dim; }
                else { m = 1; k = sz; n = 1; }
            }
            if (m <= 0 || k <= 0 || n <= 0) throw RuntimeError("Tensor matmul requires positive dimensions");
            if (static_cast<size_t>(k) > 0 && static_cast<size_t>(m) > std::numeric_limits<size_t>::max() / static_cast<size_t>(k)) {
                throw RuntimeError("Tensor matmul dimensions exceed addressable memory");
            }
            if (static_cast<size_t>(n) > 0 && static_cast<size_t>(m) > std::numeric_limits<size_t>::max() / static_cast<size_t>(n)) {
                throw RuntimeError("Tensor matmul dimensions exceed addressable memory");
            }
            if (a.size() < static_cast<size_t>(m * k) || b.size() < static_cast<size_t>(k * n)) {
                throw RuntimeError("Tensor matmul input shape mismatch");
            }
            std::vector<double> c(static_cast<size_t>(m * n), 0.0);
            for (int64_t r = 0; r < m; ++r) {
                for (int64_t col = 0; col < n; ++col) {
                    double sum = 0.0;
                    for (int64_t p = 0; p < k; ++p) {
                        sum += a[static_cast<size_t>(r * k + p)] * b[static_cast<size_t>(p * n + col)];
                    }
                    c[static_cast<size_t>(r * n + col)] = sum;
                }
            }
            return toFloatArray(c);
        }
    }

    if (moduleName == "simd") {
        auto numericArrays = [&](const std::vector<Value>& values) -> std::vector<double> {
            std::vector<double> out;
            if (values.empty() || !values[0].isArray() || !values[0].arrayVal) return out;
            for (const auto& item : *values[0].arrayVal) out.push_back(item.asDouble());
            return out;
        };
        auto hasFloat = [](const Value& v) -> bool {
            if (!v.isArray() || !v.arrayVal) return false;
            for (const auto& item : *v.arrayVal) if (item.isFloat()) return true;
            return false;
        };
        if (lowerMethod == "detect") return Value::fromString(nevaarize::simdLevelToString(nevaarize::detectSIMD()));
        if (lowerMethod == "level") return Value::fromInt(static_cast<int64_t>(nevaarize::detectSIMD()));
        if (lowerMethod == "sumloop") {
            uint64_t n = static_cast<uint64_t>(args.size() > 0 ? args[0].intVal : 0);
            return Value::fromInt(static_cast<int64_t>(n * (n + 1) / 2));
        }
        if (lowerMethod == "add" || lowerMethod == "sub" || lowerMethod == "mul") {
            if (args.size() < 2 || !args[0].isArray() || !args[1].isArray() ||
                !args[0].arrayVal || !args[1].arrayVal) {
                throw RuntimeError("simd arithmetic requires two arrays");
            }
            size_t n = std::min(args[0].arrayVal->size(), args[1].arrayVal->size());
            bool useFloat = hasFloat(args[0]) || hasFloat(args[1]);
            std::vector<Value> out;
            out.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                if (useFloat) {
                    double a = (*args[0].arrayVal)[i].asDouble();
                    double b = (*args[1].arrayVal)[i].asDouble();
                    double r = lowerMethod == "add" ? a + b : (lowerMethod == "sub" ? a - b : a * b);
                    out.push_back(Value::fromFloat(r));
                } else {
                    uint64_t a = static_cast<uint64_t>((*args[0].arrayVal)[i].intVal);
                    uint64_t b = static_cast<uint64_t>((*args[1].arrayVal)[i].intVal);
                    uint64_t r = lowerMethod == "add" ? a + b : (lowerMethod == "sub" ? a - b : a * b);
                    out.push_back(Value::fromInt(static_cast<int64_t>(r)));
                }
            }
            return Value::fromArray(std::move(out));
        }
        if (lowerMethod == "scale") {
            if (args.size() < 2 || !args[0].isArray() || !args[0].arrayVal) {
                throw RuntimeError("simd.scale requires an array and scalar");
            }
            bool useFloat = hasFloat(args[0]) || args[1].isFloat();
            std::vector<Value> out;
            out.reserve(args[0].arrayVal->size());
            for (const auto& item : *args[0].arrayVal) {
                if (useFloat) out.push_back(Value::fromFloat(item.asDouble() * args[1].asDouble()));
                else out.push_back(Value::fromInt(item.intVal * args[1].intVal));
            }
            return Value::fromArray(std::move(out));
        }
        if (lowerMethod == "sum" || lowerMethod == "dot" || lowerMethod == "min" || lowerMethod == "max") {
            auto a = numericArrays(args);
            if (lowerMethod == "sum") {
                double sum = 0.0;
                for (double v : a) sum += v;
                return Value::fromFloat(sum);
            }
            if (lowerMethod == "min" || lowerMethod == "max") {
                if (a.empty()) return Value::fromFloat(0.0);
                double best = a[0];
                for (double v : a) best = lowerMethod == "min" ? std::min(best, v) : std::max(best, v);
                return Value::fromFloat(best);
            }
            auto b = numericArrays({args.size() > 1 ? args[1] : Value::nil()});
            size_t n = std::min(a.size(), b.size());
            double sum = 0.0;
            for (size_t i = 0; i < n; ++i) sum += a[i] * b[i];
            return Value::fromFloat(sum);
        }
    }

    if (moduleName == "crypto") {
        auto argBytes = [&](size_t index) -> std::string {
            if (index < args.size() && args[index].isString() && args[index].stringVal) {
                return *args[index].stringVal;
            }
            return argString(index);
        };
        try {
            if (lowerMethod == "randombytes") {
                return Value::fromString(nevaarize::stdlib::cryptoRandomBytes(argInt(0)));
            }
            if (lowerMethod == "sha256") {
                return Value::fromString(nevaarize::stdlib::sha256Raw(argBytes(0)));
            }
            if (lowerMethod == "sha256hex") {
                return Value::fromString(nevaarize::stdlib::sha256Hex(argBytes(0)));
            }
            if (lowerMethod == "sha512") {
                return Value::fromString(nevaarize::stdlib::sha512Raw(argBytes(0)));
            }
            if (lowerMethod == "sha512hex") {
                return Value::fromString(nevaarize::stdlib::sha512Hex(argBytes(0)));
            }
            if (lowerMethod == "hmacsha256") {
                return Value::fromString(nevaarize::stdlib::hmacSha256Raw(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "hmacsha256hex") {
                return Value::fromString(nevaarize::stdlib::hmacSha256Hex(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "hmacsha512") {
                return Value::fromString(nevaarize::stdlib::hmacSha512Raw(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "hmacsha512hex") {
                return Value::fromString(nevaarize::stdlib::hmacSha512Hex(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "pbkdf2hmacsha256") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha256Raw(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "pbkdf2hmacsha256hex") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha256Hex(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "pbkdf2hmacsha512") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha512Raw(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "pbkdf2hmacsha512hex") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha512Hex(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "hkdfsha256") {
                return Value::fromString(nevaarize::stdlib::hkdfSha256(
                    argBytes(0), argBytes(1), argBytes(2), argInt(3)));
            }
            if (lowerMethod == "constanttimeequal") {
                return Value::fromInt(nevaarize::stdlib::constantTimeEqual(
                    argBytes(0), argBytes(1)) ? 1 : 0);
            }
            if (lowerMethod == "hexencode") {
                return Value::fromString(nevaarize::stdlib::hexEncode(argBytes(0)));
            }
            if (lowerMethod == "chacha20poly1305encrypt") {
                return Value::fromString(nevaarize::stdlib::chacha20Poly1305Encrypt(
                    argBytes(0), argBytes(1), argBytes(2), argBytes(3)));
            }
            if (lowerMethod == "chacha20poly1305decrypt") {
                return Value::fromString(nevaarize::stdlib::chacha20Poly1305Decrypt(
                    argBytes(0), argBytes(1), argBytes(2), argBytes(3)));
            }
            if (lowerMethod == "hexdecode") {
                std::string out;
                if (!nevaarize::stdlib::hexDecode(argBytes(0), out)) {
                    throw RuntimeError("Invalid hexadecimal input");
                }
                return Value::fromString(std::move(out));
            }
            if (lowerMethod == "base64encode") {
                return Value::fromString(nevaarize::stdlib::base64Encode(argBytes(0)));
            }
            if (lowerMethod == "base64decode") {
                std::string out;
                if (!nevaarize::stdlib::base64Decode(argBytes(0), out)) {
                    throw RuntimeError("Invalid base64 input");
                }
                return Value::fromString(std::move(out));
            }
            if (lowerMethod == "base64urlencode") {
                return Value::fromString(nevaarize::stdlib::base64UrlEncode(argBytes(0)));
            }
            if (lowerMethod == "base64urldecode") {
                std::string out;
                if (!nevaarize::stdlib::base64UrlDecode(argBytes(0), out)) {
                    throw RuntimeError("Invalid base64url input");
                }
                return Value::fromString(std::move(out));
            }
        } catch (const std::exception& e) {
            throw RuntimeError(e.what());
        }
        throw RuntimeError("Unknown crypto method: " + method);
    }

    if (moduleName == "system") {
        auto& runtime = nevaarize::stdlib::SystemRuntime::instance();
        if (lowerMethod == "fileopen") return Value::fromInt(runtime.fileOpen(argString(0), argInt(1)));
        if (lowerMethod == "fileread") return Value::fromString(runtime.fileRead(argInt(0), argInt(1)));
        if (lowerMethod == "filewrite") return Value::fromInt(runtime.fileWrite(argInt(0), argString(1)));
        if (lowerMethod == "fileseek") return Value::fromInt(runtime.fileSeek(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "fileclose") return Value::fromInt(runtime.fileClose(argInt(0)));
        if (lowerMethod == "fileflush") return Value::fromInt(runtime.fileFlush(argInt(0)));
        if (lowerMethod == "filesize") return Value::fromInt(runtime.fileSize(argString(0)));
        if (lowerMethod == "fileexists") return Value::fromInt(runtime.fileExists(argString(0)));
        if (lowerMethod == "isdir") return Value::fromInt(runtime.isDir(argString(0)));
        if (lowerMethod == "isfile") return Value::fromInt(runtime.isFile(argString(0)));
        if (lowerMethod == "listdir") return valueStringArray(runtime.listDir(argString(0)));
        if (lowerMethod == "mkdir") return Value::fromInt(runtime.mkdir(argString(0)));
        if (lowerMethod == "mkdirall") return Value::fromInt(runtime.mkdirAll(argString(0)));
        if (lowerMethod == "remove") return Value::fromInt(runtime.remove(argString(0)));
        if (lowerMethod == "removeall") return Value::fromInt(runtime.removeAll(argString(0)));
        if (lowerMethod == "rename") return Value::fromInt(runtime.rename(argString(0), argString(1)));
        if (lowerMethod == "cwd") return Value::fromString(runtime.cwd());
        if (lowerMethod == "chdir") return Value::fromInt(runtime.chdir(argString(0)));
        if (lowerMethod == "args" || lowerMethod == "argv") return valueStringArray(runtime.programArgs());
        if (lowerMethod == "env" || lowerMethod == "getenv") return Value::fromString(runtime.envGet(argString(0)));
        if (lowerMethod == "setenv") return Value::fromInt(runtime.envSet(argString(0), argString(1)));
        if (lowerMethod == "pid") return Value::fromInt(runtime.processId());
        if (lowerMethod == "waitsignal") return Value::fromInt(runtime.waitSignal(argInt(0)));
        if (lowerMethod == "exit") { std::exit(static_cast<int>(argInt(0) & 0xFF)); }
        if (lowerMethod == "runprocess") {
            std::vector<std::string> processArgs;
            if (args.size() > 1 && args[1].isArray() && args[1].arrayVal) {
                for (const auto& item : *args[1].arrayVal) {
                    if (item.isString() && item.stringVal) processArgs.push_back(*item.stringVal);
                }
            }
            auto result = runtime.runProcess(argString(0), processArgs, argString(2), argInt(3, 0));
            auto map = makeValueMap();
            map->entries[Value::fromString("exitCode")] = Value::fromInt(result.exitCode);
            map->entries[Value::fromString("timedOut")] = Value::fromBool(result.timedOut);
            map->entries[Value::fromString("stdout")] = Value::fromString(result.stdoutText);
            map->entries[Value::fromString("stderr")] = Value::fromString(result.stderrText);
            return Value::fromMap(std::move(map));
        }
        throw RuntimeError("Unknown system method: " + method);
    }

    if (moduleName == "net") {
        auto& runtime = nevaarize::stdlib::NetRuntime::instance();
        if (lowerMethod == "tcplisten" || lowerMethod == "listen") return Value::fromInt(runtime.tcpListen(argString(0), argInt(1)));
        if (lowerMethod == "tcpconnect" || lowerMethod == "connect") return Value::fromInt(runtime.tcpConnect(argString(0), argInt(1)));
        if (lowerMethod == "tcpaccept" || lowerMethod == "accept") return Value::fromInt(runtime.tcpAccept(argInt(0)));
        if (lowerMethod == "unixlisten") return Value::fromInt(runtime.unixListen(argString(0)));
        if (lowerMethod == "unixconnect") return Value::fromInt(runtime.unixConnect(argString(0)));
        if (lowerMethod == "unixaccept") return Value::fromInt(runtime.unixAccept(argInt(0)));
        if (lowerMethod == "send") return Value::fromInt(runtime.sendData(argInt(0), argString(1)));
        if (lowerMethod == "recv") return Value::fromString(runtime.recvData(argInt(0), argInt(1)));
        if (lowerMethod == "close") return Value::fromInt(runtime.closeSocket(argInt(0)));
        if (lowerMethod == "localport") return Value::fromInt(runtime.localPort(argInt(0)));
        if (lowerMethod == "settimeout") return Value::fromInt(runtime.setTimeout(argInt(0), argInt(1)));
        if (lowerMethod == "udpbind") return Value::fromInt(runtime.udpBind(argString(0), argInt(1)));
        if (lowerMethod == "udpsendto") return Value::fromInt(runtime.udpSendTo(argInt(0), argString(1), argInt(2), argString(3)));
        if (lowerMethod == "udprecvfrom") {
            auto packet = runtime.udpRecvFrom(argInt(0), argInt(1));
            auto map = makeValueMap();
            map->entries[Value::fromString("data")] = Value::fromString(packet.data);
            map->entries[Value::fromString("host")] = Value::fromString(packet.host);
            map->entries[Value::fromString("port")] = Value::fromInt(packet.port);
            return Value::fromMap(std::move(map));
        }
        throw RuntimeError("Unknown net method: " + method);
    }

    if (moduleName == "sync") {
        auto& runtime = nevaarize::stdlib::SyncRuntime::instance();
        if (lowerMethod == "mutexcreate") return Value::fromInt(runtime.mutexCreate());
        if (lowerMethod == "mutexlock") return Value::fromInt(runtime.mutexLock(argInt(0)));
        if (lowerMethod == "mutexunlock") return Value::fromInt(runtime.mutexUnlock(argInt(0)));
        if (lowerMethod == "mutexfree") return Value::fromInt(runtime.mutexFree(argInt(0)));
        if (lowerMethod == "mutexislocked") return Value::fromInt(runtime.mutexIsLocked(argInt(0)));
        if (lowerMethod == "semcreate") return Value::fromInt(runtime.semCreate(argInt(0)));
        if (lowerMethod == "semwait") return Value::fromInt(runtime.semWait(argInt(0)));
        if (lowerMethod == "sempost") return Value::fromInt(runtime.semPost(argInt(0)));
        if (lowerMethod == "semfree") return Value::fromInt(runtime.semFree(argInt(0)));
        if (lowerMethod == "channelcreate") return Value::fromInt(runtime.channelCreate(argInt(0)));
        if (lowerMethod == "channelsend") return Value::fromInt(runtime.channelSend(argInt(0), argInt(1)));
        if (lowerMethod == "channelrecv") {
            auto result = runtime.channelRecv(argInt(0), true);
            return Value::fromInt(result.first ? result.second : 0);
        }
        if (lowerMethod == "channeltryrecv") {
            auto result = runtime.channelRecv(argInt(0), false);
            return Value::fromInt(result.first ? result.second : -1);
        }
        if (lowerMethod == "channelclose") return Value::fromInt(runtime.channelClose(argInt(0)));
        if (lowerMethod == "channelfree") return Value::fromInt(runtime.channelFree(argInt(0)));
        if (lowerMethod == "channelsize") return Value::fromInt(runtime.channelSize(argInt(0)));
        if (lowerMethod == "cancelcreate") return Value::fromInt(runtime.cancelCreate());
        if (lowerMethod == "cancel") return Value::fromInt(runtime.cancelSet(argInt(0)));
        if (lowerMethod == "iscancelled" || lowerMethod == "isset") return Value::fromInt(runtime.cancelIsSet(argInt(0)));
        if (lowerMethod == "cancelfree") return Value::fromInt(runtime.cancelFree(argInt(0)));
        if (lowerMethod == "atomiccreate") return Value::fromInt(runtime.atomicCreate(argInt(0)));
        if (lowerMethod == "atomicadd") return Value::fromInt(runtime.atomicAdd(argInt(0), argInt(1)));
        if (lowerMethod == "atomicget") return Value::fromInt(runtime.atomicGet(argInt(0)));
        if (lowerMethod == "atomicset") return Value::fromInt(runtime.atomicSet(argInt(0), argInt(1)));
        if (lowerMethod == "atomiccas") return Value::fromInt(runtime.atomicCompareSwap(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "rwlockcreate") return Value::fromInt(runtime.rwlockCreate());
        if (lowerMethod == "rwlocklockread") return Value::fromInt(runtime.rwlockLockRead(argInt(0)));
        if (lowerMethod == "rwlocklockwrite") return Value::fromInt(runtime.rwlockLockWrite(argInt(0)));
        if (lowerMethod == "rwlockunlockread") return Value::fromInt(runtime.rwlockUnlockRead(argInt(0)));
        if (lowerMethod == "rwlockunlockwrite") return Value::fromInt(runtime.rwlockUnlockWrite(argInt(0)));
        if (lowerMethod == "rwlockfree") return Value::fromInt(runtime.rwlockFree(argInt(0)));
        if (lowerMethod == "rwlockislocked") return Value::fromInt(runtime.rwlockIsLocked(argInt(0)));
        if (lowerMethod == "waitgroupcreate") return Value::fromInt(runtime.waitGroupCreate());
        if (lowerMethod == "waitgroupadd") return Value::fromInt(runtime.waitGroupAdd(argInt(0), argInt(1)));
        if (lowerMethod == "waitgroupdone") return Value::fromInt(runtime.waitGroupDone(argInt(0)));
        if (lowerMethod == "waitgroupwait") return Value::fromInt(runtime.waitGroupWait(argInt(0)));
        if (lowerMethod == "waitgroupcount") return Value::fromInt(runtime.waitGroupCount(argInt(0)));
        if (lowerMethod == "waitgroupfree") return Value::fromInt(runtime.waitGroupFree(argInt(0)));
        throw RuntimeError("Unknown sync method: " + method);
    }

    if (moduleName == "orchestrator") {
        auto& runtime = nevaarize::stdlib::OrchestratorRuntime::instance();
        auto statusToValue = [&](const nevaarize::stdlib::OrchestratorStatus& st) -> Value {
            auto map = makeValueMap();
            map->entries[Value::fromString("handle")] = Value::fromInt(st.handle);
            map->entries[Value::fromString("state")] = Value::fromString(st.state);
            map->entries[Value::fromString("finished")] = Value::fromBool(st.finished);
            map->entries[Value::fromString("running")] = Value::fromBool(st.running);
            map->entries[Value::fromString("pid")] = Value::fromInt(st.pid);
            map->entries[Value::fromString("exitCode")] = Value::fromInt(st.exitCode);
            map->entries[Value::fromString("signal")] = Value::fromInt(st.signal);
            map->entries[Value::fromString("timedOut")] = Value::fromBool(st.timedOut);
            map->entries[Value::fromString("cancelled")] = Value::fromBool(st.cancelled);
            map->entries[Value::fromString("outputTruncated")] = Value::fromBool(st.outputTruncated);
            map->entries[Value::fromString("outputDroppedBytes")] = Value::fromInt(st.outputDroppedBytes);
            map->entries[Value::fromString("stdoutBytes")] = Value::fromInt(st.stdoutBytes);
            map->entries[Value::fromString("stderrBytes")] = Value::fromInt(st.stderrBytes);
            map->entries[Value::fromString("stdoutBuffered")] = Value::fromInt(st.stdoutBuffered);
            map->entries[Value::fromString("stderrBuffered")] = Value::fromInt(st.stderrBuffered);
            map->entries[Value::fromString("elapsedMs")] = Value::fromInt(st.elapsedMs);
            map->entries[Value::fromString("error")] = Value::fromString(st.error);
            return Value::fromMap(std::move(map));
        };
        auto healthToValue = [&](const nevaarize::stdlib::OrchestratorHealth& health) -> Value {
            auto map = makeValueMap();
            map->entries[Value::fromString("healthy")] = Value::fromBool(health.healthy);
            map->entries[Value::fromString("activeJobs")] = Value::fromInt(health.activeJobs);
            map->entries[Value::fromString("runningJobs")] = Value::fromInt(health.runningJobs);
            map->entries[Value::fromString("openJobs")] = Value::fromInt(health.openJobs);
            map->entries[Value::fromString("maxJobs")] = Value::fromInt(health.maxJobs);
            map->entries[Value::fromString("maxOutputBytes")] = Value::fromInt(health.maxOutputBytes);
            map->entries[Value::fromString("defaultTimeoutMs")] = Value::fromInt(health.defaultTimeoutMs);
            map->entries[Value::fromString("shutdownGraceMs")] = Value::fromInt(health.shutdownGraceMs);
            map->entries[Value::fromString("totalStarted")] = Value::fromInt(health.totalStarted);
            map->entries[Value::fromString("totalFinished")] = Value::fromInt(health.totalFinished);
            map->entries[Value::fromString("totalTimedOut")] = Value::fromInt(health.totalTimedOut);
            map->entries[Value::fromString("totalCancelled")] = Value::fromInt(health.totalCancelled);
            map->entries[Value::fromString("droppedOutputBytes")] = Value::fromInt(health.droppedOutputBytes);
            return Value::fromMap(std::move(map));
        };
        if (lowerMethod == "create") {
            std::vector<std::string> processArgs;
            if (args.size() > 1 && args[1].isArray() && args[1].arrayVal) {
                for (const auto& item : *args[1].arrayVal) {
                    if (item.isString() && item.stringVal) processArgs.push_back(*item.stringVal);
                }
            }
            return Value::fromInt(runtime.create(argString(0), processArgs));
        }
        if (lowerMethod == "setcwd") return Value::fromInt(runtime.setCwd(argInt(0), argString(1)));
        if (lowerMethod == "setenv") return Value::fromInt(runtime.setEnv(argInt(0), argString(1), argString(2)));
        if (lowerMethod == "setcapabilities") return Value::fromInt(runtime.setCapabilities(argInt(0), argInt(1)));
        if (lowerMethod == "settimeout") return Value::fromInt(runtime.setTimeout(argInt(0), argInt(1)));
        if (lowerMethod == "setmaxoutputbytes") return Value::fromInt(runtime.setMaxOutputBytes(argInt(0), argInt(1)));
        if (lowerMethod == "setcanceltoken") return Value::fromInt(runtime.setCancelToken(argInt(0), argInt(1)));
        if (lowerMethod == "start") return Value::fromInt(runtime.start(argInt(0)));
        if (lowerMethod == "status") return statusToValue(runtime.status(argInt(0)));
        if (lowerMethod == "wait") return statusToValue(runtime.wait(argInt(0), argInt(1)));
        if (lowerMethod == "readstdout") return Value::fromString(runtime.readStdout(argInt(0), argInt(1)));
        if (lowerMethod == "readstderr") return Value::fromString(runtime.readStderr(argInt(0), argInt(1)));
        if (lowerMethod == "signal") return Value::fromInt(runtime.signal(argInt(0), argInt(1)));
        if (lowerMethod == "cancel") return statusToValue(runtime.cancel(argInt(0), argInt(1)));
        if (lowerMethod == "close") return Value::fromInt(runtime.close(argInt(0)));
        if (lowerMethod == "activecount") return Value::fromInt(runtime.activeCount());
        if (lowerMethod == "health") return healthToValue(runtime.health());
        throw RuntimeError("Unknown orchestrator method: " + method);
    }

    if (moduleName == "buffer") {
        auto& buffers = nevaarize::stdlib::BufferManager::instance();
        if (lowerMethod == "create") return Value::fromInt(buffers.create(argInt(0)));
        if (lowerMethod == "free") return Value::fromInt(buffers.release(argInt(0)));
        if (lowerMethod == "clear") return Value::fromInt(buffers.clear(argInt(0)));
        if (lowerMethod == "reserve") return Value::fromInt(buffers.reserve(argInt(0), argInt(1)));
        if (lowerMethod == "append") {
            if (args.size() < 2 || !args[1].isString() || !args[1].stringVal) return Value::fromInt(-1);
            return Value::fromInt(buffers.appendBytes(argInt(0), args[1].stringVal->data(), args[1].stringVal->size()));
        }
        if (lowerMethod == "appendint") {
            std::string text = nevaarize::formatDecimal(argInt(1));
            return Value::fromInt(buffers.appendBytes(argInt(0), text.data(), text.size()));
        }
        if (lowerMethod == "appendchar") return Value::fromInt(buffers.appendChar(argInt(0), argInt(1)));
        if (lowerMethod == "appendline") return Value::fromInt(buffers.appendLine(argInt(0)));
        if (lowerMethod == "appendspaces") return Value::fromInt(buffers.appendSpaces(argInt(0), argInt(1)));
        if (lowerMethod == "length") return Value::fromInt(buffers.length(argInt(0)));
        if (lowerMethod == "capacity") return Value::fromInt(buffers.capacity(argInt(0)));
        if (lowerMethod == "getbyte") return Value::fromInt(buffers.getByte(argInt(0), argInt(1)));
        if (lowerMethod == "tostring") {
            std::string out;
            if (!buffers.copyToString(argInt(0), out)) return Value::fromString("");
            return Value::fromString(std::move(out));
        }
        if (lowerMethod == "activecount") return Value::fromInt(buffers.activeCount());
        throw RuntimeError("Unknown buffer method: " + method);
    }

    if (moduleName == "harness") {
        auto& harness = nevaarize::stdlib::HarnessRuntime::instance();
        if (lowerMethod == "readline") {
            std::string line;
            if (!harness.readLine(line)) return Value::fromString("");
            return Value::fromString(std::move(line));
        }
        if (lowerMethod == "eof") return Value::fromInt(harness.eof() ? 1 : 0);
        if (lowerMethod == "lastlinetruncated") return Value::fromInt(harness.lastLineTruncated() ? 1 : 0);
        if (lowerMethod == "writeline") { std::string data = argString(0); return Value::fromInt(harness.writeLine(data.data(), data.size())); }
        if (lowerMethod == "write") { std::string data = argString(0); return Value::fromInt(harness.writeRaw(data.data(), data.size())); }
        if (lowerMethod == "flush") return Value::fromInt(harness.flushStreams());
        if (lowerMethod == "log") { std::string data = argString(0); return Value::fromInt(harness.logLine(data.data(), data.size())); }
        if (lowerMethod == "logevent") {
            std::string fieldsJson = "{}";
            if (args.size() > 2 && !args[2].isNil()) fieldsJson = evaluatorJsonStringify(args[2]);
            return Value::fromInt(harness.logEvent(argString(0), argString(1), fieldsJson));
        }
        if (lowerMethod == "metricadd") return Value::fromInt(harness.metricAdd(argString(0), argInt(1)));
        if (lowerMethod == "metricset") return Value::fromInt(harness.metricSet(argString(0), argInt(1)));
        if (lowerMethod == "metricget") return Value::fromInt(harness.metricGet(argString(0)));
        if (lowerMethod == "metricrender") return Value::fromString(harness.metricRender());
        if (lowerMethod == "metricreset") return Value::fromInt(harness.metricReset());
        if (lowerMethod == "bytesread") return Value::fromInt(harness.bytesRead());
        if (lowerMethod == "byteswritten") return Value::fromInt(harness.bytesWritten());
        if (lowerMethod == "linesread") return Value::fromInt(harness.linesRead());
        if (lowerMethod == "resetmetrics") return Value::fromInt(harness.resetMetrics());
        if (lowerMethod == "listenunix") return Value::fromInt(harness.listenUnix(argString(0)));
        if (lowerMethod == "acceptunix") return Value::fromInt(harness.acceptUnix());
        if (lowerMethod == "closeunix") return Value::fromInt(harness.closeUnix());
        if (lowerMethod == "env") return Value::fromString(harness.env(argString(0)));
        if (lowerMethod == "setcapabilities") return Value::fromInt(harness.setCapabilities(argInt(0)));
        if (lowerMethod == "capabilities") return Value::fromInt(harness.capabilities());
        if (lowerMethod == "jobopen") return Value::fromInt(harness.jobOpen(argString(0)));
        if (lowerMethod == "jobclose") return Value::fromInt(harness.jobClose(argString(0)));
        if (lowerMethod == "jobcancel") return Value::fromInt(harness.jobCancel(argString(0)));
        if (lowerMethod == "jobiscancelled") return Value::fromInt(harness.jobIsCancelled(argString(0)));
        if (lowerMethod == "jobactivecount") return Value::fromInt(harness.jobActiveCount());
        if (lowerMethod == "setmaxjobs") return Value::fromInt(harness.setMaxJobs(argInt(0)));
        if (lowerMethod == "sessionopen") return Value::fromInt(harness.sessionOpen(argString(0)));
        if (lowerMethod == "sessionclose") return Value::fromInt(harness.sessionClose(argString(0)));
        if (lowerMethod == "sessionexists") return Value::fromInt(harness.sessionExists(argString(0)));
        if (lowerMethod == "sessioncount") return Value::fromInt(harness.sessionCount());
        if (lowerMethod == "jobstoreinit") {
            return Value::fromInt(nevaarize::stdlib::JobStore::instance().init(argString(0)));
        }
        if (lowerMethod == "jobstoresubmit") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().submit(
                argString(0), argString(1), argInt(2)));
        }
        if (lowerMethod == "jobstoreget") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().get(argString(0)));
        }
        if (lowerMethod == "jobstorelist") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().list(
                argInt(0), argInt(1)));
        }
        if (lowerMethod == "jobstorecancel") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().cancel(
                argString(0), argInt(1)));
        }
        if (lowerMethod == "jobstorehealth") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().health());
        }
        if (lowerMethod == "runworker") {
            auto result = harness.runWorker(argString(0), argString(1), argInt(2));
            auto map = makeValueMap();
            map->entries[Value::fromString("exitCode")] = Value::fromInt(result.exitCode);
            map->entries[Value::fromString("timedOut")] = Value::fromBool(result.timedOut);
            map->entries[Value::fromString("stdout")] = Value::fromString(result.stdoutText);
            map->entries[Value::fromString("stderr")] = Value::fromString(result.stderrText);
            return Value::fromMap(std::move(map));
        }
        throw RuntimeError("Unknown harness method: " + method);
    }

    if (moduleName == "async") {
        if (lowerMethod == "await") return args.empty() ? Value::nil() : args[0];
        if (lowerMethod == "spawn" || lowerMethod == "isTask" || lowerMethod == "istask") {
            if (lowerMethod == "spawn" && !args.empty() && args[0].isFunction() && args[0].funcVal) {
                std::vector<Value> callArgs(args.begin() + 1, args.end());
                return invokeFunction(*args[0].funcVal, callArgs);
            }
            if (lowerMethod == "spawn" && !args.empty() && args[0].isNative() && args[0].nativeVal) {
                std::vector<Value> callArgs(args.begin() + 1, args.end());
                return (*args[0].nativeVal)(*this, callArgs);
            }
            return Value::fromInt(lowerMethod == "spawn" ? 0 : 0);
        }
        if (lowerMethod == "status") return Value::fromString("ready");
        if (lowerMethod == "free") return Value::fromInt(0);
    }

    static const std::unordered_map<std::string, std::unordered_map<std::string, NativeFunction>> libraries = []() {
        std::unordered_map<std::string, std::unordered_map<std::string, NativeFunction>> result;
        result["io"] = nevaarize::stdlib::getIOLibrary();
        result["math"] = nevaarize::stdlib::getMathLibrary();
        result["time"] = nevaarize::stdlib::getTimeLibrary();
        result["string"] = nevaarize::stdlib::getStringLibrary();
        result["json"] = nevaarize::stdlib::getJSONLibrary();
        result["csv"] = nevaarize::stdlib::getCSVLibrary();
        result["claw"] = nevaarize::stdlib::getClawLibrary();
        result["ai"] = nevaarize::stdlib::getAILibrary();
        return result;
    }();
    auto moduleIt = libraries.find(moduleName);
    if (moduleIt != libraries.end()) {
        auto fnIt = moduleIt->second.find(method);
        if (fnIt == moduleIt->second.end()) {
            std::string lowered = evaluatorLower(method);
            for (const auto& [name, fn] : moduleIt->second) {
                if (evaluatorLower(name) == lowered) { fnIt = moduleIt->second.find(name); break; }
            }
        }
        if (fnIt != moduleIt->second.end()) {
            return fnIt->second(*this, args);
        }
    }
    if (moduleName == "io" || moduleName == "time" || moduleName == "math") {
        throw RuntimeError("Unsupported method in reference evaluator: " + moduleName + "." + method);
    }
    throw RuntimeError("Unknown stdlib method '" + method + "' on module '" + moduleName + "'");
}

Value Evaluator::evalCall(const AST& ast, const ASTNode& node, const std::shared_ptr<Environment>& env) {
    updateLocation(ast, node);
    if (node.left == INVALID_NODE) {
        throw RuntimeError("Invalid call expression with missing callee");
    }
    const ASTNode& callee = ast.get(node.left);

    if (callee.type == NodeType::MEMBER_ACCESS) {
        if (callee.left != INVALID_NODE) {
            const ASTNode& receiver = ast.get(callee.left);
            if (receiver.type == NodeType::IDENTIFIER) {
                auto aliasIt = stdlibAliases.find(receiver.name);
                if (aliasIt != stdlibAliases.end()) {
                    return evalStdlibCall(ast, node, aliasIt->second, callee.name, env);
                }
                if (receiver.name == "simd") {
                    return evalStdlibCall(ast, node, "simd", callee.name, env);
                }
                if (importedASTs.count(receiver.name)) {
                    Value fnVal = env->get(receiver.name + "_" + callee.name);
                    std::vector<Value> callArgs = evaluateArgs(ast, node, env);
                    if (fnVal.isFunction() && fnVal.funcVal) return invokeFunction(*fnVal.funcVal, callArgs);
                    if (fnVal.isNative() && fnVal.nativeVal) return (*fnVal.nativeVal)(*this, callArgs);
                }
            }
        }
        bool handled = false;
        Value res = evalMemberCall(ast, node, callee, env, handled);
        if (handled) return res;
        throw RuntimeError("Unsupported method in reference evaluator: " + callee.name);
    }

    if (callee.type != NodeType::IDENTIFIER) {
        throw RuntimeError("Unsupported callee expression in reference evaluator");
    }

    const std::string& fnName = callee.name;
    if (fnName == "print") {
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (i > 0) nevaarize::console::out << ' ';
            Value v = evaluateExpression(ast, node.children[i], env);
            nevaarize::console::out << formatValue(v);
        }
        nevaarize::console::out << nevaarize::console::endl;
        return Value::nil();
    }
    if (fnName == "write") {
        for (NodeIndex ch : node.children) {
            Value v = evaluateExpression(ast, ch, env);
            nevaarize::console::out << formatValue(v);
        }
        nevaarize::console::out << nevaarize::console::flush;
        return Value::nil();
    }
    if (fnName == "len") {
        if (node.children.empty()) return Value::fromInt(0);
        Value arg = evaluateExpression(ast, node.children[0], env);
        if (arg.isArray() && arg.arrayVal) return Value::fromInt(static_cast<int64_t>(arg.arrayVal->size()));
        if (arg.isMap() && arg.mapVal) return Value::fromInt(static_cast<int64_t>(arg.mapVal->entries.size()));
        if (arg.isString() && arg.stringVal) return Value::fromInt(static_cast<int64_t>(arg.stringVal->size()));
        return Value::fromInt(0);
    }
    if (fnName == "int" || fnName == "float" || fnName == "str") {
        if (node.children.empty()) throw RuntimeError("Builtin '" + fnName + "' requires an argument");
        return convertBuiltin(fnName, evaluateExpression(ast, node.children[0], env));
    }
    if (fnName == "type") {
        if (node.children.empty()) return Value::fromInt(0);
        Value arg = evaluateExpression(ast, node.children[0], env);
        int64_t tag = 3;
        switch (arg.type) {
            case ValueType::INT: tag = 0; break;
            case ValueType::FLOAT: tag = 1; break;
            case ValueType::BOOL: tag = 2; break;
            case ValueType::NIL: tag = 3; break;
            case ValueType::STRING: tag = 4; break;
            case ValueType::ARRAY: tag = 5; break;
            case ValueType::MAP: tag = 6; break;
            case ValueType::STRUCT_INSTANCE: tag = 7; break;
            case ValueType::FUNCTION: tag = 8; break;
            case ValueType::NATIVE_FUNCTION: tag = 9; break;
            case ValueType::ASYNC_HANDLE: tag = 10; break;
        }
        return Value::fromInt(tag);
    }
    if (fnName == "Range") {
        if (node.children.size() < 2) return Value::fromArray({});
        int64_t start = evaluateExpression(ast, node.children[0], env).intVal;
        int64_t end = evaluateExpression(ast, node.children[1], env).intVal;
        std::vector<Value> items;
        if (end > start) {
            if (static_cast<uint64_t>(end - start) > (1ull << 32)) {
                throw RuntimeError("Range size exceeds addressable memory");
            }
            items.reserve(static_cast<size_t>(end - start));
            for (int64_t i = start; i < end; ++i) items.push_back(Value::fromInt(i));
        }
        return Value::fromArray(std::move(items));
    }

    auto structIt = context.structs.find(fnName);
    if (structIt != context.structs.end()) {
        StructInstance si;
        si.typeName = structIt->second.name;
        for (size_t i = 0; i < structIt->second.fields.size(); ++i) {
            Value val = (i < node.children.size())
                ? evaluateExpression(ast, node.children[i], env)
                : Value::nil();
            si.fields[structIt->second.fields[i]] = std::move(val);
        }
        return Value::fromStruct(si);
    }

    Value fnVal = env->get(fnName);
    std::vector<Value> args;
    args.reserve(node.children.size());
    for (NodeIndex argIdx : node.children) {
        args.push_back(evaluateExpression(ast, argIdx, env));
    }
    if (fnVal.isFunction() && fnVal.funcVal) {
        return invokeFunction(*fnVal.funcVal, args);
    }
    if (fnVal.isNative() && fnVal.nativeVal) {
        return (*fnVal.nativeVal)(*this, args);
    }
    throw RuntimeError("Attempted to call non-callable value: " + fnName);
}

Value Evaluator::evaluateExpression(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env) {
    if (idx == INVALID_NODE) return Value::nil();
    const ASTNode& node = ast.get(idx);
    updateLocation(ast, node);

    switch (node.type) {
        case NodeType::LITERAL_INT:
            return Value::fromInt(std::get<int64_t>(node.literal.data));
        case NodeType::LITERAL_FLOAT:
            return Value::fromFloat(std::get<double>(node.literal.data));
        case NodeType::LITERAL_BOOL:
            return Value::fromBool(std::get<bool>(node.literal.data));
        case NodeType::LITERAL_STRING:
            return Value::fromString(std::get<std::string>(node.literal.data));
        case NodeType::LITERAL_NIL:
            return Value::nil();
        case NodeType::IDENTIFIER:
            if (env != context.globalEnv && !env->hasLocal(node.name) &&
                context.globalEnv->hasLocal(node.name) && !activeGlobalReads.empty()) {
                activeGlobalReads.back().insert(node.name);
            }
            return env->get(node.name);
        case NodeType::UNARY_OP:
            return evalUnary(node.unaryOp, evaluateExpression(ast, node.left, env));
        case NodeType::BINARY_OP: {
            if (node.binaryOp == BinaryOp::AND) {
                Value l = evaluateExpression(ast, node.left, env);
                if (!l.isTruthy()) return Value::fromInt(0);
                Value r = evaluateExpression(ast, node.right, env);
                return Value::fromInt(r.isTruthy() ? 1 : 0);
            }
            if (node.binaryOp == BinaryOp::OR) {
                Value l = evaluateExpression(ast, node.left, env);
                if (l.isTruthy()) return Value::fromInt(1);
                Value r = evaluateExpression(ast, node.right, env);
                return Value::fromInt(r.isTruthy() ? 1 : 0);
            }
            Value lhs = evaluateExpression(ast, node.left, env);
            Value rhs = evaluateExpression(ast, node.right, env);
            return evalBinary(node.binaryOp, lhs, rhs);
        }
        case NodeType::ARRAY_LITERAL: {
            std::vector<Value> elems;
            elems.reserve(node.children.size());
            for (NodeIndex ch : node.children) {
                elems.push_back(evaluateExpression(ast, ch, env));
            }
            return Value::fromArray(std::move(elems));
        }
        case NodeType::MAP_LITERAL: {
            auto m = std::make_shared<MapInstance>();
            for (size_t i = 0; i + 1 < node.children.size(); i += 2) {
                Value k = evaluateExpression(ast, node.children[i], env);
                Value v = evaluateExpression(ast, node.children[i + 1], env);
                m->entries[k] = std::move(v);
            }
            return Value::fromMap(std::move(m));
        }
        case NodeType::INDEX_ACCESS: {
            Value container = evaluateExpression(ast, node.left, env);
            Value index = evaluateExpression(ast, node.right, env);
            if (container.isArray() && container.arrayVal) {
                int64_t i = index.intVal;
                if (i < 0 || static_cast<size_t>(i) >= container.arrayVal->size()) return Value::nil();
                return (*container.arrayVal)[static_cast<size_t>(i)];
            }
            if (container.isMap() && container.mapVal) {
                auto it = container.mapVal->entries.find(index);
                return it != container.mapVal->entries.end() ? it->second : Value::nil();
            }
            throw RuntimeError("Index access requires array or map");
        }
        case NodeType::MEMBER_ACCESS: {
            if (node.left != INVALID_NODE) {
                const ASTNode& left = ast.get(node.left);
                if (left.type == NodeType::IDENTIFIER) {
                    auto aliasIt = stdlibAliases.find(left.name);
                    if (aliasIt != stdlibAliases.end() && aliasIt->second == "math") {
                        if (node.name == "PI" || node.name == "pi") return Value::fromFloat(3.14159265358979323846);
                        if (node.name == "E" || node.name == "e") return Value::fromFloat(2.71828182845904523536);
                    }
                }
            }
            Value obj = evaluateExpression(ast, node.left, env);
            if (node.name == "length" && obj.isArray() && obj.arrayVal) {
                return Value::fromInt(static_cast<int64_t>(obj.arrayVal->size()));
            }
            if (!obj.isStruct() || !obj.structVal) {
                throw RuntimeError("Member access requires struct instance for field: " + node.name);
            }
            auto it = obj.structVal->fields.find(node.name);
            return it != obj.structVal->fields.end() ? it->second : Value::nil();
        }
        case NodeType::AWAIT_EXPR:
            return evaluateExpression(ast, node.left, env);
        case NodeType::CALL:
            return evalCall(ast, node, env);
        default:
            throw RuntimeError(std::string("Unsupported expression node type in reference evaluator: ") +
                               nodeTypeToString(node.type));
    }
}

void Evaluator::assignMember(const AST& ast, const ASTNode& node, const Value& rhs,
                             const std::shared_ptr<Environment>& env) {
    Value obj = evaluateExpression(ast, node.left, env);
    if (!obj.isStruct() || !obj.structVal) {
        throw RuntimeError("Member assignment requires struct instance");
    }
    obj.structVal->fields[node.name] = rhs;
}

void Evaluator::assignIndex(const AST& ast, const ASTNode& node, const Value& rhs,
                            const std::shared_ptr<Environment>& env) {
    Value container = evaluateExpression(ast, node.left, env);
    Value key = evaluateExpression(ast, node.right, env);
    if (container.isArray() && container.arrayVal) {
        int64_t i = key.intVal;
        if (i < 0) throw RuntimeError("Negative array index");
        if (static_cast<size_t>(i) >= container.arrayVal->size()) {
            container.arrayVal->resize(static_cast<size_t>(i) + 1);
        }
        (*container.arrayVal)[static_cast<size_t>(i)] = rhs;
        return;
    }
    if (container.isMap() && container.mapVal) {
        container.mapVal->entries[key] = rhs;
        return;
    }
    throw RuntimeError("Index assignment requires array or map");
}

std::vector<Evaluator::DebugFrame> Evaluator::stackSnapshot() const {
    std::vector<DebugFrame> result;
    for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
        result.push_back({it->function, it->file, it->line, it->column});
    }
    return result;
}

void Evaluator::executeStatement(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env) {
    if (idx == INVALID_NODE) return;
    const ASTNode& node = ast.get(idx);
    updateLocation(ast, node);
    if (debugHook && !frames.empty()) {
        const EvalFrame& frame = frames.back();
        debugHook(frame.file, frame.function, frame.line, frame.column, env);
    }

    switch (node.type) {
        case NodeType::PROGRAM:
        case NodeType::BLOCK:
            for (NodeIndex ch : node.children) {
                executeStatement(ast, ch, env);
            }
            break;

        case NodeType::EXPR_STMT:
            evaluateExpression(ast, node.left, env);
            break;

        case NodeType::VAR_ASSIGN: {
            Value val = evaluateExpression(ast, node.left, env);
            if (env == context.globalEnv) {
                env->set(node.name, std::move(val));
            } else if (!env->hasLocal(node.name) && context.globalEnv->hasLocal(node.name) &&
                       !activeGlobalReads.empty() &&
                       activeGlobalReads.back().count(node.name) > 0) {
                context.globalEnv->set(node.name, std::move(val));
            } else {
                env->define(node.name, std::move(val));
            }
            break;
        }

        case NodeType::MEMBER_ASSIGN:
            assignMember(ast, node, evaluateExpression(ast, node.right, env), env);
            break;

        case NodeType::INDEX_ASSIGN:
            assignIndex(ast, node, evaluateExpression(ast, node.extra, env), env);
            break;

        case NodeType::CALL:
            evalCall(ast, node, env);
            break;

        case NodeType::IF_STMT: {
            Value cond = evaluateExpression(ast, node.left, env);
            if (cond.isTruthy()) {
                executeStatement(ast, node.right, env);
            } else if (node.extra != INVALID_NODE) {
                executeStatement(ast, node.extra, env);
            }
            break;
        }

        case NodeType::WHILE_STMT: {
            while (evaluateExpression(ast, node.left, env).isTruthy()) {
                try {
                    executeStatement(ast, node.right, env);
                } catch (const BreakSignal&) {
                    break;
                } catch (const ContinueSignal&) {
                    continue;
                }
            }
            break;
        }

        case NodeType::FOR_STMT: {
            const ASTNode& iterable = ast.get(node.left);
            if (iterable.type == NodeType::CALL && iterable.left != INVALID_NODE &&
                ast.get(iterable.left).name == "Range" && iterable.children.size() >= 2) {
                int64_t start = evaluateExpression(ast, iterable.children[0], env).intVal;
                int64_t end = evaluateExpression(ast, iterable.children[1], env).intVal;
                for (int64_t i = start; i < end; ++i) {
                    env->define(node.name, Value::fromInt(i));
                    try {
                        executeStatement(ast, node.right, env);
                    } catch (const BreakSignal&) {
                        break;
                    } catch (const ContinueSignal&) {
                        continue;
                    }
                }
            } else {
                Value seq = evaluateExpression(ast, node.left, env);
                ensureArray(seq, "for loop");
                for (const Value& elem : *seq.arrayVal) {
                    env->define(node.name, elem);
                    try {
                        executeStatement(ast, node.right, env);
                    } catch (const BreakSignal&) {
                        break;
                    } catch (const ContinueSignal&) {
                        continue;
                    }
                }
            }
            break;
        }

        case NodeType::BREAK_STMT:
            throw BreakSignal{};

        case NodeType::CONTINUE_STMT:
            throw ContinueSignal{};

        case NodeType::RETURN_STMT: {
            Value v = (node.left != INVALID_NODE) ? evaluateExpression(ast, node.left, env) : Value::nil();
            throw ReturnException(std::move(v));
        }

        case NodeType::THROW_STMT: {
            Value v = (node.left != INVALID_NODE) ? evaluateExpression(ast, node.left, env) : Value::nil();
            throw ThrownValueSignal(std::move(v), formatTrace());
        }

        case NodeType::TRY_STMT: {
            auto runFinally = [&]() {
                if (!node.children.empty() && node.children[0] != INVALID_NODE) {
                    executeStatement(ast, node.children[0], env);
                }
            };
            try {
                try {
                    executeStatement(ast, node.left, env);
                } catch (const ThrownValueSignal& sig) {
                    if (node.right != INVALID_NODE) {
                        if (!node.name.empty()) env->define(node.name, sig.value);
                        executeStatement(ast, node.right, env);
                    } else {
                        throw;
                    }
                } catch (const RuntimeError& err) {
                    if (node.right != INVALID_NODE) {
                        if (!node.name.empty()) env->define(node.name, Value::fromString(err.what()));
                        executeStatement(ast, node.right, env);
                    } else {
                        throw;
                    }
                }
            } catch (...) {
                runFinally();
                throw;
            }
            runFinally();
            break;
        }

        case NodeType::FUNC_DECL:
        case NodeType::ASYNC_FUNC_DECL: {
            FunctionDef def;
            def.name = node.name;
            def.params = node.paramNames;
            def.bodyIndex = node.left;
            def.isAsync = (node.type == NodeType::ASYNC_FUNC_DECL);
            def.closure = env;
            def.moduleAST = std::shared_ptr<const AST>(&ast, [](const AST*) {});
            env->define(node.name, Value::fromFunction(def));
            break;
        }

        case NodeType::STRUCT_DECL: {
            StructDef sd;
            sd.name = node.name;
            sd.fields = node.paramNames;
            context.structs[node.name] = std::move(sd);
            break;
        }

        case NodeType::IMPORT_STDLIB: {
            if (!nevaarize::isKnownStdlibModuleName(node.name)) {
                throw RuntimeError("Unknown stdlib module '" + node.name + "'");
            }
            stdlibAliases[node.name] = node.name;
            if (!node.paramNames.empty()) {
                stdlibAliases[node.paramNames[0]] = node.name;
            }
            break;
        }

        case NodeType::IMPORT_FILE: {
            if (node.paramNames.empty()) break;
            std::string filePath = node.name;
            std::string alias = node.paramNames[0];
            std::string resolvedPath = filePath;
            if (!nevaarize::path_util::isAbsolute(resolvedPath)) {
                std::string baseDir;
                if (!frames.empty()) {
                    baseDir = nevaarize::path_util::parentPath(frames.back().file);
                }
                if (baseDir.empty()) baseDir = nevaarize::path_util::currentPath();
                if (!nevaarize::path_util::isAbsolute(baseDir)) {
                    baseDir = nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), baseDir);
                }
                resolvedPath = nevaarize::path_util::joinPath(baseDir, resolvedPath);
            }
            std::string source;
            if (!nevaarize::stdio_io::readFile(resolvedPath, source)) {
                throw RuntimeError("Imported file not found: " + filePath);
            }
            Lexer lexer(source);
            auto tokens = lexer.tokenize();
            if (!lexer.errors().empty()) throw RuntimeError("Lexical error in imported file: " + filePath);
            Parser parser(tokens, source);
            parser.parse();
            if (parser.hasErrors()) throw RuntimeError("Parse error in imported file: " + filePath);
            auto imported = std::make_shared<AST>(std::move(parser.getAST()));
            importedASTs[alias] = imported;
            astFiles[imported.get()] = resolvedPath;
            const ASTNode& root = imported->get(imported->root());
            for (NodeIndex childIdx : root.children) {
                const ASTNode& child = imported->get(childIdx);
                if (child.type == NodeType::IMPORT_STDLIB) {
                    if (!nevaarize::isKnownStdlibModuleName(child.name)) {
                        throw RuntimeError("Unknown stdlib module '" + child.name + "'");
                    }
                    stdlibAliases[child.name] = child.name;
                    if (!child.paramNames.empty()) stdlibAliases[child.paramNames[0]] = child.name;
                } else if (child.type == NodeType::FUNC_DECL || child.type == NodeType::ASYNC_FUNC_DECL) {
                    FunctionDef def;
                    def.name = child.name;
                    def.params = child.paramNames;
                    def.bodyIndex = child.left;
                    def.isAsync = child.type == NodeType::ASYNC_FUNC_DECL;
                    def.closure = context.globalEnv;
                    def.moduleAST = imported;
                    context.globalEnv->define(alias + "_" + child.name, Value::fromFunction(def));
                    if (!context.globalEnv->has(child.name)) context.globalEnv->define(child.name, Value::fromFunction(def));
                } else if (child.type == NodeType::STRUCT_DECL) {
                    StructDef sd;
                    sd.name = child.name;
                    sd.fields = child.paramNames;
                    context.structs[child.name] = sd;
                    context.structs[alias + "_" + child.name] = sd;
                } else if (child.type == NodeType::IMPORT_FILE) {
                    executeStatement(*imported, childIdx, context.globalEnv);
                }
            }
            break;
        }

        default:
            throw RuntimeError(std::string("Unsupported statement node type in reference evaluator: ") +
                               nodeTypeToString(node.type));
    }
}

} // namespace nevaarize
