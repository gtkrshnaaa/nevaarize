#include "astOptimizer.hpp"
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace nevaarize {

namespace {

bool foldIntBinary(BinaryOp op, int64_t a, int64_t b, int64_t& out) {
    switch (op) {
        case BinaryOp::ADD: return !__builtin_add_overflow(a, b, &out);
        case BinaryOp::SUB: return !__builtin_sub_overflow(a, b, &out);
        case BinaryOp::MUL: return !__builtin_mul_overflow(a, b, &out);
        case BinaryOp::DIV:
            if (b == 0 || (a == std::numeric_limits<int64_t>::min() && b == -1)) return false;
            out = a / b;
            return true;
        case BinaryOp::MOD:
            if (b == 0 || (a == std::numeric_limits<int64_t>::min() && b == -1)) return false;
            out = a % b;
            return true;
        case BinaryOp::BIT_AND: out = a & b; return true;
        case BinaryOp::BIT_OR: out = a | b; return true;
        case BinaryOp::BIT_XOR: out = a ^ b; return true;
        case BinaryOp::SHL: {
            unsigned shift = static_cast<unsigned>(static_cast<uint64_t>(b) & 63u);
            out = static_cast<int64_t>(static_cast<uint64_t>(a) << shift);
            return true;
        }
        case BinaryOp::SHR: {
            unsigned shift = static_cast<unsigned>(static_cast<uint64_t>(b) & 63u);
            out = static_cast<int64_t>(static_cast<uint64_t>(a) >> shift);
            return true;
        }
        default:
            return false;
    }
}

void applyLiteral(AST& ast, NodeIndex idx, LiteralValue value) {
    ASTNode& node = ast.get(idx);
    node.type = NodeType::LITERAL_INT;
    switch (value.data.index()) {
        case 1: node.type = NodeType::LITERAL_BOOL; break;
        case 2: node.type = NodeType::LITERAL_INT; break;
        case 3: node.type = NodeType::LITERAL_FLOAT; break;
        case 4: node.type = NodeType::LITERAL_STRING; break;
        default: return;
    }
    node.literal = std::move(value);
    node.left = INVALID_NODE;
    node.right = INVALID_NODE;
    node.extra = INVALID_NODE;
    node.children.clear();
}

size_t foldNode(AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE || idx >= ast.size()) return 0;
    size_t folded = 0;
    ASTNode& node = ast.get(idx);
    for (NodeIndex child : node.children) {
        folded += foldNode(ast, child);
    }
    folded += foldNode(ast, node.left);
    folded += foldNode(ast, node.right);
    folded += foldNode(ast, node.extra);
    node = ast.get(idx);

    if (node.type == NodeType::BINARY_OP && node.left != INVALID_NODE && node.right != INVALID_NODE) {
        const ASTNode& left = ast.get(node.left);
        const ASTNode& right = ast.get(node.right);
        if (left.type == NodeType::LITERAL_INT && right.type == NodeType::LITERAL_INT) {
            int64_t a = std::get<int64_t>(left.literal.data);
            int64_t b = std::get<int64_t>(right.literal.data);
            if (node.binaryOp == BinaryOp::EQ || node.binaryOp == BinaryOp::NEQ ||
                node.binaryOp == BinaryOp::LT || node.binaryOp == BinaryOp::LTE ||
                node.binaryOp == BinaryOp::GT || node.binaryOp == BinaryOp::GTE) {
                bool result = false;
                switch (node.binaryOp) {
                    case BinaryOp::EQ: result = a == b; break;
                    case BinaryOp::NEQ: result = a != b; break;
                    case BinaryOp::LT: result = a < b; break;
                    case BinaryOp::LTE: result = a <= b; break;
                    case BinaryOp::GT: result = a > b; break;
                    case BinaryOp::GTE: result = a >= b; break;
                    default: break;
                }
                applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>(result ? 1 : 0)));
                return folded + 1;
            }
            int64_t out = 0;
            if (foldIntBinary(node.binaryOp, a, b, out)) {
                applyLiteral(ast, idx, LiteralValue(out));
                return folded + 1;
            }
        } else if (left.type == NodeType::LITERAL_FLOAT && right.type == NodeType::LITERAL_FLOAT) {
            double a = std::get<double>(left.literal.data);
            double b = std::get<double>(right.literal.data);
            double out = 0.0;
            bool ok = true;
            switch (node.binaryOp) {
                case BinaryOp::ADD: out = a + b; break;
                case BinaryOp::SUB: out = a - b; break;
                case BinaryOp::MUL: out = a * b; break;
                case BinaryOp::DIV: out = a / b; break;
                case BinaryOp::EQ: applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>((a == b) ? 1 : 0))); return folded + 1;
                case BinaryOp::NEQ: applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>((a != b) ? 1 : 0))); return folded + 1;
                case BinaryOp::LT: applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>((a < b) ? 1 : 0))); return folded + 1;
                case BinaryOp::LTE: applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>((a <= b) ? 1 : 0))); return folded + 1;
                case BinaryOp::GT: applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>((a > b) ? 1 : 0))); return folded + 1;
                case BinaryOp::GTE: applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>((a >= b) ? 1 : 0))); return folded + 1;
                default: ok = false; break;
            }
            if (ok && std::isfinite(out)) {
                applyLiteral(ast, idx, LiteralValue(out));
                return folded + 1;
            }
        } else if (left.type == NodeType::LITERAL_BOOL && right.type == NodeType::LITERAL_BOOL &&
                   (node.binaryOp == BinaryOp::AND || node.binaryOp == BinaryOp::OR)) {
            bool a = std::get<bool>(left.literal.data);
            bool b = std::get<bool>(right.literal.data);
            applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>((node.binaryOp == BinaryOp::AND ? (a && b) : (a || b)) ? 1 : 0)));
            return folded + 1;
        } else if (left.type == NodeType::LITERAL_STRING && right.type == NodeType::LITERAL_STRING &&
                   node.binaryOp == BinaryOp::ADD) {
            const std::string& a = std::get<std::string>(left.literal.data);
            const std::string& b = std::get<std::string>(right.literal.data);
            if (a.size() + b.size() <= 65536) {
                applyLiteral(ast, idx, LiteralValue(a + b));
                return folded + 1;
            }
        }
    }
    if (node.type == NodeType::UNARY_OP && node.left != INVALID_NODE) {
        const ASTNode& operand = ast.get(node.left);
        if (node.unaryOp == UnaryOp::NEG && operand.type == NodeType::LITERAL_INT) {
            int64_t v = std::get<int64_t>(operand.literal.data);
            if (v != std::numeric_limits<int64_t>::min()) {
                applyLiteral(ast, idx, LiteralValue(-v));
                return folded + 1;
            }
        } else if (node.unaryOp == UnaryOp::NEG && operand.type == NodeType::LITERAL_FLOAT) {
            applyLiteral(ast, idx, LiteralValue(-std::get<double>(operand.literal.data)));
            return folded + 1;
        } else if (node.unaryOp == UnaryOp::NOT && operand.type == NodeType::LITERAL_BOOL) {
            applyLiteral(ast, idx, LiteralValue(static_cast<int64_t>(!std::get<bool>(operand.literal.data) ? 1 : 0)));
            return folded + 1;
        } else if (node.unaryOp == UnaryOp::BIT_NOT && operand.type == NodeType::LITERAL_INT) {
            applyLiteral(ast, idx, LiteralValue(~std::get<int64_t>(operand.literal.data)));
            return folded + 1;
        }
    }
    return folded;
}

} // namespace

size_t AstOptimizer::optimize(AST& ast) {
    if (ast.size() == 0) return 0;
    size_t folded = foldNode(ast, ast.root());
    folded += applyLoopInvariantCodeMotion(ast);
    return folded;
}

} // namespace nevaarize
