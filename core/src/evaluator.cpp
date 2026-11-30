/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Evaluator.cpp - Native C++23 Reference AST Evaluator Oracle
 *
 * Implements exact Nevaarize language semantics in pure C++23 without JIT
 * code generation so differential tests can cross-check JIT output against
 * an independent native oracle.
 */

#include "evaluator.hpp"
#include <cmath>
#include <cstdio>
#include <iostream>
#include <limits>
#include <sstream>

namespace nevaarize {

Evaluator::Evaluator() = default;

std::string Evaluator::formatValue(const Value& val) {
    switch (val.type) {
        case ValueType::NIL:
            return "nil";
        case ValueType::BOOL:
            return val.boolVal ? "1" : "0";
        case ValueType::INT:
            return std::to_string(val.intVal);
        case ValueType::FLOAT: {
            double d = val.floatVal;
            char buf[64];
            if (std::isfinite(d) && d >= -9007199254740992.0 && d <= 9007199254740992.0 &&
                d == static_cast<double>(static_cast<int64_t>(d))) {
                std::snprintf(buf, sizeof(buf), "%.1f", d);
            } else {
                std::snprintf(buf, sizeof(buf), "%g", d);
            }
            return std::string(buf);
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

void Evaluator::execute(const AST& ast) {
    if (ast.root() == INVALID_NODE) return;
    const ASTNode& root = ast.get(ast.root());
    for (NodeIndex child : root.children) {
        executeStatement(ast, child, context.globalEnv);
    }
}

Value Evaluator::invokeFunction(const FunctionDef& fn, const std::vector<Value>& args) {
    if (callDepth >= MAX_CALL_DEPTH) {
        throw RuntimeError("Maximum call stack depth exceeded");
    }
    callDepth++;
    auto localEnv = std::make_shared<Environment>(fn.closure ? fn.closure : context.globalEnv);
    for (size_t i = 0; i < fn.params.size(); ++i) {
        localEnv->define(fn.params[i], i < args.size() ? args[i] : Value::nil());
    }

    Value result = Value::nil();
    try {
        if (fn.moduleAST && fn.bodyIndex != INVALID_NODE) {
            executeStatement(*fn.moduleAST, fn.bodyIndex, localEnv);
        }
    } catch (const ReturnException& ret) {
        result = ret.value;
    } catch (...) {
        callDepth--;
        throw;
    }
    callDepth--;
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
    if (op == BinaryOp::ADD && (lhs.isString() || rhs.isString())) {
        return Value::fromString(formatValue(lhs) + formatValue(rhs));
    }

    if (lhs.isFloat() || rhs.isFloat()) {
        double a = lhs.isFloat() ? lhs.floatVal : static_cast<double>(lhs.intVal);
        double b = rhs.isFloat() ? rhs.floatVal : static_cast<double>(rhs.intVal);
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

Value Evaluator::evalMemberCall(const AST& ast, const ASTNode& node, const ASTNode& callee,
                                const std::shared_ptr<Environment>& env, bool& handled) {
    handled = false;
    if (callee.left == INVALID_NODE) return Value::nil();

    const std::string& memberName = callee.name;
    Value target = evaluateExpression(ast, callee.left, env);

    if (memberName == "size" || memberName == "length") {
        handled = true;
        if (target.isArray() && target.arrayVal) return Value::fromInt(static_cast<int64_t>(target.arrayVal->size()));
        if (target.isMap() && target.mapVal) return Value::fromInt(static_cast<int64_t>(target.mapVal->entries.size()));
        if (target.isString() && target.stringVal) return Value::fromInt(static_cast<int64_t>(target.stringVal->size()));
        return Value::fromInt(0);
    }
    if (memberName == "push" && target.isArray() && target.arrayVal) {
        handled = true;
        if (node.children.empty()) return target;
        Value item = evaluateExpression(ast, node.children[0], env);
        target.arrayVal->push_back(std::move(item));
        return target;
    }
    if (memberName == "pop" && target.isArray() && target.arrayVal) {
        handled = true;
        if (target.arrayVal->empty()) return Value::nil();
        Value last = target.arrayVal->back();
        target.arrayVal->pop_back();
        return last;
    }
    if (memberName == "has" && target.isMap() && target.mapVal) {
        handled = true;
        if (node.children.empty()) return Value::fromInt(0);
        Value key = evaluateExpression(ast, node.children[0], env);
        return Value::fromInt(target.mapVal->entries.count(key) ? 1 : 0);
    }
    if (memberName == "remove" && target.isMap() && target.mapVal) {
        handled = true;
        if (node.children.empty()) return Value::fromInt(0);
        Value key = evaluateExpression(ast, node.children[0], env);
        return Value::fromInt(static_cast<int64_t>(target.mapVal->entries.erase(key)));
    }
    if (memberName == "keys" && target.isMap() && target.mapVal) {
        handled = true;
        std::vector<Value> ks;
        ks.reserve(target.mapVal->entries.size());
        for (const auto& kv : target.mapVal->entries) ks.push_back(kv.first);
        return Value::fromArray(std::move(ks));
    }
    if (memberName == "values" && target.isMap() && target.mapVal) {
        handled = true;
        std::vector<Value> vs;
        vs.reserve(target.mapVal->entries.size());
        for (const auto& kv : target.mapVal->entries) vs.push_back(kv.second);
        return Value::fromArray(std::move(vs));
    }
    return Value::nil();
}

Value Evaluator::evalCall(const AST& ast, const ASTNode& node, const std::shared_ptr<Environment>& env) {
    if (node.left == INVALID_NODE) {
        throw RuntimeError("Invalid call expression with missing callee");
    }
    const ASTNode& callee = ast.get(node.left);

    if (callee.type == NodeType::MEMBER_ACCESS) {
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
            if (i > 0) std::cout << ' ';
            Value v = evaluateExpression(ast, node.children[i], env);
            std::cout << formatValue(v);
        }
        std::cout << std::endl;
        return Value::nil();
    }
    if (fnName == "write") {
        for (NodeIndex ch : node.children) {
            Value v = evaluateExpression(ast, ch, env);
            std::cout << formatValue(v);
        }
        std::cout << std::flush;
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
            Value obj = evaluateExpression(ast, node.left, env);
            if (!obj.isStruct() || !obj.structVal) {
                throw RuntimeError("Member access requires struct instance for field: " + node.name);
            }
            auto it = obj.structVal->fields.find(node.name);
            return it != obj.structVal->fields.end() ? it->second : Value::nil();
        }
        case NodeType::CALL:
            return evalCall(ast, node, env);
        default:
            throw RuntimeError("Unsupported expression node type in reference evaluator");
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

void Evaluator::executeStatement(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env) {
    if (idx == INVALID_NODE) return;
    const ASTNode& node = ast.get(idx);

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
            throw ThrownValueSignal(std::move(v));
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

        default:
            throw RuntimeError("Unsupported statement node type in reference evaluator");
    }
}

} // namespace nevaarize
