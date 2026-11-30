/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Evaluator.hpp - Native C++23 Reference AST Evaluator Oracle
 *
 * Deterministic AST interpreter used as a differential verification oracle
 * alongside IR generation/optimization passes.
 */

#ifndef NEVAARIZE_EVALUATOR_HPP
#define NEVAARIZE_EVALUATOR_HPP

#include "ast.hpp"
#include "runtime.hpp"
#include "value.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nevaarize {

struct BreakSignal {};
struct ContinueSignal {};

struct ThrownValueSignal {
    Value value;
    explicit ThrownValueSignal(Value v) : value(std::move(v)) {}
};

class Evaluator {
public:
    Evaluator();

    void execute(const AST& ast);
    Value evaluateExpression(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env);
    void executeStatement(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env);

    static std::string formatValue(const Value& val);

private:
    RuntimeContext context;
    int64_t callDepth = 0;
    static constexpr int64_t MAX_CALL_DEPTH = 16384;

    Value invokeFunction(const FunctionDef& fn, const std::vector<Value>& args);
    Value evalBinary(BinaryOp op, const Value& lhs, const Value& rhs);
    Value evalUnary(UnaryOp op, const Value& operand);
    Value evalCall(const AST& ast, const ASTNode& node, const std::shared_ptr<Environment>& env);
    Value evalMemberCall(const AST& ast, const ASTNode& node, const ASTNode& callee,
                         const std::shared_ptr<Environment>& env, bool& handled);
    void assignMember(const AST& ast, const ASTNode& node, const Value& rhs,
                      const std::shared_ptr<Environment>& env);
    void assignIndex(const AST& ast, const ASTNode& node, const Value& rhs,
                     const std::shared_ptr<Environment>& env);
    void ensureMap(const Value& v, const char* opName);
    void ensureArray(const Value& v, const char* opName);
};

} // namespace nevaarize

#endif // NEVAARIZE_EVALUATOR_HPP
