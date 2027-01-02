#include "crash_report.hpp"
#include "string.hpp"
#include "baremetal.hpp"
#include "math_arsenal.hpp"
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
#include "websocket.hpp"
#include "views.hpp"
#include "system.hpp"
#include "net.hpp"
#include "sync.hpp"
#include "orchestrator.hpp"
#include "edit.hpp"
#include "codegen.hpp"
#include "regex_engine.hpp"
#include "simd.hpp"
#include "crypto.hpp"
#include "crypto_asymmetric.hpp"
#include "path_util.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <ctime>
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
        std::string rendered = nevaarize::crash_report::redactText(formatValue(sig.value));
        nevaarize::console::err << "Unhandled Exception: " << rendered << nevaarize::console::endl;
        std::string trace = !sig.trace.empty() ? sig.trace : formatTrace();
        if (!trace.empty()) nevaarize::console::err << trace;
        frames.clear();
        throw RuntimeError("Unhandled Nevaarize exception: " + rendered);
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
        if (i < args.size()) {
            localEnv->define(fn.params[i], args[i]);
        } else if (i < fn.defaultArgs.size() && fn.defaultArgs[i] != INVALID_NODE && fn.moduleAST) {
            localEnv->define(fn.params[i], evaluateExpression(*fn.moduleAST, fn.defaultArgs[i], localEnv));
        } else {
            localEnv->define(fn.params[i], Value::nil());
        }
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
    if (memberName == "contains" && target.isMap() && target.mapVal) {
        if (args.empty()) return Value::fromInt(0);
        return Value::fromInt(target.mapVal->entries.count(args[0]) ? 1 : 0);
    }
    if (memberName == "contains" && target.isArray() && target.arrayVal) {
        if (args.empty()) return Value::fromInt(0);
        for (const auto& item : *target.arrayVal) {
            if (item == args[0]) return Value::fromInt(1);
        }
        return Value::fromInt(0);
    }
    if (memberName == "get" && target.isMap() && target.mapVal) {
        if (args.empty()) return Value::nil();
        auto it = target.mapVal->entries.find(args[0]);
        if (it != target.mapVal->entries.end()) return it->second;
        return args.size() > 1 ? args[1] : Value::nil();
    }
    if (memberName == "map" && target.isArray() && target.arrayVal) {
        if (args.empty() || !args[0].isFunction() || !args[0].funcVal) {
            throw RuntimeError("array.map requires a function argument");
        }
        std::vector<Value> out;
        out.reserve(target.arrayVal->size());
        for (const auto& item : *target.arrayVal) {
            std::vector<Value> cArgs = {item};
            out.push_back(invokeFunction(*args[0].funcVal, cArgs));
        }
        return Value::fromArray(std::move(out));
    }
    if (memberName == "filter" && target.isArray() && target.arrayVal) {
        if (args.empty() || !args[0].isFunction() || !args[0].funcVal) {
            throw RuntimeError("array.filter requires a function argument");
        }
        std::vector<Value> out;
        for (const auto& item : *target.arrayVal) {
            std::vector<Value> cArgs = {item};
            if (invokeFunction(*args[0].funcVal, cArgs).isTruthy()) out.push_back(item);
        }
        return Value::fromArray(std::move(out));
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
        if (memberName == "replaceFirst" || memberName == "ReplaceFirst") {
            std::string oldStr = argString(0);
            std::string newStr = argString(1);
            if (oldStr.empty()) return Value::fromString(text);
            size_t pos = text.find(oldStr);
            if (pos == std::string::npos) return Value::fromString(text);
            return Value::fromString(text.substr(0, pos) + newStr + text.substr(pos + oldStr.size()));
        }
        if (memberName == "replaceLast" || memberName == "ReplaceLast") {
            std::string oldStr = argString(0);
            std::string newStr = argString(1);
            if (oldStr.empty()) return Value::fromString(text);
            size_t pos = text.rfind(oldStr);
            if (pos == std::string::npos) return Value::fromString(text);
            return Value::fromString(text.substr(0, pos) + newStr + text.substr(pos + oldStr.size()));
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
        if (memberName == "lastIndexOf" || memberName == "LastIndexOf") {
            std::string needle = argString(0);
            if (needle.empty()) return Value::fromInt(static_cast<int64_t>(text.size()));
            size_t pos = text.rfind(needle);
            return Value::fromInt(pos == std::string::npos ? -1 : static_cast<int64_t>(pos));
        }
        if (memberName == "count" || memberName == "Count") {
            std::string needle = argString(0);
            if (needle.empty()) return Value::fromInt(0);
            int64_t cnt = 0;
            size_t pos = 0;
            while ((pos = text.find(needle, pos)) != std::string::npos) {
                cnt++;
                pos += needle.size();
            }
            return Value::fromInt(cnt);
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

