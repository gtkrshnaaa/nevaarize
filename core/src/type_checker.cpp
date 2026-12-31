/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * type_checker.cpp - Nevaarize Optional Static Type Checker Implementation
 */

#include "type_checker.hpp"
#include "numeric_text.hpp"
#include <unordered_set>

namespace nevaarize {

namespace {

TypeExpr makeType(TypeKind kind) {
    TypeExpr t;
    t.kind = kind;
    return t;
}

TypeExpr makeArrayType(TypeExpr elem) {
    TypeExpr t;
    t.kind = TypeKind::ARRAY;
    t.args.push_back(std::move(elem));
    return t;
}

TypeExpr makeMapType(TypeExpr key, TypeExpr val) {
    TypeExpr t;
    t.kind = TypeKind::MAP;
    t.args.push_back(std::move(key));
    t.args.push_back(std::move(val));
    return t;
}

TypeExpr makeTaskType(TypeExpr inner) {
    TypeExpr t;
    t.kind = TypeKind::TASK;
    t.args.push_back(std::move(inner));
    return t;
}

bool isNumeric(TypeKind k) {
    return k == TypeKind::INT || k == TypeKind::I32 ||
           k == TypeKind::U32 || k == TypeKind::U64 ||
           k == TypeKind::BYTE || k == TypeKind::FLOAT ||
           k == TypeKind::F32;
}

bool isIntKind(TypeKind k) {
    return k == TypeKind::INT || k == TypeKind::I32 ||
           k == TypeKind::U32 || k == TypeKind::U64 ||
           k == TypeKind::BYTE;
}

bool isFloatKind(TypeKind k) {
    return k == TypeKind::FLOAT || k == TypeKind::F32;
}

bool scanAstForAnnotations(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE || idx >= ast.size()) return false;
    const ASTNode& node = ast.get(idx);
    if (node.hasTypeAnnotations) return true;
    if (scanAstForAnnotations(ast, node.left)) return true;
    if (scanAstForAnnotations(ast, node.right)) return true;
    if (scanAstForAnnotations(ast, node.extra)) return true;
    for (NodeIndex child : node.children) {
        if (scanAstForAnnotations(ast, child)) return true;
    }
    return false;
}

} // namespace

bool TypeChecker::astHasTypeAnnotations(const AST& ast) {
    return scanAstForAnnotations(ast, ast.root());
}

void TypeChecker::addError(int32_t line, int32_t column, const std::string& message, const std::string& ruleId) {
    diagnostics.push_back({line, column, message, ruleId});
}

void TypeChecker::pushScope() {
    scopes.emplace_back();
    ownershipScopes.emplace_back();
}

void TypeChecker::popScope() {
    if (!scopes.empty()) scopes.pop_back();
    if (!ownershipScopes.empty()) ownershipScopes.pop_back();
}

void TypeChecker::bindVar(const std::string& name, const TypeExpr& type) {
    if (scopes.empty()) pushScope();
    scopes.back()[name] = type;
    ownershipScopes.back()[name] = OwnershipState::LIVE;
}

void TypeChecker::markMoved(const std::string& name, int32_t line, int32_t column) {
    for (size_t idx = ownershipScopes.size(); idx > 0; --idx) {
        size_t s = idx - 1;
        auto found = ownershipScopes[s].find(name);
        if (found != ownershipScopes[s].end()) {
            if (!loopScopeStack.empty() && s < loopScopeStack.back()) {
                addError(line, column,
                         "Cannot move outer owned pointer '" + name +
                         "' inside a loop (would leave it moved on subsequent iterations)",
                         "mem.moveInLoop");
            }
            found->second = OwnershipState::MOVED;
            return;
        }
    }
}

void TypeChecker::markLive(const std::string& name) {
    for (auto it = ownershipScopes.rbegin(); it != ownershipScopes.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) {
            found->second = OwnershipState::LIVE;
            return;
        }
    }
}

TypeChecker::OwnershipState TypeChecker::getOwnershipState(const std::string& name) const {
    for (auto it = ownershipScopes.rbegin(); it != ownershipScopes.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return found->second;
    }
    return OwnershipState::LIVE;
}

bool TypeChecker::isMoved(const std::string& name) const {
    return getOwnershipState(name) == OwnershipState::MOVED;
}

TypeExpr TypeChecker::lookupVar(const std::string& name) const {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return found->second;
    }
    return makeType(TypeKind::UNKNOWN);
}

bool TypeChecker::isVarDeclaredInCurrentOrOuter(const std::string& name) const {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
        if (it->find(name) != it->end()) return true;
    }
    return false;
}

bool TypeChecker::validateTypeExpr(const TypeExpr& type, int32_t line, int32_t column) {
    switch (type.kind) {
        case TypeKind::UNKNOWN:
            return true;
        case TypeKind::INT:
        case TypeKind::FLOAT:
        case TypeKind::BOOL:
        case TypeKind::STRING:
        case TypeKind::ANY:
        case TypeKind::VOID:
        case TypeKind::NIL:
        case TypeKind::I32:
        case TypeKind::U32:
        case TypeKind::U64:
        case TypeKind::F32:
        case TypeKind::BYTE:
            return true;
        case TypeKind::RESULT:
            if (type.args.size() != 2) {
                addError(line, column, "result type requires exactly 2 type arguments", "type.invalidGenericArity");
                return false;
            }
            return validateTypeExpr(type.args[0], line, column) &&
                   validateTypeExpr(type.args[1], line, column);
        case TypeKind::TUPLE: {
            if (type.args.size() < 2) {
                addError(line, column, "tuple type requires at least 2 element types", "type.invalidGenericArity");
                return false;
            }
            bool ok = true;
            for (const auto& arg : type.args) {
                if (!validateTypeExpr(arg, line, column)) ok = false;
            }
            return ok;
        }
        case TypeKind::ENUM:
            if (enums.find(type.name) == enums.end()) {
                addError(line, column, "Unknown enum type '" + type.name + "'", "type.unknownType");
                return false;
            }
            return true;
        case TypeKind::ARRAY:
            if (type.args.size() != 1) {
                addError(line, column, "array type requires exactly 1 type argument", "type.invalidGenericArity");
                return false;
            }
            return validateTypeExpr(type.args[0], line, column);
        case TypeKind::MAP:
            if (type.args.size() != 2) {
                addError(line, column, "map type requires exactly 2 type arguments", "type.invalidGenericArity");
                return false;
            }
            return validateTypeExpr(type.args[0], line, column) &&
                   validateTypeExpr(type.args[1], line, column);
        case TypeKind::TASK:
            if (type.args.size() != 1) {
                addError(line, column, "task type requires exactly 1 type argument", "type.invalidGenericArity");
                return false;
            }
            return validateTypeExpr(type.args[0], line, column);
        case TypeKind::PTR:
            if (type.args.size() != 1) {
                addError(line, column, "pointer type requires exactly 1 target type", "type.invalidGenericArity");
                return false;
            }
            return validateTypeExpr(type.args[0], line, column);
        case TypeKind::REF:
            if (type.args.size() != 1) {
                addError(line, column, "borrow type requires exactly 1 target type", "type.invalidGenericArity");
                return false;
            }
            return validateTypeExpr(type.args[0], line, column);
        case TypeKind::FUNC: {
            bool ok = true;
            for (const auto& arg : type.args) {
                if (!validateTypeExpr(arg, line, column)) ok = false;
            }
            return ok;
        }
        case TypeKind::STRUCT:
            if (structs.find(type.name) == structs.end() &&
                enums.find(type.name) == enums.end()) {
                addError(line, column, "Unknown type '" + type.name + "'", "type.unknownType");
                return false;
            }
            return true;
    }
    return true;
}

bool TypeChecker::isAssignable(const TypeExpr& target, const TypeExpr& source) const {
    if (!target.isSpecified() || !source.isSpecified()) return true;
    if (target.kind == TypeKind::ANY || source.kind == TypeKind::ANY) return true;
    if (source.kind == TypeKind::NIL) {
        return target.nullable || target.kind == TypeKind::NIL;
    }
    if (source.nullable && !target.nullable) {
        return false;
    }
    if (target.kind == TypeKind::STRUCT && source.kind == TypeKind::ENUM) {
        return target.name == source.name;
    }
    if (target.kind == TypeKind::ENUM && source.kind == TypeKind::STRUCT) {
        return target.name == source.name;
    }
    if (target.kind == TypeKind::PTR && target.args.size() == 1) {
        if (source.kind == TypeKind::PTR && source.args.size() == 1) {
            return isAssignable(target.args[0], source.args[0]);
        }
        // Smart owned pointer auto-boxes a matching value expression (e.g. p: *Buffer = Buffer(...)).
        return isAssignable(target.args[0], source);
    }
    if (target.kind == TypeKind::REF && target.args.size() == 1) {
        if ((source.kind == TypeKind::REF || source.kind == TypeKind::PTR) && source.args.size() == 1) {
            return isAssignable(target.args[0], source.args[0]);
        }
        return false;
    }
    if (target.kind == source.kind) {
        if (target.kind == TypeKind::STRUCT || target.kind == TypeKind::ENUM) {
            return target.name == source.name;
        }
        if (target.args.size() != source.args.size()) return false;
        for (size_t i = 0; i < target.args.size(); ++i) {
            // Empty/unknown generic arg in inferred literal matches any target element type.
            if (!source.args[i].isSpecified()) continue;
            if (!isAssignable(target.args[i], source.args[i])) return false;
        }
        return true;
    }
    // Sized integer primitives interoperate with int/integer types (range checked on literals).
    if (isIntKind(target.kind) && isIntKind(source.kind)) return true;
    // Widen int/float primitives into float/f32.
    if (isFloatKind(target.kind) && isNumeric(source.kind)) return true;
    return false;
}

void TypeChecker::checkLiteralRange(const AST& ast, NodeIndex exprIdx, const TypeExpr& target) {
    if (exprIdx == INVALID_NODE || exprIdx >= ast.size()) return;
    const ASTNode& expr = ast.get(exprIdx);
    int64_t val = 0;
    if (expr.type == NodeType::LITERAL_INT) {
        val = std::get<int64_t>(expr.literal.data);
    } else if (expr.type == NodeType::UNARY_OP && expr.unaryOp == UnaryOp::NEG &&
               expr.left != INVALID_NODE && ast.get(expr.left).type == NodeType::LITERAL_INT) {
        val = -std::get<int64_t>(ast.get(expr.left).literal.data);
    } else {
        return;
    }
    if (target.kind == TypeKind::BYTE && (val < 0 || val > 255)) {
        addError(expr.line, expr.column,
                 "Literal value " + nevaarize::formatDecimal(val) + " out of range for 'byte' (0..255)",
                 "type.rangeError");
    } else if (target.kind == TypeKind::I32 && (val < -2147483648LL || val > 2147483647LL)) {
        addError(expr.line, expr.column,
                 "Literal value " + nevaarize::formatDecimal(val) + " out of range for 'i32'",
                 "type.rangeError");
    } else if (target.kind == TypeKind::U32 && (val < 0 || val > 4294967295LL)) {
        addError(expr.line, expr.column,
                 "Literal value " + nevaarize::formatDecimal(val) + " out of range for 'u32'",
                 "type.rangeError");
    } else if (target.kind == TypeKind::U64 && val < 0) {
        addError(expr.line, expr.column,
                 "Negative literal value " + nevaarize::formatDecimal(val) + " out of range for 'u64'",
                 "type.rangeError");
    }
}

std::string TypeChecker::extractNonNullNarrowVar(const AST& ast, NodeIndex condIdx) const {
    if (condIdx == INVALID_NODE || condIdx >= ast.size()) return "";
    const ASTNode& cond = ast.get(condIdx);
    if (cond.type != NodeType::BINARY_OP || cond.binaryOp != BinaryOp::NEQ) return "";
    if (cond.left == INVALID_NODE || cond.right == INVALID_NODE) return "";
    const ASTNode& l = ast.get(cond.left);
    const ASTNode& r = ast.get(cond.right);
    if (l.type == NodeType::IDENTIFIER && r.type == NodeType::IDENTIFIER && r.name == "nil") {
        return l.name;
    }
    if (r.type == NodeType::IDENTIFIER && l.type == NodeType::IDENTIFIER && l.name == "nil") {
        return r.name;
    }
    return "";
}

void TypeChecker::collectDeclarations(const AST& ast, NodeIndex root) {
    if (root == INVALID_NODE || root >= ast.size()) return;
    const ASTNode& prog = ast.get(root);
    for (NodeIndex childIdx : prog.children) {
        if (childIdx == INVALID_NODE || childIdx >= ast.size()) continue;
        const ASTNode& node = ast.get(childIdx);
        if (node.type == NodeType::ENUM_DECL) {
            EnumSig esig;
            esig.name = node.name;
            for (NodeIndex vIdx : node.children) {
                if (vIdx == INVALID_NODE || vIdx >= ast.size()) continue;
                const ASTNode& vnode = ast.get(vIdx);
                EnumVariantSig vsig;
                vsig.name = vnode.name;
                vsig.fieldNames = vnode.paramNames;
                vsig.fieldTypes = vnode.paramTypes;
                esig.variants[vsig.name] = std::move(vsig);
            }
            enums[esig.name] = std::move(esig);
        } else if (node.type == NodeType::STRUCT_DECL) {
            StructSig sig;
            sig.name = node.name;
            sig.isTyped = node.hasTypeAnnotations;
            sig.fieldNames = node.paramNames;
            if (sig.isTyped) {
                for (size_t i = 0; i < node.paramNames.size(); ++i) {
                    TypeExpr ft = (i < node.paramTypes.size()) ? node.paramTypes[i] : makeType(TypeKind::UNKNOWN);
                    if (!ft.isSpecified()) {
                        addError(node.line, node.column,
                                 "Typed struct '" + node.name + "' field '" + node.paramNames[i] +
                                 "' requires a type annotation (use 'any' for dynamic fields)",
                                 "type.missingFieldType");
                    }
                    sig.fieldTypes[node.paramNames[i]] = ft;
                }
            }
            structs[sig.name] = std::move(sig);
        } else if (node.type == NodeType::FUNC_DECL || node.type == NodeType::ASYNC_FUNC_DECL) {
            FuncSig sig;
            sig.name = node.name;
            sig.isAsync = (node.type == NodeType::ASYNC_FUNC_DECL);
            sig.isTyped = node.hasTypeAnnotations;
            sig.returnType = node.declaredType;
            if (sig.isTyped) {
                sig.paramTypes.resize(node.paramNames.size());
                for (size_t i = 0; i < node.paramNames.size(); ++i) {
                    TypeExpr pt = (i < node.paramTypes.size()) ? node.paramTypes[i] : makeType(TypeKind::UNKNOWN);
                    if (!pt.isSpecified()) {
                        addError(node.line, node.column,
                                 "Typed function '" + node.name + "' parameter '" + node.paramNames[i] +
                                 "' requires a type annotation (use 'any' for dynamic parameters)",
                                 "type.missingParamType");
                    }
                    sig.paramTypes[i] = pt;
                }
            }
            functions[sig.name] = std::move(sig);
        }
    }

    // Validate all struct and function annotation type references now that all structs are known.
    for (const auto& [name, sig] : structs) {
        if (!sig.isTyped) continue;
        for (const auto& [fname, ftype] : sig.fieldTypes) {
            validateTypeExpr(ftype, 0, 0);
        }
    }
    for (const auto& [name, sig] : functions) {
        if (!sig.isTyped) continue;
        for (const auto& pt : sig.paramTypes) {
            validateTypeExpr(pt, 0, 0);
        }
        if (sig.returnType.isSpecified()) {
            validateTypeExpr(sig.returnType, 0, 0);
        }
    }
}

TypeCheckResult TypeChecker::check(const AST& ast) {
    TypeCheckResult result;
    functions.clear();
    structs.clear();
    enums.clear();
    scopes.clear();
    diagnostics.clear();
    inTypedFunction = false;
    currentHasExplicitReturn = false;
    currentExpectedReturn = makeType(TypeKind::UNKNOWN);
    currentInferredReturns.clear();

    if (!astHasTypeAnnotations(ast)) {
        return result;
    }

    result.hasTypedConstructs = true;
    NodeIndex root = ast.root();
    if (root == INVALID_NODE || root >= ast.size()) {
        return result;
    }

    pushScope();
    collectDeclarations(ast, root);

    const ASTNode& prog = ast.get(root);
    for (NodeIndex childIdx : prog.children) {
        checkNode(ast, childIdx);
    }

    popScope();
    result.diagnostics = std::move(diagnostics);
    return result;
}

void TypeChecker::checkBlock(const AST& ast, NodeIndex blockIdx) {
    if (blockIdx == INVALID_NODE || blockIdx >= ast.size()) return;
    const ASTNode& block = ast.get(blockIdx);
    for (NodeIndex childIdx : block.children) {
        checkNode(ast, childIdx);
    }
}

void TypeChecker::checkFunction(const AST& ast, const ASTNode& node) {
    auto it = functions.find(node.name);
    if (it == functions.end() || !it->second.isTyped) {
        // Untyped function: still check any typed bindings inside it.
        pushScope();
        for (const auto& pname : node.paramNames) {
            bindVar(pname, makeType(TypeKind::ANY));
        }
        checkBlock(ast, node.left);
        popScope();
        return;
    }

    const FuncSig& sig = it->second;
    bool savedInTyped = inTypedFunction;
    bool savedHasExplicit = currentHasExplicitReturn;
    TypeExpr savedExpected = currentExpectedReturn;
    std::vector<TypeExpr> savedInferred = std::move(currentInferredReturns);

    inTypedFunction = true;
    currentHasExplicitReturn = sig.returnType.isSpecified();
    currentExpectedReturn = sig.returnType;
    currentInferredReturns.clear();

    pushScope();
    for (size_t i = 0; i < node.paramNames.size(); ++i) {
        TypeExpr pt = (i < sig.paramTypes.size()) ? sig.paramTypes[i] : makeType(TypeKind::ANY);
        bindVar(node.paramNames[i], pt);
    }
    checkBlock(ast, node.left);
    popScope();

    if (!currentHasExplicitReturn && !currentInferredReturns.empty()) {
        TypeExpr first = currentInferredReturns[0];
        for (size_t i = 1; i < currentInferredReturns.size(); ++i) {
            if (!isAssignable(first, currentInferredReturns[i]) &&
                !isAssignable(currentInferredReturns[i], first)) {
                addError(node.line, node.column,
                         "Inconsistent inferred return types in function '" + node.name +
                         "': '" + first.toString() + "' vs '" + currentInferredReturns[i].toString() + "'",
                         "type.returnMismatch");
                break;
            }
        }
        if (it->second.returnType.kind == TypeKind::UNKNOWN) {
            it->second.returnType = first;
        }
    }

    inTypedFunction = savedInTyped;
    currentHasExplicitReturn = savedHasExplicit;
    currentExpectedReturn = savedExpected;
    currentInferredReturns = std::move(savedInferred);
}

void TypeChecker::checkNode(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE || idx >= ast.size()) return;
    const ASTNode& node = ast.get(idx);

    switch (node.type) {
        case NodeType::FUNC_DECL:
        case NodeType::ASYNC_FUNC_DECL:
            checkFunction(ast, node);
            return;

        case NodeType::STRUCT_DECL:
        case NodeType::ENUM_DECL:
        case NodeType::IMPORT_STDLIB:
        case NodeType::IMPORT_FILE:
            return;

        case NodeType::TUPLE_ASSIGN: {
            TypeExpr rhs = inferExpr(ast, node.left, nullptr);
            if (rhs.kind == TypeKind::TUPLE) {
                if (rhs.args.size() != node.paramNames.size()) {
                    addError(node.line, node.column,
                             "Tuple destructuring arity mismatch: expected " +
                             nevaarize::formatDecimal(static_cast<int64_t>(rhs.args.size())) +
                             " variable(s), got " +
                             nevaarize::formatDecimal(static_cast<int64_t>(node.paramNames.size())),
                             "type.arityMismatch");
                } else {
                    for (size_t i = 0; i < node.paramNames.size(); ++i) {
                        bindVar(node.paramNames[i], rhs.args[i]);
                    }
                }
            } else if (rhs.kind == TypeKind::ARRAY && rhs.args.size() == 1) {
                for (const auto& name : node.paramNames) {
                    bindVar(name, rhs.args[0]);
                }
            } else {
                for (const auto& name : node.paramNames) {
                    bindVar(name, makeType(TypeKind::ANY));
                }
            }
            return;
        }

        case NodeType::BLOCK:
            pushScope();
            checkBlock(ast, idx);
            popScope();
            return;

        case NodeType::VAR_ASSIGN: {
            if (node.hasTypeAnnotations) {
                validateTypeExpr(node.declaredType, node.line, node.column);
                checkLiteralRange(ast, node.left, node.declaredType);
                TypeExpr rhs = inferExpr(ast, node.left, &node.declaredType);
                if (!isAssignable(node.declaredType, rhs)) {
                    addError(node.line, node.column,
                             "Type mismatch in binding '" + node.name + "': expected '" +
                             node.declaredType.toString() + "', got '" + rhs.toString() + "'",
                             "type.assignmentMismatch");
                }
                if (node.declaredType.kind != TypeKind::REF && node.left != INVALID_NODE) {
                    const ASTNode& rhsNode = ast.get(node.left);
                    if (rhsNode.type == NodeType::IDENTIFIER && rhs.kind == TypeKind::PTR && rhsNode.name != node.name) {
                        markMoved(rhsNode.name, node.line, node.column);
                    }
                }
                bindVar(node.name, node.declaredType);
            } else {
                TypeExpr rhs = inferExpr(ast, node.left, nullptr);
                if (node.left != INVALID_NODE) {
                    const ASTNode& rhsNode = ast.get(node.left);
                    if (rhsNode.type == NodeType::IDENTIFIER && rhs.kind == TypeKind::PTR && rhsNode.name != node.name) {
                        markMoved(rhsNode.name, node.line, node.column);
                    }
                }
                if (isVarDeclaredInCurrentOrOuter(node.name)) {
                    markLive(node.name);
                    TypeExpr existing = lookupVar(node.name);
                    if (inTypedFunction || (existing.isSpecified() && existing.kind != TypeKind::ANY)) {
                        if (!isAssignable(existing, rhs)) {
                            addError(node.line, node.column,
                                     "Cannot assign value of type '" + rhs.toString() +
                                     "' to variable '" + node.name + "' of type '" +
                                     existing.toString() + "'",
                                     "type.assignmentMismatch");
                        }
                    }
                } else {
                    bindVar(node.name, inTypedFunction ? rhs : makeType(TypeKind::ANY));
                }
            }
            return;
        }

        case NodeType::MEMBER_ASSIGN: {
            TypeExpr objType = inferExpr(ast, node.left, nullptr);
            if ((objType.kind == TypeKind::PTR || objType.kind == TypeKind::REF) && objType.args.size() == 1) {
                objType = objType.args[0];
            }
            TypeExpr valType = inferExpr(ast, node.right, nullptr);
            if (objType.kind == TypeKind::STRUCT) {
                auto sit = structs.find(objType.name);
                if (sit != structs.end() && sit->second.isTyped) {
                    auto fit = sit->second.fieldTypes.find(node.name);
                    if (fit == sit->second.fieldTypes.end()) {
                        addError(node.line, node.column,
                                 "Struct '" + objType.name + "' has no field '" + node.name + "'",
                                 "type.unknownField");
                    } else if (!isAssignable(fit->second, valType)) {
                        addError(node.line, node.column,
                                 "Cannot assign '" + valType.toString() + "' to field '" +
                                 objType.name + "." + node.name + "' of type '" +
                                 fit->second.toString() + "'",
                                 "type.assignmentMismatch");
                    }
                }
            }
            return;
        }

        case NodeType::DEREF_ASSIGN: {
            TypeExpr ptrType = inferExpr(ast, node.left, nullptr);
            TypeExpr valType = inferExpr(ast, node.right, nullptr);
            if ((ptrType.kind == TypeKind::PTR || ptrType.kind == TypeKind::REF) && ptrType.args.size() == 1) {
                if (!isAssignable(ptrType.args[0], valType)) {
                    addError(node.line, node.column,
                             "Cannot assign '" + valType.toString() + "' through pointer to '" +
                             ptrType.args[0].toString() + "'",
                             "type.assignmentMismatch");
                }
            } else if (ptrType.isSpecified() && ptrType.kind != TypeKind::ANY) {
                addError(node.line, node.column,
                         "Cannot dereference non-pointer type '" + ptrType.toString() + "'",
                         "mem.invalidDeref");
            }
            return;
        }

        case NodeType::INDEX_ASSIGN: {
            TypeExpr targetType = inferExpr(ast, node.left, nullptr);
            TypeExpr indexType = inferExpr(ast, node.right, nullptr);
            TypeExpr valueType = inferExpr(ast, node.extra, nullptr);
            if ((targetType.kind == TypeKind::PTR || targetType.kind == TypeKind::REF) && targetType.args.size() == 1) {
                if (indexType.isSpecified() && indexType.kind != TypeKind::ANY && !isIntKind(indexType.kind)) {
                    addError(node.line, node.column,
                             "Pointer index must be integer, got '" + indexType.toString() + "'",
                             "type.indexMismatch");
                }
                if (!isAssignable(targetType.args[0], valueType)) {
                    addError(node.line, node.column,
                             "Cannot store '" + valueType.toString() + "' through pointer index '" +
                             targetType.toString() + "'",
                             "type.assignmentMismatch");
                }
                return;
            }
            if (targetType.kind == TypeKind::ARRAY && targetType.args.size() == 1) {
                if (indexType.isSpecified() && indexType.kind != TypeKind::ANY && indexType.kind != TypeKind::INT) {
                    addError(node.line, node.column,
                             "Array index must be 'int', got '" + indexType.toString() + "'",
                             "type.indexMismatch");
                }
                if (!isAssignable(targetType.args[0], valueType)) {
                    addError(node.line, node.column,
                             "Cannot store '" + valueType.toString() + "' into '" +
                             targetType.toString() + "'",
                             "type.assignmentMismatch");
                }
            } else if (targetType.kind == TypeKind::MAP && targetType.args.size() == 2) {
                if (!isAssignable(targetType.args[0], indexType)) {
                    addError(node.line, node.column,
                             "Map key type mismatch: expected '" + targetType.args[0].toString() +
                             "', got '" + indexType.toString() + "'",
                             "type.indexMismatch");
                }
                if (!isAssignable(targetType.args[1], valueType)) {
                    addError(node.line, node.column,
                             "Map value type mismatch: expected '" + targetType.args[1].toString() +
                             "', got '" + valueType.toString() + "'",
                             "type.assignmentMismatch");
                }
            }
            return;
        }

        case NodeType::RETURN_STMT: {
            if (node.left == INVALID_NODE) {
                if (currentHasExplicitReturn &&
                    currentExpectedReturn.kind != TypeKind::ANY &&
                    currentExpectedReturn.kind != TypeKind::VOID) {
                    addError(node.line, node.column,
                             "Missing return value for expected type '" +
                             currentExpectedReturn.toString() + "'",
                             "type.returnMismatch");
                }
                return;
            }
            if (currentHasExplicitReturn && currentExpectedReturn.kind == TypeKind::VOID) {
                addError(node.line, node.column,
                         "Void function cannot return a value",
                         "type.voidReturnValue");
                return;
            }
            if (node.left != INVALID_NODE) {
                const ASTNode& retNode = ast.get(node.left);
                if (retNode.type == NodeType::UNARY_OP && retNode.unaryOp == UnaryOp::ADDR_OF &&
                    retNode.left != INVALID_NODE && ast.get(retNode.left).type == NodeType::IDENTIFIER) {
                    const std::string& targetName = ast.get(retNode.left).name;
                    if (isVarDeclaredInCurrentOrOuter(targetName)) {
                        addError(node.line, node.column,
                                 "Cannot return borrow of local variable '" + targetName +
                                 "' (would dangle after function return)",
                                 "mem.danglingBorrow");
                    }
                }
            }
            TypeExpr retType = inferExpr(ast, node.left,
                                         currentHasExplicitReturn ? &currentExpectedReturn : nullptr);
            if (node.left != INVALID_NODE) {
                const ASTNode& retNode = ast.get(node.left);
                if (retNode.type == NodeType::IDENTIFIER && retType.kind == TypeKind::PTR) {
                    markMoved(retNode.name, node.line, node.column);
                }
            }
            if (currentHasExplicitReturn) {
                if (!isAssignable(currentExpectedReturn, retType)) {
                    addError(node.line, node.column,
                             "Return type mismatch: expected '" + currentExpectedReturn.toString() +
                             "', got '" + retType.toString() + "'",
                             "type.returnMismatch");
                }
            } else if (inTypedFunction) {
                currentInferredReturns.push_back(retType);
            }
            return;
        }

        case NodeType::IF_STMT: {
            inferExpr(ast, node.left, nullptr);
            std::string narrowVar = extractNonNullNarrowVar(ast, node.left);
            if (!narrowVar.empty()) {
                TypeExpr existing = lookupVar(narrowVar);
                if (existing.nullable) {
                    pushScope();
                    TypeExpr narrowed = existing;
                    narrowed.nullable = false;
                    bindVar(narrowVar, narrowed);
                    checkNode(ast, node.right);
                    popScope();
                    if (node.extra != INVALID_NODE) checkNode(ast, node.extra);
                    return;
                }
            }
            auto mergeOwnership = [](std::vector<std::unordered_map<std::string, OwnershipState>>& dst,
                                     const std::vector<std::unordered_map<std::string, OwnershipState>>& a,
                                     const std::vector<std::unordered_map<std::string, OwnershipState>>& b) {
                for (size_t s = 0; s < dst.size() && s < a.size() && s < b.size(); ++s) {
                    for (auto& [k, st] : dst[s]) {
                        auto ia = a[s].find(k);
                        auto ib = b[s].find(k);
                        if (ia == a[s].end() || ib == b[s].end()) continue;
                        if (ia->second == OwnershipState::MOVED && ib->second == OwnershipState::MOVED) {
                            st = OwnershipState::MOVED;
                        } else if (ia->second == OwnershipState::LIVE && ib->second == OwnershipState::LIVE) {
                            st = OwnershipState::LIVE;
                        } else {
                            st = OwnershipState::MAYBE_MOVED;
                        }
                    }
                }
            };
            auto preIf = ownershipScopes;
            checkNode(ast, node.right);
            auto thenState = ownershipScopes;
            ownershipScopes = preIf;
            if (node.extra != INVALID_NODE) {
                checkNode(ast, node.extra);
            }
            auto elseState = ownershipScopes;
            ownershipScopes = preIf;
            mergeOwnership(ownershipScopes, thenState, elseState);
            return;
        }

        case NodeType::WHILE_STMT:
            inferExpr(ast, node.left, nullptr);
            loopScopeStack.push_back(ownershipScopes.size());
            checkNode(ast, node.right);
            loopScopeStack.pop_back();
            return;

        case NodeType::FOR_STMT: {
            TypeExpr iterableType = inferExpr(ast, node.left, nullptr);
            pushScope();
            TypeExpr elemType = makeType(TypeKind::ANY);
            if (iterableType.kind == TypeKind::ARRAY && iterableType.args.size() == 1) {
                elemType = iterableType.args[0];
            } else if (iterableType.kind == TypeKind::STRING) {
                elemType = makeType(TypeKind::STRING);
            }
            bindVar(node.name, elemType);
            loopScopeStack.push_back(ownershipScopes.size());
            checkNode(ast, node.right);
            loopScopeStack.pop_back();
            popScope();
            return;
        }

        case NodeType::TRY_STMT:
            checkNode(ast, node.left);
            pushScope();
            if (!node.name.empty()) bindVar(node.name, makeType(TypeKind::ANY));
            checkNode(ast, node.right);
            popScope();
            for (NodeIndex fin : node.children) {
                checkNode(ast, fin);
            }
            return;

        case NodeType::THROW_STMT:
        case NodeType::EXPR_STMT:
            inferExpr(ast, node.left, nullptr);
            return;

        default:
            return;
    }
}

TypeExpr TypeChecker::inferExpr(const AST& ast, NodeIndex idx, const TypeExpr* expectedHint) {
    if (idx == INVALID_NODE || idx >= ast.size()) return makeType(TypeKind::UNKNOWN);
    const ASTNode& node = ast.get(idx);

    switch (node.type) {
        case NodeType::LITERAL_INT: return makeType(TypeKind::INT);
        case NodeType::LITERAL_FLOAT: return makeType(TypeKind::FLOAT);
        case NodeType::LITERAL_STRING: return makeType(TypeKind::STRING);
        case NodeType::LITERAL_BOOL: return makeType(TypeKind::BOOL);
        case NodeType::LITERAL_NIL: return makeType(TypeKind::ANY);

        case NodeType::IDENTIFIER: {
            if (node.name == "nil") {
                return makeType(TypeKind::NIL);
            }
            OwnershipState ost = getOwnershipState(node.name);
            if (ost == OwnershipState::MOVED) {
                addError(node.line, node.column,
                         "Use of moved pointer '" + node.name + "' (ownership was transferred)",
                         "mem.useAfterMove");
            } else if (ost == OwnershipState::MAYBE_MOVED) {
                addError(node.line, node.column,
                         "Use of possibly moved pointer '" + node.name + "' (moved on at least one branch)",
                         "mem.maybeMovedUse");
            }
            TypeExpr vt = lookupVar(node.name);
            if (vt.isSpecified()) return vt;
            auto fit = functions.find(node.name);
            if (fit != functions.end() && fit->second.isTyped) {
                TypeExpr ft;
                ft.kind = TypeKind::FUNC;
                for (const auto& pt : fit->second.paramTypes) ft.args.push_back(pt);
                ft.args.push_back(fit->second.isAsync
                                       ? makeTaskType(fit->second.returnType)
                                       : fit->second.returnType);
                return ft;
            }
            return makeType(TypeKind::ANY);
        }

        case NodeType::AWAIT_EXPR: {
            TypeExpr inner = inferExpr(ast, node.left, nullptr);
            if (inner.kind == TypeKind::TASK && inner.args.size() == 1) {
                return inner.args[0];
            }
            if (inTypedFunction && inner.isSpecified() && inner.kind != TypeKind::ANY) {
                addError(node.line, node.column,
                         "Cannot await non-task value of type '" + inner.toString() + "'",
                         "type.awaitNonTask");
            }
            return makeType(TypeKind::ANY);
        }

        case NodeType::UNARY_OP: {
            if (node.unaryOp == UnaryOp::ADDR_OF) {
                TypeExpr target = inferExpr(ast, node.left, nullptr);
                TypeExpr refType;
                refType.kind = TypeKind::REF;
                if ((target.kind == TypeKind::PTR || target.kind == TypeKind::REF) && target.args.size() == 1) {
                    refType.args.push_back(target.args[0]);
                } else {
                    refType.args.push_back(target);
                }
                return refType;
            }
            if (node.unaryOp == UnaryOp::DEREF) {
                TypeExpr op = inferExpr(ast, node.left, nullptr);
                if ((op.kind == TypeKind::PTR || op.kind == TypeKind::REF) && op.args.size() == 1) {
                    return op.args[0];
                }
                if (op.isSpecified() && op.kind != TypeKind::ANY) {
                    addError(node.line, node.column,
                             "Cannot dereference non-pointer type '" + op.toString() + "'",
                             "mem.invalidDeref");
                }
                return makeType(TypeKind::ANY);
            }
            TypeExpr op = inferExpr(ast, node.left, nullptr);
            if (node.unaryOp == UnaryOp::NOT) return makeType(TypeKind::BOOL);
            if (node.unaryOp == UnaryOp::BIT_NOT) {
                if (op.isSpecified() && op.kind != TypeKind::ANY && op.kind != TypeKind::INT) {
                    addError(node.line, node.column,
                             "Bitwise '~' requires 'int', got '" + op.toString() + "'",
                             "type.unaryOpMismatch");
                }
                return makeType(TypeKind::INT);
            }
            if (op.isSpecified() && op.kind != TypeKind::ANY && !isNumeric(op.kind)) {
                addError(node.line, node.column,
                         "Unary '-' requires numeric operand, got '" + op.toString() + "'",
                         "type.unaryOpMismatch");
            }
            return op;
        }

        case NodeType::BINARY_OP: {
            TypeExpr lhs = inferExpr(ast, node.left, nullptr);
            TypeExpr rhs = inferExpr(ast, node.right, nullptr);
            switch (node.binaryOp) {
                case BinaryOp::AND:
                case BinaryOp::OR:
                case BinaryOp::EQ:
                case BinaryOp::NEQ:
                case BinaryOp::LT:
                case BinaryOp::LTE:
                case BinaryOp::GT:
                case BinaryOp::GTE:
                    return makeType(TypeKind::BOOL);
                case BinaryOp::BIT_AND:
                case BinaryOp::BIT_OR:
                case BinaryOp::BIT_XOR:
                case BinaryOp::SHL:
                case BinaryOp::SHR:
                    if (lhs.kind != TypeKind::ANY && rhs.kind != TypeKind::ANY &&
                        (lhs.kind != TypeKind::INT || rhs.kind != TypeKind::INT)) {
                        addError(node.line, node.column,
                                 "Bitwise operator requires 'int' operands, got '" +
                                 lhs.toString() + "' and '" + rhs.toString() + "'",
                                 "type.binaryOpMismatch");
                    }
                    return makeType(TypeKind::INT);
                case BinaryOp::ADD:
                    if (lhs.kind == TypeKind::ANY || rhs.kind == TypeKind::ANY) return makeType(TypeKind::ANY);
                    if (lhs.kind == TypeKind::STRING && rhs.kind == TypeKind::STRING) return makeType(TypeKind::STRING);
                    if (lhs.kind == TypeKind::PTR || lhs.kind == TypeKind::REF ||
                        rhs.kind == TypeKind::PTR || rhs.kind == TypeKind::REF) {
                        addError(node.line, node.column,
                                 "Invalid pointer arithmetic '+' on '" + lhs.toString() +
                                 "' and '" + rhs.toString() + "' (owned pointers are single-cell; use baremetal offsets for raw byte arithmetic)",
                                 "mem.invalidPtrArith");
                        return makeType(TypeKind::ANY);
                    }
                    if (isIntKind(lhs.kind) && isIntKind(rhs.kind)) return makeType(lhs.kind == rhs.kind ? lhs.kind : TypeKind::INT);
                    if (isNumeric(lhs.kind) && isNumeric(rhs.kind)) return makeType((lhs.kind == TypeKind::F32 && rhs.kind == TypeKind::F32) ? TypeKind::F32 : TypeKind::FLOAT);
                    if (inTypedFunction) {
                        addError(node.line, node.column,
                                 "Operator '+' cannot be applied to '" + lhs.toString() +
                                 "' and '" + rhs.toString() + "'",
                                 "type.binaryOpMismatch");
                    }
                    return makeType(TypeKind::ANY);
                case BinaryOp::SUB:
                case BinaryOp::MUL:
                case BinaryOp::DIV:
                case BinaryOp::MOD:
                    if (lhs.kind == TypeKind::ANY || rhs.kind == TypeKind::ANY) return makeType(TypeKind::ANY);
                    if (lhs.kind == TypeKind::PTR || lhs.kind == TypeKind::REF ||
                        rhs.kind == TypeKind::PTR || rhs.kind == TypeKind::REF) {
                        addError(node.line, node.column,
                                 "Invalid pointer arithmetic on '" + lhs.toString() +
                                 "' and '" + rhs.toString() + "' (owned pointers are single-cell; use baremetal offsets for raw byte arithmetic)",
                                 "mem.invalidPtrArith");
                        return makeType(TypeKind::ANY);
                    }
                    if (isIntKind(lhs.kind) && isIntKind(rhs.kind)) return makeType(lhs.kind == rhs.kind ? lhs.kind : TypeKind::INT);
                    if (isNumeric(lhs.kind) && isNumeric(rhs.kind)) return makeType((lhs.kind == TypeKind::F32 && rhs.kind == TypeKind::F32) ? TypeKind::F32 : TypeKind::FLOAT);
                    if (inTypedFunction) {
                        addError(node.line, node.column,
                                 "Arithmetic operator requires numeric operands, got '" +
                                 lhs.toString() + "' and '" + rhs.toString() + "'",
                                 "type.binaryOpMismatch");
                    }
                    return makeType(TypeKind::ANY);
            }
            return makeType(TypeKind::ANY);
        }

        case NodeType::ARRAY_LITERAL: {
            if (expectedHint && expectedHint->kind == TypeKind::TUPLE) {
                if (node.children.size() != expectedHint->args.size()) {
                    addError(node.line, node.column,
                             "Tuple literal arity mismatch: expected " +
                             nevaarize::formatDecimal(static_cast<int64_t>(expectedHint->args.size())) +
                             ", got " +
                             nevaarize::formatDecimal(static_cast<int64_t>(node.children.size())),
                             "type.arityMismatch");
                    return *expectedHint;
                }
                for (size_t i = 0; i < node.children.size(); ++i) {
                    TypeExpr et = inferExpr(ast, node.children[i], &expectedHint->args[i]);
                    if (!isAssignable(expectedHint->args[i], et)) {
                        addError(node.line, node.column,
                                 "Tuple element " + nevaarize::formatDecimal(static_cast<int64_t>(i + 1)) +
                                 " mismatch: expected '" + expectedHint->args[i].toString() +
                                 "', got '" + et.toString() + "'",
                                 "type.collectionElementMismatch");
                    }
                }
                return *expectedHint;
            }
            if (node.children.empty()) {
                if (expectedHint && expectedHint->kind == TypeKind::ARRAY) {
                    return *expectedHint;
                }
                if (expectedHint && expectedHint->isSpecified() && expectedHint->kind != TypeKind::ANY) {
                    addError(node.line, node.column,
                             "Empty array literal cannot be assigned to '" + expectedHint->toString() + "'",
                             "type.assignmentMismatch");
                }
                return makeArrayType(makeType(TypeKind::UNKNOWN));
            }
            TypeExpr elemHint;
            const TypeExpr* elemHintPtr = nullptr;
            if (expectedHint && expectedHint->kind == TypeKind::ARRAY && expectedHint->args.size() == 1) {
                elemHint = expectedHint->args[0];
                elemHintPtr = &elemHint;
            }
            TypeExpr firstElem = (ast.get(node.children[0]).type == NodeType::SPREAD)
                ? makeType(TypeKind::ANY)
                : inferExpr(ast, node.children[0], elemHintPtr);
            if (ast.get(node.children[0]).type == NodeType::SPREAD) {
                inferExpr(ast, ast.get(node.children[0]).left, nullptr);
            }
            for (size_t i = 1; i < node.children.size(); ++i) {
                if (ast.get(node.children[i]).type == NodeType::SPREAD) {
                    inferExpr(ast, ast.get(node.children[i]).left, nullptr);
                    continue;
                }
                TypeExpr elem = inferExpr(ast, node.children[i], elemHintPtr);
                if (elemHintPtr && !isAssignable(*elemHintPtr, elem)) {
                    addError(node.line, node.column,
                             "Array element type mismatch: expected '" + elemHintPtr->toString() +
                             "', got '" + elem.toString() + "'",
                             "type.collectionElementMismatch");
                } else if (!elemHintPtr && !isAssignable(firstElem, elem)) {
                    firstElem = makeType(TypeKind::ANY);
                }
            }
            return makeArrayType(elemHintPtr ? *elemHintPtr : firstElem);
        }

        case NodeType::MAP_LITERAL: {
            if (node.children.empty()) {
                if (expectedHint && expectedHint->kind == TypeKind::MAP) {
                    return *expectedHint;
                }
                if (expectedHint && expectedHint->isSpecified() && expectedHint->kind != TypeKind::ANY) {
                    addError(node.line, node.column,
                             "Empty map literal cannot be assigned to '" + expectedHint->toString() + "'",
                             "type.assignmentMismatch");
                }
                return makeMapType(makeType(TypeKind::UNKNOWN), makeType(TypeKind::UNKNOWN));
            }
            TypeExpr kHint, vHint;
            const TypeExpr* kPtr = nullptr;
            const TypeExpr* vPtr = nullptr;
            if (expectedHint && expectedHint->kind == TypeKind::MAP && expectedHint->args.size() == 2) {
                kHint = expectedHint->args[0];
                vHint = expectedHint->args[1];
                kPtr = &kHint;
                vPtr = &vHint;
            }
            TypeExpr firstKey = (ast.get(node.children[0]).type == NodeType::SPREAD)
                ? makeType(TypeKind::ANY)
                : inferExpr(ast, node.children[0], kPtr);
            TypeExpr firstVal = (ast.get(node.children[0]).type != NodeType::SPREAD && node.children.size() > 1)
                ? inferExpr(ast, node.children[1], vPtr)
                : makeType(TypeKind::ANY);
            for (size_t i = 0; i + 1 < node.children.size(); i += 2) {
                if (ast.get(node.children[i]).type == NodeType::SPREAD) {
                    inferExpr(ast, ast.get(node.children[i]).left, nullptr);
                    continue;
                }
                TypeExpr k = (i == 0) ? firstKey : inferExpr(ast, node.children[i], kPtr);
                TypeExpr v = (i == 0) ? firstVal : inferExpr(ast, node.children[i + 1], vPtr);
                if (kPtr && !isAssignable(*kPtr, k)) {
                    addError(node.line, node.column,
                             "Map key type mismatch: expected '" + kPtr->toString() + "', got '" + k.toString() + "'",
                             "type.collectionElementMismatch");
                }
                if (vPtr && !isAssignable(*vPtr, v)) {
                    addError(node.line, node.column,
                             "Map value type mismatch: expected '" + vPtr->toString() + "', got '" + v.toString() + "'",
                             "type.collectionElementMismatch");
                }
            }
            return makeMapType(kPtr ? *kPtr : firstKey, vPtr ? *vPtr : firstVal);
        }

        case NodeType::SLICE_ACCESS: {
            TypeExpr target = inferExpr(ast, node.left, nullptr);
            if (node.right != INVALID_NODE) inferExpr(ast, node.right, nullptr);
            if (node.extra != INVALID_NODE) inferExpr(ast, node.extra, nullptr);
            return target;
        }

        case NodeType::TERNARY: {
            inferExpr(ast, node.left, nullptr);
            TypeExpr t = inferExpr(ast, node.right, expectedHint);
            TypeExpr e = inferExpr(ast, node.extra, expectedHint);
            return isAssignable(t, e) ? t : makeType(TypeKind::ANY);
        }

        case NodeType::SPREAD:
            return inferExpr(ast, node.left, nullptr);

        case NodeType::INDEX_ACCESS: {
            TypeExpr target = inferExpr(ast, node.left, nullptr);
            TypeExpr index = inferExpr(ast, node.right, nullptr);
            if ((target.kind == TypeKind::PTR || target.kind == TypeKind::REF) && target.args.size() == 1) {
                if (index.isSpecified() && index.kind != TypeKind::ANY && !isIntKind(index.kind)) {
                    addError(node.line, node.column,
                             "Pointer index must be integer, got '" + index.toString() + "'",
                             "type.indexMismatch");
                }
                return target.args[0];
            }
            if (target.kind == TypeKind::ARRAY && target.args.size() == 1) {
                if (index.isSpecified() && index.kind != TypeKind::ANY && index.kind != TypeKind::INT) {
                    addError(node.line, node.column,
                             "Array index must be 'int', got '" + index.toString() + "'",
                             "type.indexMismatch");
                }
                return target.args[0];
            }
            if (target.kind == TypeKind::MAP && target.args.size() == 2) {
                if (!isAssignable(target.args[0], index)) {
                    addError(node.line, node.column,
                             "Map key type mismatch: expected '" + target.args[0].toString() +
                             "', got '" + index.toString() + "'",
                             "type.indexMismatch");
                }
                return target.args[1];
            }
            if (target.kind == TypeKind::STRING) {
                return makeType(TypeKind::STRING);
            }
            return makeType(TypeKind::ANY);
        }

        case NodeType::MEMBER_ACCESS: {
            if (node.left != INVALID_NODE && node.left < ast.size() &&
                ast.get(node.left).type == NodeType::IDENTIFIER) {
                const std::string& rname = ast.get(node.left).name;
                auto eit = enums.find(rname);
                if (eit != enums.end()) {
                    auto vit = eit->second.variants.find(node.name);
                    if (vit == eit->second.variants.end()) {
                        addError(node.line, node.column,
                                 "Enum '" + rname + "' has no variant '" + node.name + "'",
                                 "type.unknownVariant");
                    }
                    TypeExpr et;
                    et.kind = TypeKind::ENUM;
                    et.name = rname;
                    return et;
                }
            }
            TypeExpr obj = inferExpr(ast, node.left, nullptr);
            if ((obj.kind == TypeKind::PTR || obj.kind == TypeKind::REF) && obj.args.size() == 1) {
                obj = obj.args[0];
            }
            if (obj.kind == TypeKind::STRUCT) {
                auto sit = structs.find(obj.name);
                if (sit != structs.end() && sit->second.isTyped) {
                    auto fit = sit->second.fieldTypes.find(node.name);
                    if (fit == sit->second.fieldTypes.end()) {
                        addError(node.line, node.column,
                                 "Struct '" + obj.name + "' has no field '" + node.name + "'",
                                 "type.unknownField");
                        return makeType(TypeKind::ANY);
                    }
                    return fit->second;
                }
            }
            return makeType(TypeKind::ANY);
        }

        case NodeType::CALL: {
            if (node.left == INVALID_NODE || node.left >= ast.size()) return makeType(TypeKind::ANY);
            const ASTNode& callee = ast.get(node.left);
            if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE && callee.left < ast.size()) {
                const ASTNode& recv = ast.get(callee.left);
                if (recv.type == NodeType::IDENTIFIER) {
                    auto eit = enums.find(recv.name);
                    if (eit != enums.end()) {
                        auto vit = eit->second.variants.find(callee.name);
                        if (vit == eit->second.variants.end()) {
                            addError(node.line, node.column,
                                     "Enum '" + recv.name + "' has no variant '" + callee.name + "'",
                                     "type.unknownVariant");
                        } else {
                            const EnumVariantSig& vsig = vit->second;
                            if (node.children.size() != vsig.fieldTypes.size()) {
                                addError(node.line, node.column,
                                         "Enum variant '" + recv.name + "." + callee.name + "' expects " +
                                         nevaarize::formatDecimal(static_cast<int64_t>(vsig.fieldTypes.size())) +
                                         " argument(s), got " +
                                         nevaarize::formatDecimal(static_cast<int64_t>(node.children.size())),
                                         "type.arityMismatch");
                            } else {
                                for (size_t i = 0; i < node.children.size(); ++i) {
                                    TypeExpr at = inferExpr(ast, node.children[i], &vsig.fieldTypes[i]);
                                    if (!isAssignable(vsig.fieldTypes[i], at)) {
                                        addError(node.line, node.column,
                                                 "Enum variant '" + recv.name + "." + callee.name + "' field '" +
                                                 vsig.fieldNames[i] + "' expects '" + vsig.fieldTypes[i].toString() +
                                                 "', got '" + at.toString() + "'",
                                                 "type.argMismatch");
                                    }
                                }
                            }
                        }
                        TypeExpr et;
                        et.kind = TypeKind::ENUM;
                        et.name = recv.name;
                        return et;
                    }
                }
                TypeExpr recvType = inferExpr(ast, callee.left, nullptr);
                if (recvType.kind == TypeKind::RESULT && recvType.args.size() == 2) {
                    if (callee.name == "isOk") return makeType(TypeKind::BOOL);
                    if (callee.name == "value") return recvType.args[0];
                    if (callee.name == "error") return recvType.args[1];
                }
            }
            if (callee.type == NodeType::IDENTIFIER) {
                // G006 result<T, E> constructors
                if (callee.name == "ok") {
                    TypeExpr okVal = node.children.empty()
                                         ? makeType(TypeKind::ANY)
                                         : inferExpr(ast, node.children[0],
                                                     (expectedHint && expectedHint->kind == TypeKind::RESULT && expectedHint->args.size() == 2)
                                                         ? &expectedHint->args[0]
                                                         : nullptr);
                    TypeExpr rt;
                    rt.kind = TypeKind::RESULT;
                    rt.args.push_back(okVal);
                    rt.args.push_back((expectedHint && expectedHint->kind == TypeKind::RESULT && expectedHint->args.size() == 2)
                                          ? expectedHint->args[1]
                                          : makeType(TypeKind::ANY));
                    return rt;
                }
                if (callee.name == "err") {
                    TypeExpr errVal = node.children.empty()
                                          ? makeType(TypeKind::ANY)
                                          : inferExpr(ast, node.children[0],
                                                      (expectedHint && expectedHint->kind == TypeKind::RESULT && expectedHint->args.size() == 2)
                                                          ? &expectedHint->args[1]
                                                          : nullptr);
                    TypeExpr rt;
                    rt.kind = TypeKind::RESULT;
                    rt.args.push_back((expectedHint && expectedHint->kind == TypeKind::RESULT && expectedHint->args.size() == 2)
                                          ? expectedHint->args[0]
                                          : makeType(TypeKind::ANY));
                    rt.args.push_back(errVal);
                    return rt;
                }
                // Built-ins
                if (callee.name == "int") return makeType(TypeKind::INT);
                if (callee.name == "float") return makeType(TypeKind::FLOAT);
                if (callee.name == "str") return makeType(TypeKind::STRING);
                if (callee.name == "len") return makeType(TypeKind::INT);
                if (callee.name == "type") return makeType(TypeKind::INT);
                if (callee.name == "Range") return makeArrayType(makeType(TypeKind::INT));
                if (callee.name == "print" || callee.name == "write") {
                    for (NodeIndex arg : node.children) inferExpr(ast, arg, nullptr);
                    return makeType(TypeKind::ANY);
                }

                // Struct constructor
                auto sit = structs.find(callee.name);
                if (sit != structs.end()) {
                    const StructSig& sig = sit->second;
                    if (sig.isTyped) {
                        if (node.children.size() != sig.fieldNames.size()) {
                            addError(node.line, node.column,
                                     "Struct '" + sig.name + "' expects " +
                                     nevaarize::formatDecimal(static_cast<int64_t>(sig.fieldNames.size())) +
                                     " argument(s), got " +
                                     nevaarize::formatDecimal(static_cast<int64_t>(node.children.size())),
                                     "type.arityMismatch");
                        } else {
                            for (size_t i = 0; i < node.children.size(); ++i) {
                                TypeExpr ftype = sig.fieldTypes.at(sig.fieldNames[i]);
                                TypeExpr atype = inferExpr(ast, node.children[i], &ftype);
                                if (!isAssignable(ftype, atype)) {
                                    addError(node.line, node.column,
                                             "Field '" + sig.name + "." + sig.fieldNames[i] +
                                             "' expects '" + ftype.toString() + "', got '" +
                                             atype.toString() + "'",
                                             "type.argMismatch");
                                }
                            }
                        }
                    }
                    TypeExpr st;
                    st.kind = TypeKind::STRUCT;
                    st.name = sig.name;
                    return st;
                }

                // User function call
                auto fit = functions.find(callee.name);
                if (fit != functions.end()) {
                    const FuncSig& sig = fit->second;
                    if (sig.isTyped) {
                        if (node.children.size() != sig.paramTypes.size()) {
                            addError(node.line, node.column,
                                     "Function '" + sig.name + "' expects " +
                                     nevaarize::formatDecimal(static_cast<int64_t>(sig.paramTypes.size())) +
                                     " argument(s), got " +
                                     nevaarize::formatDecimal(static_cast<int64_t>(node.children.size())),
                                     "type.arityMismatch");
                        } else {
                            for (size_t i = 0; i < node.children.size(); ++i) {
                                TypeExpr atype = inferExpr(ast, node.children[i], &sig.paramTypes[i]);
                                if (!isAssignable(sig.paramTypes[i], atype)) {
                                    addError(node.line, node.column,
                                             "Argument " + nevaarize::formatDecimal(static_cast<int64_t>(i + 1)) +
                                             " to '" + sig.name + "' expects '" +
                                             sig.paramTypes[i].toString() + "', got '" +
                                             atype.toString() + "'",
                                             "type.argMismatch");
                                }
                                if (sig.paramTypes[i].kind == TypeKind::PTR && atype.kind == TypeKind::PTR) {
                                    const ASTNode& argNode = ast.get(node.children[i]);
                                    if (argNode.type == NodeType::IDENTIFIER) {
                                        markMoved(argNode.name, argNode.line, argNode.column);
                                    }
                                }
                            }
                        }
                        if (sig.isAsync) {
                            return makeTaskType(sig.returnType.isSpecified() ? sig.returnType : makeType(TypeKind::ANY));
                        }
                        return sig.returnType.isSpecified() ? sig.returnType : makeType(TypeKind::ANY);
                    }
                }
            }

            // Function-typed variable or general expression call
            TypeExpr calleeType = inferExpr(ast, node.left, nullptr);
            if (calleeType.kind == TypeKind::FUNC && !calleeType.args.empty()) {
                size_t paramCount = calleeType.args.size() - 1;
                if (node.children.size() != paramCount) {
                    addError(node.line, node.column,
                             "Function value expects " +
                             nevaarize::formatDecimal(static_cast<int64_t>(paramCount)) +
                             " argument(s), got " +
                             nevaarize::formatDecimal(static_cast<int64_t>(node.children.size())),
                             "type.arityMismatch");
                } else {
                    for (size_t i = 0; i < paramCount; ++i) {
                        TypeExpr atype = inferExpr(ast, node.children[i], &calleeType.args[i]);
                        if (!isAssignable(calleeType.args[i], atype)) {
                            addError(node.line, node.column,
                                     "Argument " + nevaarize::formatDecimal(static_cast<int64_t>(i + 1)) +
                                     " expects '" + calleeType.args[i].toString() + "', got '" +
                                     atype.toString() + "'",
                                     "type.argMismatch");
                        }
                    }
                }
                return calleeType.args.back();
            }

            for (NodeIndex arg : node.children) {
                inferExpr(ast, arg, nullptr);
            }
            return makeType(TypeKind::ANY);
        }

        default:
            return makeType(TypeKind::ANY);
    }
}

} // namespace nevaarize
