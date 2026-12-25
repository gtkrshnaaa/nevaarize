/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Evaluator.hpp - Native C++26 Reference AST Evaluator Oracle
 *
 * Deterministic AST interpreter used as a differential verification oracle
 * alongside IR generation/optimization passes.
 */

#ifndef NEVAARIZE_EVALUATOR_HPP
#define NEVAARIZE_EVALUATOR_HPP

#include "ast.hpp"
#include "runtime.hpp"
#include "value.hpp"
#include "runtime_policy.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace nevaarize {

struct BreakSignal {};
struct ContinueSignal {};

struct ThrownValueSignal {
    Value value;
    std::string trace;
    explicit ThrownValueSignal(Value v, std::string stackTrace = {})
        : value(std::move(v)), trace(std::move(stackTrace)) {}
};

class Evaluator {
public:
    using DebugHook = std::function<void(const std::string&, const std::string&,
                                         int32_t, int32_t, const std::shared_ptr<Environment>&)>;

    struct DebugFrame {
        std::string function;
        std::string file;
        int32_t line = 0;
        int32_t column = 0;
    };

    Evaluator();

    void setSourcePath(const std::string& path) { sourcePath = path; }
    void setDebugHook(DebugHook hook) { debugHook = std::move(hook); }
    std::vector<DebugFrame> stackSnapshot() const;
    void execute(const AST& ast);
    Value evaluateExpression(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env);
    void executeStatement(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env);

    static std::string formatValue(const Value& val);

private:
    RuntimeContext context;
    int64_t callDepth = 0;
    int64_t maxCallDepth = 16384;
    uintptr_t stackGuardLow = 0;
    std::unordered_map<std::string, std::string> stdlibAliases;
    std::unordered_map<std::string, std::shared_ptr<AST>> importedASTs;
    std::vector<std::unordered_set<std::string>> activeGlobalReads;

    struct EvalFrame {
        std::string function;
        std::string file;
        int32_t line = 0;
        int32_t column = 0;
    };
    std::string sourcePath;
    std::unordered_map<const AST*, std::string> astFiles;
    std::vector<EvalFrame> frames;
    DebugHook debugHook;
    void updateLocation(const AST& ast, const ASTNode& node);
    std::string formatTrace() const;

    Value invokeFunction(const FunctionDef& fn, const std::vector<Value>& args);
    Value evalBinary(BinaryOp op, const Value& lhs, const Value& rhs);
    Value evalUnary(UnaryOp op, const Value& operand);
    Value evalCall(const AST& ast, const ASTNode& node, const std::shared_ptr<Environment>& env);
    Value evalMemberCall(const AST& ast, const ASTNode& node, const ASTNode& callee,
                         const std::shared_ptr<Environment>& env, bool& handled);
    Value evalStdlibCall(const AST& ast, const ASTNode& node, const std::string& moduleName,
                         const std::string& method, const std::shared_ptr<Environment>& env);
    Value evalCoreMemberCall(const std::string& memberName, const Value& target,
                             const std::vector<Value>& args);
    Value convertBuiltin(const std::string& name, const Value& value);
    std::vector<Value> evaluateArgs(const AST& ast, const ASTNode& node,
                                    const std::shared_ptr<Environment>& env);
    void assignMember(const AST& ast, const ASTNode& node, const Value& rhs,
                      const std::shared_ptr<Environment>& env);
    void assignIndex(const AST& ast, const ASTNode& node, const Value& rhs,
                     const std::shared_ptr<Environment>& env);
    void ensureMap(const Value& v, const char* opName);
    void ensureArray(const Value& v, const char* opName);
};

} // namespace nevaarize

#endif // NEVAARIZE_EVALUATOR_HPP
