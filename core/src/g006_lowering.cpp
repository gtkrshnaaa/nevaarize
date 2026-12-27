/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * g006_lowering.cpp - G006 AST Lowering Implementation
 */

#include "g006_lowering.hpp"
#include "numeric_text.hpp"
#include <unordered_map>
#include <unordered_set>

namespace nevaarize {

namespace {

struct EnumTagTable {
    std::unordered_map<std::string, std::unordered_map<std::string, int64_t>> tags;
};

struct LowerCtx {
    AST& ast;
    EnumTagTable enums;
    std::unordered_set<std::string> assignedNames;
    int tempCounter = 0;

    std::string nextTempName() {
        return "tupTmp" + nevaarize::formatDecimal(static_cast<int64_t>(tempCounter++));
    }

    NodeIndex makeInt(int64_t v, int32_t line, int32_t col) {
        ASTNode n(NodeType::LITERAL_INT, line, col);
        n.literal = LiteralValue(v);
        return ast.addNode(std::move(n));
    }

    NodeIndex makeStr(const std::string& s, int32_t line, int32_t col) {
        ASTNode n(NodeType::LITERAL_STRING, line, col);
        n.literal = LiteralValue(s);
        return ast.addNode(std::move(n));
    }

    NodeIndex makeIndex(NodeIndex arr, int64_t idx, int32_t line, int32_t col) {
        NodeIndex idxNode = makeInt(idx, line, col);
        ASTNode n(NodeType::INDEX_ACCESS, line, col);
        n.left = arr;
        n.right = idxNode;
        return ast.addNode(std::move(n));
    }

    NodeIndex makeIdent(const std::string& name, int32_t line, int32_t col) {
        ASTNode n(NodeType::IDENTIFIER, line, col);
        n.name = name;
        return ast.addNode(std::move(n));
    }

    void collectMeta(NodeIndex idx) {
        if (idx == INVALID_NODE || idx >= ast.size()) return;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::ENUM_DECL) {
            std::unordered_map<std::string, int64_t> vmap;
            for (size_t i = 0; i < n.paramNames.size(); ++i) {
                vmap[n.paramNames[i]] = static_cast<int64_t>(i);
            }
            enums.tags[n.name] = std::move(vmap);
            return;
        }
        if (n.type == NodeType::VAR_ASSIGN && !n.name.empty()) {
            assignedNames.insert(n.name);
        }
        collectMeta(n.left);
        collectMeta(n.right);
        collectMeta(n.extra);
        for (NodeIndex ch : n.children) collectMeta(ch);
    }

    NodeIndex lowerNode(NodeIndex idx) {
        if (idx == INVALID_NODE || idx >= ast.size()) return idx;
        ASTNode node = ast.get(idx); // copy before potentially reallocating vector

        if (node.type == NodeType::ENUM_DECL) {
            ASTNode empty(NodeType::BLOCK, node.line, node.column);
            ast.get(idx) = std::move(empty);
            return idx;
        }

        if (node.type == NodeType::IDENTIFIER && node.name == "nil" &&
            assignedNames.find("nil") == assignedNames.end()) {
            ASTNode nilNode(NodeType::LITERAL_NIL, node.line, node.column);
            ast.get(idx) = std::move(nilNode);
            return idx;
        }

        if (node.type == NodeType::TUPLE_ASSIGN) {
            NodeIndex rhs = lowerNode(node.left);
            std::string tmp = nextTempName();
            ASTNode block(NodeType::BLOCK, node.line, node.column);

            ASTNode tmpAssign(NodeType::VAR_ASSIGN, node.line, node.column);
            tmpAssign.name = tmp;
            tmpAssign.left = rhs;
            block.children.push_back(ast.addNode(std::move(tmpAssign)));

            for (size_t i = 0; i < node.paramNames.size(); ++i) {
                NodeIndex recv = makeIdent(tmp, node.line, node.column);
                NodeIndex elem = makeIndex(recv, static_cast<int64_t>(i), node.line, node.column);
                ASTNode bind(NodeType::VAR_ASSIGN, node.line, node.column);
                bind.name = node.paramNames[i];
                bind.left = elem;
                block.children.push_back(ast.addNode(std::move(bind)));
            }
            ast.get(idx) = std::move(block);
            return idx;
        }

        if (node.type == NodeType::MEMBER_ACCESS && node.left != INVALID_NODE &&
            node.left < ast.size() && ast.get(node.left).type == NodeType::IDENTIFIER) {
            const std::string& rname = ast.get(node.left).name;
            auto eit = enums.tags.find(rname);
            if (eit != enums.tags.end()) {
                auto vit = eit->second.find(node.name);
                if (vit != eit->second.end()) {
                    NodeIndex tagNode = makeInt(vit->second, node.line, node.column);
                    NodeIndex nameNode = makeStr(node.name, node.line, node.column);
                    ASTNode arr(NodeType::ARRAY_LITERAL, node.line, node.column);
                    arr.children.push_back(tagNode);
                    arr.children.push_back(nameNode);
                    ast.get(idx) = std::move(arr);
                    return idx;
                }
            }
        }

        if (node.type == NodeType::CALL && node.left != INVALID_NODE && node.left < ast.size()) {
            ASTNode callee = ast.get(node.left);

            // ok(val) -> [1, val, 0]
            if (callee.type == NodeType::IDENTIFIER && callee.name == "ok" && node.children.size() == 1) {
                NodeIndex v = lowerNode(node.children[0]);
                NodeIndex flag = makeInt(1, node.line, node.column);
                NodeIndex zero = makeInt(0, node.line, node.column);
                ASTNode arr(NodeType::ARRAY_LITERAL, node.line, node.column);
                arr.children = {flag, v, zero};
                ast.get(idx) = std::move(arr);
                return idx;
            }
            // err(e) -> [0, 0, e]
            if (callee.type == NodeType::IDENTIFIER && callee.name == "err" && node.children.size() == 1) {
                NodeIndex e = lowerNode(node.children[0]);
                NodeIndex flag = makeInt(0, node.line, node.column);
                NodeIndex zero = makeInt(0, node.line, node.column);
                ASTNode arr(NodeType::ARRAY_LITERAL, node.line, node.column);
                arr.children = {flag, zero, e};
                ast.get(idx) = std::move(arr);
                return idx;
            }

            if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE &&
                callee.left < ast.size()) {
                // EnumName.variant(arg1, ...) -> [tagId, "variant", arg1, ...]
                if (ast.get(callee.left).type == NodeType::IDENTIFIER) {
                    const std::string& rname = ast.get(callee.left).name;
                    auto eit = enums.tags.find(rname);
                    if (eit != enums.tags.end()) {
                        auto vit = eit->second.find(callee.name);
                        if (vit != eit->second.end()) {
                            NodeIndex tagNode = makeInt(vit->second, node.line, node.column);
                            NodeIndex nameNode = makeStr(callee.name, node.line, node.column);
                            ASTNode arr(NodeType::ARRAY_LITERAL, node.line, node.column);
                            arr.children.push_back(tagNode);
                            arr.children.push_back(nameNode);
                            for (NodeIndex arg : node.children) {
                                arr.children.push_back(lowerNode(arg));
                            }
                            ast.get(idx) = std::move(arr);
                            return idx;
                        }
                    }
                }
                // result<T, E> zero-arg methods: isOk(), value(), error()
                if (node.children.empty()) {
                    if (callee.name == "isOk") {
                        NodeIndex recv = lowerNode(callee.left);
                        NodeIndex slot0 = makeIndex(recv, 0, node.line, node.column);
                        NodeIndex one = makeInt(1, node.line, node.column);
                        ASTNode eq(NodeType::BINARY_OP, node.line, node.column);
                        eq.binaryOp = BinaryOp::EQ;
                        eq.left = slot0;
                        eq.right = one;
                        ast.get(idx) = std::move(eq);
                        return idx;
                    }
                    if (callee.name == "value") {
                        NodeIndex recv = lowerNode(callee.left);
                        NodeIndex slot1 = makeIndex(recv, 1, node.line, node.column);
                        ast.get(idx) = ast.get(slot1);
                        return idx;
                    }
                    if (callee.name == "error") {
                        NodeIndex recv = lowerNode(callee.left);
                        NodeIndex slot2 = makeIndex(recv, 2, node.line, node.column);
                        ast.get(idx) = ast.get(slot2);
                        return idx;
                    }
                }
            }
        }

        // Normalize enum type annotations parsed before declaration pass.
        if (node.declaredType.kind == TypeKind::STRUCT &&
            enums.tags.find(node.declaredType.name) != enums.tags.end()) {
            node.declaredType.kind = TypeKind::ENUM;
        }
        for (TypeExpr& pt : node.paramTypes) {
            if (pt.kind == TypeKind::STRUCT && enums.tags.find(pt.name) != enums.tags.end()) {
                pt.kind = TypeKind::ENUM;
            }
        }

        // Recurse into children
        node.left = lowerNode(node.left);
        node.right = lowerNode(node.right);
        node.extra = lowerNode(node.extra);
        for (NodeIndex& ch : node.children) {
            ch = lowerNode(ch);
        }
        ast.get(idx) = std::move(node);
        return idx;
    }
};

} // namespace

void lowerG006Ast(AST& ast) {
    NodeIndex root = ast.root();
    if (root == INVALID_NODE || root >= ast.size()) return;
    LowerCtx ctx{ast, {}, {}, 0};
    ctx.collectMeta(root);
    ctx.lowerNode(root);
}

} // namespace nevaarize
