/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * type_checker.hpp - Nevaarize Optional Static Type Checker (G005)
 *
 * Performs deterministic compile-time checking on AST nodes carrying G005
 * type annotations while leaving untyped dynamic programs untouched.
 */

#ifndef NEVAARIZE_TYPE_CHECKER_HPP
#define NEVAARIZE_TYPE_CHECKER_HPP

#include "ast.hpp"
#include "type_annotation.hpp"
#include <string>
#include <unordered_map>
#include <vector>

namespace nevaarize {

struct TypeDiagnostic {
    int32_t line = 0;
    int32_t column = 0;
    std::string message;
    std::string ruleId;
};

struct TypeCheckResult {
    bool hasTypedConstructs = false;
    std::vector<TypeDiagnostic> diagnostics;

    bool ok() const { return diagnostics.empty(); }
};

class TypeChecker {
public:
    TypeCheckResult check(const AST& ast);

    static bool astHasTypeAnnotations(const AST& ast);

private:
    struct FuncSig {
        std::string name;
        bool isAsync = false;
        bool isTyped = false;
        std::vector<TypeExpr> paramTypes;
        TypeExpr returnType; // UNKNOWN means unannotated / inferred
    };

    struct StructSig {
        std::string name;
        bool isTyped = false;
        std::vector<std::string> fieldNames;
        std::unordered_map<std::string, TypeExpr> fieldTypes;
    };

    struct EnumVariantSig {
        std::string name;
        std::vector<std::string> fieldNames;
        std::vector<TypeExpr> fieldTypes;
    };

    struct EnumSig {
        std::string name;
        std::unordered_map<std::string, EnumVariantSig> variants;
    };

    enum class OwnershipState : uint8_t {
        LIVE,
        MOVED,
        MAYBE_MOVED
    };

    std::unordered_map<std::string, FuncSig> functions;
    std::unordered_map<std::string, StructSig> structs;
    std::unordered_map<std::string, EnumSig> enums;
    std::vector<std::unordered_map<std::string, TypeExpr>> scopes;
    std::vector<std::unordered_map<std::string, OwnershipState>> ownershipScopes;
    std::vector<TypeDiagnostic> diagnostics;

    bool inTypedFunction = false;
    TypeExpr currentExpectedReturn;
    bool currentHasExplicitReturn = false;
    std::vector<TypeExpr> currentInferredReturns;
    std::vector<size_t> loopScopeStack;

    void addError(int32_t line, int32_t column, const std::string& message, const std::string& ruleId);
    void pushScope();
    void popScope();
    void bindVar(const std::string& name, const TypeExpr& type);
    TypeExpr lookupVar(const std::string& name) const;
    bool isVarDeclaredInCurrentOrOuter(const std::string& name) const;
    void markMoved(const std::string& name, int32_t line = 0, int32_t column = 0);
    void markLive(const std::string& name);
    OwnershipState getOwnershipState(const std::string& name) const;
    bool isMoved(const std::string& name) const;

    bool validateTypeExpr(const TypeExpr& type, int32_t line, int32_t column);
    bool isAssignable(const TypeExpr& target, const TypeExpr& source) const;

    void collectDeclarations(const AST& ast, NodeIndex root);
    void checkNode(const AST& ast, NodeIndex idx);
    void checkFunction(const AST& ast, const ASTNode& node);
    void checkBlock(const AST& ast, NodeIndex blockIdx);
    void checkLiteralRange(const AST& ast, NodeIndex exprIdx, const TypeExpr& target);
    std::string extractNonNullNarrowVar(const AST& ast, NodeIndex condIdx) const;
    TypeExpr inferExpr(const AST& ast, NodeIndex idx, const TypeExpr* expectedHint = nullptr);
};

} // namespace nevaarize

#endif // NEVAARIZE_TYPE_CHECKER_HPP
