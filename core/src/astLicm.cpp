/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * astLicm.cpp - Safe, production-grade Loop-Invariant Code Motion (LICM).
 *
 * Hoists strictly pure, non-throwing loop-invariant subexpressions (including
 * pure single-return function calls such as `dot(a, b)`) into a condition-guarded
 * preheader temp (`if (cond) { nvaLicm0 = expr; while (cond) { ... } }`).
 * Zero-iteration loops never speculatively evaluate hoisted expressions.
 */

#include "astOptimizer.hpp"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nevaarize {

namespace {

struct PureFnInfo {
    size_t arity = 0;
};

void collectUsedNames(const AST& ast, NodeIndex idx, std::unordered_set<std::string>& out) {
    if (idx == INVALID_NODE || idx >= ast.size()) return;
    const ASTNode& n = ast.get(idx);
    if (!n.name.empty()) out.insert(n.name);
    for (const std::string& p : n.paramNames) out.insert(p);
    collectUsedNames(ast, n.left, out);
    collectUsedNames(ast, n.right, out);
    collectUsedNames(ast, n.extra, out);
    for (NodeIndex ch : n.children) collectUsedNames(ast, ch, out);
}

bool isPureExprOverParams(const AST& ast, NodeIndex idx,
                          const std::unordered_set<std::string>& params) {
    if (idx == INVALID_NODE || idx >= ast.size()) return false;
    const ASTNode& n = ast.get(idx);
    switch (n.type) {
        case NodeType::LITERAL_INT:
        case NodeType::LITERAL_FLOAT:
        case NodeType::LITERAL_BOOL:
        case NodeType::LITERAL_STRING:
        case NodeType::LITERAL_NIL:
            return true;
        case NodeType::IDENTIFIER:
            return params.count(n.name) > 0;
        case NodeType::MEMBER_ACCESS:
            return n.left != INVALID_NODE && isPureExprOverParams(ast, n.left, params);
        case NodeType::UNARY_OP:
            return n.left != INVALID_NODE && isPureExprOverParams(ast, n.left, params);
        case NodeType::BINARY_OP:
            if (n.binaryOp == BinaryOp::DIV || n.binaryOp == BinaryOp::MOD) return false;
            return isPureExprOverParams(ast, n.left, params) &&
                   isPureExprOverParams(ast, n.right, params);
        default:
            return false;
    }
}

std::unordered_map<std::string, PureFnInfo> collectPureFunctions(const AST& ast) {
    std::unordered_map<std::string, PureFnInfo> out;
    if (ast.root() == INVALID_NODE || ast.root() >= ast.size()) return out;
    const ASTNode& root = ast.get(ast.root());
    for (NodeIndex child : root.children) {
        if (child == INVALID_NODE || child >= ast.size()) continue;
        const ASTNode& fn = ast.get(child);
        if (fn.type != NodeType::FUNC_DECL || fn.left == INVALID_NODE) continue;
        const ASTNode& body = ast.get(fn.left);
        if (body.type != NodeType::BLOCK || body.children.size() != 1) continue;
        const ASTNode& stmt = ast.get(body.children[0]);
        if (stmt.type != NodeType::RETURN_STMT || stmt.left == INVALID_NODE) continue;
        std::unordered_set<std::string> params(fn.paramNames.begin(), fn.paramNames.end());
        if (isPureExprOverParams(ast, stmt.left, params)) {
            out[fn.name] = PureFnInfo{fn.paramNames.size()};
        }
    }
    return out;
}

bool analyzeLoopBody(const AST& ast, NodeIndex idx,
                     const std::unordered_map<std::string, PureFnInfo>& pureFns,
                     std::unordered_set<std::string>& mutatedVars) {
    if (idx == INVALID_NODE || idx >= ast.size()) return true;
    const ASTNode& n = ast.get(idx);
    switch (n.type) {
        case NodeType::TRY_STMT:
        case NodeType::CATCH_STMT:
        case NodeType::THROW_STMT:
        case NodeType::BREAK_STMT:
        case NodeType::CONTINUE_STMT:
        case NodeType::RETURN_STMT:
        case NodeType::AWAIT_EXPR:
        case NodeType::TUPLE_ASSIGN:
        case NodeType::FOR_STMT:
        case NodeType::WHILE_STMT:
        case NodeType::IF_STMT:
            return false;
        case NodeType::VAR_ASSIGN:
            mutatedVars.insert(n.name);
            return analyzeLoopBody(ast, n.left, pureFns, mutatedVars);
        case NodeType::MEMBER_ASSIGN:
        case NodeType::INDEX_ASSIGN:
        case NodeType::DEREF_ASSIGN: {
            if (n.left == INVALID_NODE || ast.get(n.left).type != NodeType::IDENTIFIER) return false;
            mutatedVars.insert(ast.get(n.left).name);
            return analyzeLoopBody(ast, n.right, pureFns, mutatedVars) &&
                   analyzeLoopBody(ast, n.extra, pureFns, mutatedVars);
        }
        case NodeType::CALL: {
            if (n.left == INVALID_NODE) return false;
            const ASTNode& callee = ast.get(n.left);
            if (callee.type != NodeType::IDENTIFIER) return false;
            auto it = pureFns.find(callee.name);
            if (it == pureFns.end() || it->second.arity != n.children.size()) return false;
            for (NodeIndex arg : n.children) {
                if (!analyzeLoopBody(ast, arg, pureFns, mutatedVars)) return false;
            }
            return true;
        }
        default:
            if (!analyzeLoopBody(ast, n.left, pureFns, mutatedVars)) return false;
            if (!analyzeLoopBody(ast, n.right, pureFns, mutatedVars)) return false;
            if (!analyzeLoopBody(ast, n.extra, pureFns, mutatedVars)) return false;
            for (NodeIndex ch : n.children) {
                if (!analyzeLoopBody(ast, ch, pureFns, mutatedVars)) return false;
            }
            return true;
    }
}

bool isInvariantExpr(const AST& ast, NodeIndex idx,
                     const std::unordered_set<std::string>& mutatedVars,
                     const std::unordered_map<std::string, PureFnInfo>& pureFns,
                     bool& hasNonLiteral) {
    if (idx == INVALID_NODE || idx >= ast.size()) return false;
    const ASTNode& n = ast.get(idx);
    switch (n.type) {
        case NodeType::LITERAL_INT:
        case NodeType::LITERAL_FLOAT:
        case NodeType::LITERAL_BOOL:
        case NodeType::LITERAL_STRING:
        case NodeType::LITERAL_NIL:
            return true;
        case NodeType::IDENTIFIER:
            if (mutatedVars.count(n.name) > 0) return false;
            hasNonLiteral = true;
            return true;
        case NodeType::MEMBER_ACCESS: {
            bool sub = false;
            if (!isInvariantExpr(ast, n.left, mutatedVars, pureFns, sub)) return false;
            hasNonLiteral = true;
            return true;
        }
        case NodeType::UNARY_OP:
            return isInvariantExpr(ast, n.left, mutatedVars, pureFns, hasNonLiteral);
        case NodeType::BINARY_OP:
            if (n.binaryOp == BinaryOp::DIV || n.binaryOp == BinaryOp::MOD) return false;
            return isInvariantExpr(ast, n.left, mutatedVars, pureFns, hasNonLiteral) &&
                   isInvariantExpr(ast, n.right, mutatedVars, pureFns, hasNonLiteral);
        case NodeType::CALL: {
            if (n.left == INVALID_NODE || ast.get(n.left).type != NodeType::IDENTIFIER) return false;
            const std::string& fnName = ast.get(n.left).name;
            auto it = pureFns.find(fnName);
            if (it == pureFns.end() || it->second.arity != n.children.size()) return false;
            for (NodeIndex arg : n.children) {
                bool sub = false;
                if (!isInvariantExpr(ast, arg, mutatedVars, pureFns, sub)) return false;
            }
            hasNonLiteral = true;
            return true;
        }
        default:
            return false;
    }
}

bool isWorthHoisting(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE || idx >= ast.size()) return false;
    NodeType t = ast.get(idx).type;
    return t == NodeType::BINARY_OP || t == NodeType::UNARY_OP ||
           t == NodeType::MEMBER_ACCESS || t == NodeType::CALL;
}

NodeIndex cloneSubtree(AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE || idx >= ast.size()) return INVALID_NODE;
    ASTNode copy = ast.get(idx);
    NodeIndex newLeft = cloneSubtree(ast, copy.left);
    NodeIndex newRight = cloneSubtree(ast, copy.right);
    NodeIndex newExtra = cloneSubtree(ast, copy.extra);
    std::vector<NodeIndex> newChildren;
    newChildren.reserve(copy.children.size());
    for (NodeIndex ch : copy.children) {
        newChildren.push_back(cloneSubtree(ast, ch));
    }
    copy.left = newLeft;
    copy.right = newRight;
    copy.extra = newExtra;
    copy.children = std::move(newChildren);
    return ast.addNode(std::move(copy));
}

struct HoistedItem {
    std::string name;
    NodeIndex expr = INVALID_NODE;
    int32_t line = 0;
    int32_t col = 0;
};

std::string freshTempName(std::unordered_set<std::string>& usedNames, size_t& counter) {
    while (true) {
        std::string cand = "nvaLicm" + std::to_string(counter++);
        if (usedNames.insert(cand).second) return cand;
    }
}

void hoistFromExpr(AST& ast, NodeIndex idx,
                   const std::unordered_set<std::string>& mutatedVars,
                   const std::unordered_map<std::string, PureFnInfo>& pureFns,
                   std::unordered_set<std::string>& usedNames,
                   size_t& tempCounter,
                   std::vector<HoistedItem>& hoisted) {
    if (idx == INVALID_NODE || idx >= ast.size()) return;
    if (isWorthHoisting(ast, idx)) {
        bool hasNonLit = false;
        if (isInvariantExpr(ast, idx, mutatedVars, pureFns, hasNonLit) && hasNonLit) {
            std::string tmpName = freshTempName(usedNames, tempCounter);
            int32_t ln = ast.get(idx).line;
            int32_t col = ast.get(idx).column;
            NodeIndex cloned = cloneSubtree(ast, idx);
            hoisted.push_back({tmpName, cloned, ln, col});

            ASTNode& slot = ast.get(idx);
            slot = ASTNode(NodeType::IDENTIFIER, ln, col);
            slot.name = tmpName;
            return;
        }
    }
    NodeType t = ast.get(idx).type;
    if (t == NodeType::BINARY_OP || t == NodeType::UNARY_OP) {
        NodeIndex l = ast.get(idx).left;
        NodeIndex r = ast.get(idx).right;
        hoistFromExpr(ast, l, mutatedVars, pureFns, usedNames, tempCounter, hoisted);
        hoistFromExpr(ast, r, mutatedVars, pureFns, usedNames, tempCounter, hoisted);
    }
}

size_t optimizeBlockStmts(AST& ast, NodeIndex blockIdx,
                          const std::unordered_map<std::string, PureFnInfo>& pureFns,
                          std::unordered_set<std::string>& usedNames,
                          size_t& tempCounter) {
    if (blockIdx == INVALID_NODE || blockIdx >= ast.size()) return 0;
    size_t hoistedCount = 0;
    size_t count = ast.get(blockIdx).children.size();
    for (size_t i = 0; i < count; ++i) {
        NodeIndex stmtIdx = ast.get(blockIdx).children[i];
        if (stmtIdx == INVALID_NODE || stmtIdx >= ast.size()) continue;
        NodeType st = ast.get(stmtIdx).type;
        if (st == NodeType::FUNC_DECL || st == NodeType::ASYNC_FUNC_DECL) {
            NodeIndex bodyIdx = ast.get(stmtIdx).left;
            hoistedCount += optimizeBlockStmts(ast, bodyIdx, pureFns, usedNames, tempCounter);
            continue;
        }
        if (st != NodeType::WHILE_STMT) continue;
        NodeIndex condIdx = ast.get(stmtIdx).left;
        NodeIndex bodyIdx = ast.get(stmtIdx).right;
        if (condIdx == INVALID_NODE || bodyIdx == INVALID_NODE) continue;
        if (ast.get(bodyIdx).type != NodeType::BLOCK) continue;

        std::unordered_set<std::string> mutated;
        if (!analyzeLoopBody(ast, condIdx, pureFns, mutated)) continue;
        if (!analyzeLoopBody(ast, bodyIdx, pureFns, mutated)) continue;

        std::vector<HoistedItem> hoisted;
        size_t bodyCount = ast.get(bodyIdx).children.size();
        for (size_t j = 0; j < bodyCount; ++j) {
            NodeIndex inner = ast.get(bodyIdx).children[j];
            if (inner == INVALID_NODE || inner >= ast.size()) continue;
            if (ast.get(inner).type == NodeType::VAR_ASSIGN && ast.get(inner).left != INVALID_NODE) {
                hoistFromExpr(ast, ast.get(inner).left, mutated, pureFns, usedNames, tempCounter, hoisted);
            }
        }
        if (hoisted.empty()) continue;

        hoistedCount += hoisted.size();
        int32_t ln = ast.get(stmtIdx).line;
        int32_t col = ast.get(stmtIdx).column;
        NodeIndex guardCond = cloneSubtree(ast, condIdx);

        ASTNode thenBlock(NodeType::BLOCK, ln, col);
        for (const HoistedItem& item : hoisted) {
            ASTNode assign(NodeType::VAR_ASSIGN, item.line, item.col);
            assign.name = item.name;
            assign.left = item.expr;
            thenBlock.children.push_back(ast.addNode(std::move(assign)));
        }
        thenBlock.children.push_back(stmtIdx);
        NodeIndex thenIdx = ast.addNode(std::move(thenBlock));

        ASTNode guardIf(NodeType::IF_STMT, ln, col);
        guardIf.left = guardCond;
        guardIf.right = thenIdx;
        guardIf.extra = INVALID_NODE;
        NodeIndex guardIfIdx = ast.addNode(std::move(guardIf));

        ast.get(blockIdx).children[i] = guardIfIdx;
    }
    return hoistedCount;
}

} // namespace

size_t applyLoopInvariantCodeMotion(AST& ast) {
    if (ast.size() == 0 || ast.root() == INVALID_NODE) return 0;
    auto pureFns = collectPureFunctions(ast);
    std::unordered_set<std::string> usedNames;
    collectUsedNames(ast, ast.root(), usedNames);
    size_t tempCounter = 0;
    return optimizeBlockStmts(ast, ast.root(), pureFns, usedNames, tempCounter);
}

} // namespace nevaarize
