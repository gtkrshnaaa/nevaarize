#include "ascii_ctype.hpp"
#include "jit_internal.hpp"
#include "math_arsenal.hpp"

namespace nevaarize {

namespace {

int64_t inferStaticArrayElemType(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE) return -1;
    const ASTNode& node = ast.get(idx);
    switch (node.type) {
        case NodeType::LITERAL_INT: return 0;
        case NodeType::LITERAL_FLOAT: return 1;
        case NodeType::LITERAL_BOOL: return 2;
        case NodeType::LITERAL_NIL: return 3;
        case NodeType::LITERAL_STRING: return 4;
        case NodeType::ARRAY_LITERAL: return 5;
        case NodeType::MEMBER_ACCESS:
            if (node.name == "PI" || node.name == "pi" ||
                node.name == "E" || node.name == "e") return 1;
            return -1;
        case NodeType::UNARY_OP: {
            if (node.unaryOp != UnaryOp::NEG) return -1;
            int64_t inner = inferStaticArrayElemType(ast, node.left);
            return (inner == 0 || inner == 1) ? inner : -1;
        }
        case NodeType::BINARY_OP: {
            if (node.binaryOp != BinaryOp::ADD && node.binaryOp != BinaryOp::SUB &&
                node.binaryOp != BinaryOp::MUL && node.binaryOp != BinaryOp::DIV) return -1;
            int64_t l = inferStaticArrayElemType(ast, node.left);
            int64_t r = inferStaticArrayElemType(ast, node.right);
            bool lNum = (l == 0 || l == 1);
            bool rNum = (r == 0 || r == 1);
            if (!lNum || !rNum) return -1;
            return (l == 1 || r == 1) ? 1 : 0;
        }
        default: return -1;
    }
}

inline void emitMovRegRegRaw(CodeBuffer& buf, X64Reg dst, X64Reg src) {
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    bool srcHigh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (srcHigh ? 0x04 : 0) | (dstHigh ? 0x01 : 0));
    buf.emit8(0x89);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) |
              (static_cast<uint8_t>(dst) & 0x7));
}

inline void emitPushRegRaw(CodeBuffer& buf, X64Reg reg) {
    bool high = static_cast<uint8_t>(reg) >= 8;
    if (high) buf.emit8(0x41);
    buf.emit8(static_cast<uint8_t>(0x50 + (static_cast<uint8_t>(reg) & 0x7)));
}

inline void emitPopRegRaw(CodeBuffer& buf, X64Reg reg) {
    bool high = static_cast<uint8_t>(reg) >= 8;
    if (high) buf.emit8(0x41);
    buf.emit8(static_cast<uint8_t>(0x58 + (static_cast<uint8_t>(reg) & 0x7)));
}

inline void emitLoadImm32Or64(CodeBuffer& buf, X64Reg reg, uint64_t value) {
    if (value <= 0x7FFFFFFFULL) {
        bool high = static_cast<uint8_t>(reg) >= 8;
        if (high) buf.emit8(0x41);
        buf.emit8(static_cast<uint8_t>(0xB8 + (static_cast<uint8_t>(reg) & 0x7)));
        buf.emit32(static_cast<uint32_t>(value));
    } else {
        emitMovImm64(buf, reg, value);
    }
}

inline void emitCmpRegReg64(CodeBuffer& buf, X64Reg a, X64Reg b) {
    bool ah = static_cast<uint8_t>(a) >= 8;
    bool bh = static_cast<uint8_t>(b) >= 8;
    buf.emit8(0x48 | (bh ? 0x04 : 0) | (ah ? 0x01 : 0));
    buf.emit8(0x39);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(b) & 0x7) << 3) | (static_cast<uint8_t>(a) & 0x7));
}

inline void emitTestReg64(CodeBuffer& buf, X64Reg reg) {
    bool h = static_cast<uint8_t>(reg) >= 8;
    buf.emit8(0x48 | (h ? 0x05 : 0));
    buf.emit8(0x85);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(reg) & 0x7) << 3) | (static_cast<uint8_t>(reg) & 0x7));
}

inline void emitCmpRegImm32SignExt(CodeBuffer& buf, X64Reg reg, int32_t imm) {
    bool high = static_cast<uint8_t>(reg) >= 8;
    if (high) buf.emit8(0x49);
    else buf.emit8(0x48);
    buf.emit8(0x81);
    buf.emit8(static_cast<uint8_t>(0xF8 | (static_cast<uint8_t>(reg) & 0x7)));
    buf.emit32(static_cast<uint32_t>(imm));
}

inline void emitLoadIndexedLoad(CodeBuffer& buf, X64Reg dst, X64Reg base, X64Reg index,
                                int scaleShift, bool signExtend32) {
    uint8_t d = static_cast<uint8_t>(dst) & 0x7;
    uint8_t b = static_cast<uint8_t>(base) & 0x7;
    uint8_t i = static_cast<uint8_t>(index) & 0x7;
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    bool ih = static_cast<uint8_t>(index) >= 8;
    buf.emit8(0x48 | (dh ? 0x04 : 0) | (ih ? 0x02 : 0) | (bh ? 0x01 : 0));
    buf.emit8(signExtend32 ? 0x63 : 0x8B);
    if (b == 5) {
        buf.emit8(0x44 | ((d) << 3));
        buf.emit8(static_cast<uint8_t>((scaleShift << 6) | (i << 3) | b));
        buf.emit8(0x00);
    } else {
        buf.emit8(0x04 | ((d) << 3));
        buf.emit8(static_cast<uint8_t>((scaleShift << 6) | (i << 3) | b));
    }
}

inline void emitLoadDisp8_32(CodeBuffer& buf, X64Reg dst, X64Reg base, int8_t disp) {
    bool dh = static_cast<uint8_t>(dst) >= 8;
    bool bh = static_cast<uint8_t>(base) >= 8;
    buf.emit8(0x40 | (dh ? 0x04 : 0) | (bh ? 0x01 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x40 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(base) & 0x7));
    buf.emit8(static_cast<uint8_t>(disp));
}

// Emit exact signed 64-bit division or modulo by a safe positive constant.
// Nonnegative dividends use branchless multiplicative strength reduction;
// negative dividends take an inline IDIV slow path to preserve signed semantics.
inline void emitConstIntDivMod(CodeBuffer& buf, JITValue result, int64_t divisor,
                               bool isMod, const bool regInUse[16], bool nonNegativeDividend) {
    if (divisor == 1) {
        if (isMod) emitXorReg(buf, result.valueReg);
        return;
    }
    const X64Reg scratchRegs[] = {X64Reg::RAX, X64Reg::RDX, X64Reg::R8};
    std::vector<X64Reg> saved;
    for (X64Reg reg : scratchRegs) {
        if (reg != result.valueReg && regInUse[static_cast<int>(reg)]) {
            emitPushRegRaw(buf, reg);
            saved.push_back(reg);
        }
    }
    if (result.valueReg != X64Reg::R8) {
        emitMovRegRegRaw(buf, X64Reg::R8, result.valueReg);
    }
    if (result.valueReg != X64Reg::RAX) {
        emitMovRegRegRaw(buf, X64Reg::RAX, X64Reg::R8);
    }
    size_t doneJump = 0;
    bool hasSlowJump = false;
    if (!nonNegativeDividend) {
        emitTestReg64Raw(buf, X64Reg::RAX);
        buf.emit8(0x0F); buf.emit8(0x89);
        size_t fastPatch = buf.getOffset();
        buf.emit32(0);

        // Negative dividend slow path preserves exact signed division semantics.
        bool saveRcx = regInUse[static_cast<int>(X64Reg::RCX)] && result.valueReg != X64Reg::RCX;
        if (saveRcx) emitPushRegRaw(buf, X64Reg::RCX);
        emitMovRegRegRaw(buf, X64Reg::RAX, X64Reg::R8);
        emitLoadImm32Or64(buf, X64Reg::RCX, static_cast<uint64_t>(divisor));
        buf.emit8(0x48); buf.emit8(0x99); // cqo
        buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF9); // idiv rcx
        if (isMod) emitMovRegRegRaw(buf, X64Reg::RAX, X64Reg::RDX);
        if (saveRcx) emitPopRegRaw(buf, X64Reg::RCX);
        buf.emit8(0xE9);
        doneJump = buf.getOffset();
        buf.emit32(0);
        hasSlowJump = true;

        size_t fastStart = buf.getOffset();
        buf.patch32(fastPatch, static_cast<uint32_t>(fastStart - (fastPatch + 4)));
    }
    uint64_t d = static_cast<uint64_t>(divisor);
    bool powerOfTwo = (d & (d - 1)) == 0;
    if (powerOfTwo) {
        int shift = __builtin_ctzll(d);
        if (!isMod) {
            buf.emit8(0x48); buf.emit8(0xC1); buf.emit8(0xE8);
            buf.emit8(static_cast<uint8_t>(shift));
        } else {
            emitLoadImm32Or64(buf, X64Reg::RDX, d - 1);
            buf.emit8(0x48); buf.emit8(0x21); buf.emit8(0xD0);
        }
    } else {
        int shift = 63 - __builtin_clzll(d);
        unsigned __int128 numerator = static_cast<unsigned __int128>(1) << (64 + shift);
        uint64_t magic = static_cast<uint64_t>(numerator / d + 1);
        emitLoadImm32Or64(buf, X64Reg::RDX, magic);
        buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xE2); // mul rdx
        buf.emit8(0x48); buf.emit8(0xC1); buf.emit8(0xEA);
        buf.emit8(static_cast<uint8_t>(shift)); // shr rdx, shift
        if (!isMod) {
            emitMovRegRegRaw(buf, X64Reg::RAX, X64Reg::RDX);
        } else {
            buf.emit8(0x48); buf.emit8(0x69); buf.emit8(0xD2); // imul rdx, rdx, imm32
            buf.emit32(static_cast<uint32_t>(d));
            emitMovRegRegRaw(buf, X64Reg::RAX, X64Reg::R8);
            buf.emit8(0x48); buf.emit8(0x29); buf.emit8(0xD0); // sub rax, rdx
        }
    }
    size_t doneStart = buf.getOffset();
    if (hasSlowJump) {
        buf.patch32(doneJump, static_cast<uint32_t>(doneStart - (doneJump + 4)));
    }
    if (result.valueReg != X64Reg::RAX) {
        emitMovRegRegRaw(buf, result.valueReg, X64Reg::RAX);
    }
    for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
        emitPopRegRaw(buf, *it);
    }
}
} // namespace

bool JIT::isStaticInt(const AST& ast, NodeIndex idx) const {
    if (disableOptimizations || idx == INVALID_NODE) return false;
    const ASTNode& node = ast.get(idx);
    switch (node.type) {
        case NodeType::LITERAL_INT:
        case NodeType::LITERAL_BOOL:
            return true;
        case NodeType::IDENTIFIER:
            return knownIntVars.count(node.name) > 0;
        case NodeType::INDEX_ACCESS: {
            if (node.left == INVALID_NODE || node.right == INVALID_NODE) return false;
            const ASTNode& targetNode = ast.get(node.left);
            if (targetNode.type != NodeType::IDENTIFIER) return false;
            auto inlineIt = inlineArrays.find(targetNode.name);
            if (inlineIt != inlineArrays.end() && inlineIt->second.allInt) {
                return isStaticInt(ast, node.right);
            }
            return knownIntArrayVars.count(targetNode.name) > 0 &&
                   isStaticInt(ast, node.right);
        }
        case NodeType::BINARY_OP: {
            if (node.binaryOp == BinaryOp::LT  || node.binaryOp == BinaryOp::GT  ||
                node.binaryOp == BinaryOp::LTE || node.binaryOp == BinaryOp::GTE ||
                node.binaryOp == BinaryOp::EQ  || node.binaryOp == BinaryOp::NEQ ||
                node.binaryOp == BinaryOp::AND || node.binaryOp == BinaryOp::OR  ||
                node.binaryOp == BinaryOp::BIT_AND || node.binaryOp == BinaryOp::BIT_OR ||
                node.binaryOp == BinaryOp::BIT_XOR || node.binaryOp == BinaryOp::SHL ||
                node.binaryOp == BinaryOp::SHR) {
                return true;
            }
            if (node.binaryOp == BinaryOp::ADD || node.binaryOp == BinaryOp::SUB ||
                node.binaryOp == BinaryOp::MUL || node.binaryOp == BinaryOp::DIV ||
                node.binaryOp == BinaryOp::MOD) {
                return isStaticInt(ast, node.left) && isStaticInt(ast, node.right);
            }
            return false;
        }
        case NodeType::UNARY_OP:
            if (node.unaryOp == UnaryOp::NOT || node.unaryOp == UnaryOp::BIT_NOT) return true;
            if (node.unaryOp == UnaryOp::ADDR_OF || node.unaryOp == UnaryOp::DEREF) return false;
            return isStaticInt(ast, node.left);
        case NodeType::CALL: {
            if (node.left == INVALID_NODE) return false;
            const ASTNode& callee = ast.get(node.left);
            if (callee.type == NodeType::MEMBER_ACCESS &&
                (callee.name == "charCodeAt" || callee.name == "CharCodeAt") &&
                callee.left != INVALID_NODE) {
                const ASTNode& aliasNode = ast.get(callee.left);
                auto aliasIt = aliasNode.type == NodeType::IDENTIFIER
                    ? stdlibAliases.find(aliasNode.name) : stdlibAliases.end();
                return aliasIt != stdlibAliases.end() && aliasIt->second == "string";
            }
            if (callee.type != NodeType::IDENTIFIER) return false;
            if (callee.name == "int" || callee.name == "len" || callee.name == "type") return true;
            std::string resolved = resolveUserFunctionName(callee.name);
            if (resolved.empty()) resolved = callee.name;
            if (userFunctions.find(resolved) == userFunctions.end()) return false;
            for (NodeIndex child : node.children) {
                if (!isStaticInt(ast, child)) return false;
            }
            std::unordered_set<std::string> visiting;
            return isStaticIntFunction(resolved, visiting);
        }
        default:
            return false;
    }
}

bool JIT::isStaticNonNegative(const AST& ast, NodeIndex idx) const {
    if (disableOptimizations || idx == INVALID_NODE) return false;
    const ASTNode& node = ast.get(idx);
    switch (node.type) {
        case NodeType::LITERAL_INT: {
            return std::get<int64_t>(node.literal.data) >= 0;
        }
        case NodeType::LITERAL_BOOL:
            return true;
        case NodeType::IDENTIFIER:
            return knownNonNegVars.count(node.name) > 0;
        case NodeType::UNARY_OP:
            if (node.unaryOp == UnaryOp::NOT) return true;
            if (node.unaryOp == UnaryOp::BIT_NOT || node.unaryOp == UnaryOp::NEG ||
                node.unaryOp == UnaryOp::ADDR_OF || node.unaryOp == UnaryOp::DEREF) return false;
            return isStaticNonNegative(ast, node.left);
        case NodeType::BINARY_OP:
            switch (node.binaryOp) {
                case BinaryOp::LT: case BinaryOp::GT: case BinaryOp::LTE:
                case BinaryOp::GTE: case BinaryOp::EQ: case BinaryOp::NEQ:
                case BinaryOp::AND: case BinaryOp::OR:
                    return true;
                case BinaryOp::ADD: case BinaryOp::MUL:
                    return isStaticNonNegative(ast, node.left) &&
                           isStaticNonNegative(ast, node.right);
                case BinaryOp::BIT_AND: case BinaryOp::BIT_OR: case BinaryOp::BIT_XOR:
                    return isStaticNonNegative(ast, node.left) &&
                           isStaticNonNegative(ast, node.right);
                case BinaryOp::SHR:
                    return isStaticNonNegative(ast, node.left) &&
                           isStaticNonNegative(ast, node.right);
                case BinaryOp::DIV: case BinaryOp::MOD:
                    return isStaticNonNegative(ast, node.left) &&
                           isStaticNonNegative(ast, node.right) &&
                           isStaticInt(ast, node.right) &&
                           !(ast.get(node.right).type == NodeType::LITERAL_INT &&
                             std::get<int64_t>(ast.get(node.right).literal.data) == 0);
                default:
                    return false;
            }
        case NodeType::CALL: {
            if (node.left == INVALID_NODE || node.left >= ast.size()) return false;
            const ASTNode& callee = ast.get(node.left);
            if (callee.type == NodeType::IDENTIFIER) {
                if (callee.name == "len") return true;
                if (callee.name == "int" && node.children.size() == 1) {
                    return isStaticNonNegative(ast, node.children[0]);
                }
            }
            return false;
        }
        default:
            return false;
    }
}

bool JIT::isStaticPositive(const AST& ast, NodeIndex idx) const {
    if (disableOptimizations || idx == INVALID_NODE) return false;
    const ASTNode& node = ast.get(idx);
    if (node.type == NodeType::LITERAL_INT) {
        return std::get<int64_t>(node.literal.data) > 0;
    }
    if (node.type == NodeType::IDENTIFIER) {
        return knownPositiveVars.count(node.name) > 0;
    }
    if (node.type == NodeType::BINARY_OP) {
        if (node.binaryOp == BinaryOp::ADD) {
            return (isStaticPositive(ast, node.left) && isStaticNonNegative(ast, node.right)) ||
                   (isStaticNonNegative(ast, node.left) && isStaticPositive(ast, node.right));
        }
        if (node.binaryOp == BinaryOp::MUL) {
            return isStaticPositive(ast, node.left) && isStaticPositive(ast, node.right);
        }
    }
    return false;
}

// Check if an AST node is statically known to be a Float
bool JIT::isStaticFloat(const AST& ast, NodeIndex idx) const {
    if (disableOptimizations || idx == INVALID_NODE) return false;
    const ASTNode& node = ast.get(idx);
    switch (node.type) {
        case NodeType::LITERAL_FLOAT:
            return true;
        case NodeType::MEMBER_ACCESS: {
            const ASTNode& left = ast.get(node.left);
            if (left.type == NodeType::IDENTIFIER) {
                auto it = stdlibAliases.find(left.name);
                if (it != stdlibAliases.end() && it->second == "math") {
                    if (node.name == "PI" || node.name == "pi" || node.name == "E" || node.name == "e") return true;
                }
                auto stIt = knownStructVars.find(left.name);
                if (stIt != knownStructVars.end()) {
                    auto defIt = structs.find(stIt->second);
                    if (defIt != structs.end()) {
                        for (size_t i = 0; i < defIt->second.fieldNames.size(); ++i) {
                            if (defIt->second.fieldNames[i] == node.name) {
                                return i < defIt->second.fieldTypes.size() &&
                                       !defIt->second.fieldTypes[i].nullable &&
                                       defIt->second.fieldTypes[i].kind == TypeKind::FLOAT;
                            }
                        }
                    }
                }
            }
            return false;
        }
        case NodeType::IDENTIFIER:
            return knownFloatVars.count(node.name) > 0;
        case NodeType::BINARY_OP: {
            if (node.binaryOp != BinaryOp::ADD && node.binaryOp != BinaryOp::SUB &&
                node.binaryOp != BinaryOp::MUL && node.binaryOp != BinaryOp::DIV) {
                return false;
            }
            // Float if either operand is float (type promotion)
            bool leftFloat = isStaticFloat(ast, node.left);
            bool rightFloat = isStaticFloat(ast, node.right);
            if (leftFloat || rightFloat) {
                // At least one operand is float, result is float
                // (unless the other is a non-numeric type, which we ignore here)
                bool leftNumeric = leftFloat || isStaticInt(ast, node.left);
                bool rightNumeric = rightFloat || isStaticInt(ast, node.right);
                return leftNumeric && rightNumeric;
            }
            return false;
        }
        case NodeType::UNARY_OP:
            return node.unaryOp == UnaryOp::NEG && isStaticFloat(ast, node.left);
        case NodeType::CALL: {
            if (node.left != INVALID_NODE) {
                const ASTNode& callee = ast.get(node.left);
                if (callee.type == NodeType::IDENTIFIER) {
                    std::string resolved = resolveUserFunctionName(callee.name);
                    if (resolved.empty()) resolved = callee.name;
                    auto fit = userFunctions.find(resolved);
                    if (fit != userFunctions.end() && fit->second.isTyped &&
                        !fit->second.returnType.nullable &&
                        fit->second.returnType.kind == TypeKind::FLOAT) {
                        return true;
                    }
                }
            }
            return false;
        }
        default:
            return false;
    }
}

void JIT::invalidateLoopStaticTypes(const AST& ast, NodeIndex bodyIdx) {
    if (bodyIdx == INVALID_NODE) return;

    std::vector<NodeIndex> assignNodes;
    std::vector<NodeIndex> worklist = {bodyIdx};
    bool hasUnsafeCall = false;
    while (!worklist.empty()) {
        NodeIndex cur = worklist.back();
        worklist.pop_back();
        if (cur == INVALID_NODE) continue;
        const ASTNode& n = ast.get(cur);
        if (n.type == NodeType::VAR_ASSIGN || n.type == NodeType::FOR_STMT || n.type == NodeType::TRY_STMT) {
            assignNodes.push_back(cur);
        }
        if (n.type == NodeType::CALL && n.left != INVALID_NODE) {
            const ASTNode& calleeNode = ast.get(n.left);
            bool safeCall = false;
            if (calleeNode.type == NodeType::IDENTIFIER) {
                const std::string& fn = calleeNode.name;
                safeCall = (fn == "int" || fn == "float" || fn == "type" ||
                            fn == "len" || fn == "str");
            } else if (calleeNode.type == NodeType::MEMBER_ACCESS &&
                       (calleeNode.name == "push" || calleeNode.name == "Push") &&
                       n.children.size() == 1 && isStaticInt(ast, n.children[0])) {
                safeCall = true;
            }
            if (!safeCall) hasUnsafeCall = true;
        }
        if (n.left != INVALID_NODE) worklist.push_back(n.left);
        if (n.right != INVALID_NODE) worklist.push_back(n.right);
        if (n.extra != INVALID_NODE) worklist.push_back(n.extra);
        for (NodeIndex ch : n.children) {
            if (ch != INVALID_NODE) worklist.push_back(ch);
        }
    }
    if (!knownStructVars.empty()) {
        for (NodeIndex idx : assignNodes) {
            const ASTNode& n = ast.get(idx);
            if (n.type == NodeType::VAR_ASSIGN && !n.name.empty()) {
                knownStructVars.erase(n.name);
            }
        }
    }
    if (hasUnsafeCall) {
        knownIntArrayVars.clear();
        knownPackedIntArrayVars.clear();
        knownInt64ArrayVars.clear();
    } else if (!knownIntArrayVars.empty() || !knownInt64ArrayVars.empty()) {
        struct ArrayTypeAssignment { bool indexAssign; std::string name; NodeIndex rhs; };
        std::vector<ArrayTypeAssignment> arrayAssigns;
        std::vector<NodeIndex> scan = {bodyIdx};
        while (!scan.empty()) {
            NodeIndex cur = scan.back();
            scan.pop_back();
            if (cur == INVALID_NODE) continue;
            const ASTNode& n = ast.get(cur);
            if (n.type == NodeType::VAR_ASSIGN && n.left != INVALID_NODE && !n.name.empty()) {
                arrayAssigns.push_back({false, n.name, n.left});
            } else if (n.type == NodeType::INDEX_ASSIGN && n.left != INVALID_NODE && n.extra != INVALID_NODE) {
                const ASTNode& recv = ast.get(n.left);
                if (recv.type == NodeType::IDENTIFIER && knownIntArrayVars.count(recv.name)) {
                    arrayAssigns.push_back({true, recv.name, n.extra});
                }
            }
            if (n.left != INVALID_NODE) scan.push_back(n.left);
            if (n.right != INVALID_NODE) scan.push_back(n.right);
            if (n.extra != INVALID_NODE) scan.push_back(n.extra);
            for (NodeIndex ch : n.children) {
                if (ch != INVALID_NODE) scan.push_back(ch);
            }
        }
        std::unordered_set<std::string> keep = knownIntArrayVars;
        bool changed = true;
        while (changed) {
            changed = false;
            std::unordered_set<std::string> derived = keep;
            bool derivedChanged = true;
            while (derivedChanged) {
                derivedChanged = false;
                auto savedSet = knownIntArrayVars;
                knownIntArrayVars = derived;
                for (const ArrayTypeAssignment& item : arrayAssigns) {
                    if (item.indexAssign || derived.count(item.name)) continue;
                    const ASTNode& rhs = ast.get(item.rhs);
                    bool canDerive = false;
                    if (rhs.type == NodeType::ARRAY_LITERAL) {
                        canDerive = true;
                        for (NodeIndex ch : rhs.children) {
                            if (!isStaticInt(ast, ch)) { canDerive = false; break; }
                        }
                    } else if (rhs.type == NodeType::IDENTIFIER) {
                        canDerive = derived.count(rhs.name) > 0;
                    } else if (rhs.type == NodeType::CALL && rhs.left != INVALID_NODE) {
                        const ASTNode& calleeNode = ast.get(rhs.left);
                        if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.left != INVALID_NODE &&
                            (calleeNode.name == "sort" || calleeNode.name == "Sort" ||
                             calleeNode.name == "mulAdd" || calleeNode.name == "MulAdd" ||
                             calleeNode.name == "addScalar" || calleeNode.name == "AddScalar")) {
                            const ASTNode& recv = ast.get(calleeNode.left);
                            canDerive = recv.type == NodeType::IDENTIFIER && derived.count(recv.name) > 0;
                        }
                    }
                    if (canDerive) {
                        derived.insert(item.name);
                        derivedChanged = true;
                    }
                }
                knownIntArrayVars = savedSet;
            }
            auto savedSet = knownIntArrayVars;
            knownIntArrayVars = derived;
            for (const ArrayTypeAssignment& item : arrayAssigns) {
                if (!keep.count(item.name)) continue;
                bool valid = true;
                if (item.indexAssign) {
                    valid = isStaticInt(ast, item.rhs);
                } else {
                    const ASTNode& rhs = ast.get(item.rhs);
                    if (rhs.type == NodeType::ARRAY_LITERAL) {
                        for (NodeIndex ch : rhs.children) {
                            if (!isStaticInt(ast, ch)) { valid = false; break; }
                        }
                    } else if (rhs.type == NodeType::IDENTIFIER) {
                        valid = derived.count(rhs.name) > 0;
                    } else if (rhs.type == NodeType::CALL && rhs.left != INVALID_NODE) {
                        const ASTNode& calleeNode = ast.get(rhs.left);
                        valid = false;
                        if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.left != INVALID_NODE &&
                            (calleeNode.name == "sort" || calleeNode.name == "Sort" ||
                             calleeNode.name == "mulAdd" || calleeNode.name == "MulAdd" ||
                             calleeNode.name == "addScalar" || calleeNode.name == "AddScalar")) {
                            const ASTNode& recv = ast.get(calleeNode.left);
                            valid = recv.type == NodeType::IDENTIFIER && derived.count(recv.name) > 0;
                        }
                    } else {
                        valid = false;
                    }
                }
                if (!valid) {
                    keep.erase(item.name);
                    changed = true;
                }
            }
            knownIntArrayVars = savedSet;
        }
        knownIntArrayVars = keep;
        std::unordered_set<std::string> keepInt64 = knownInt64ArrayVars;
        for (auto it = keepInt64.begin(); it != keepInt64.end();) {
            if (!knownIntArrayVars.count(*it)) it = keepInt64.erase(it);
            else ++it;
        }
        for (const ArrayTypeAssignment& item : arrayAssigns) {
            if (!keepInt64.count(item.name)) continue;
            bool valid = true;
            if (item.indexAssign) {
                valid = isStaticInt(ast, item.rhs);
            } else {
                const ASTNode& rhs = ast.get(item.rhs);
                if (rhs.type == NodeType::ARRAY_LITERAL) {
                    if (rhs.children.empty()) valid = false;
                    else {
                        for (NodeIndex ch : rhs.children) {
                            if (!isStaticInt(ast, ch)) { valid = false; break; }
                        }
                    }
                } else if (rhs.type == NodeType::IDENTIFIER) {
                    valid = keepInt64.count(rhs.name) > 0;
                } else if (rhs.type == NodeType::CALL && rhs.left != INVALID_NODE) {
                    const ASTNode& calleeNode = ast.get(rhs.left);
                    valid = false;
                    if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.left != INVALID_NODE &&
                        (calleeNode.name == "sort" || calleeNode.name == "Sort")) {
                        const ASTNode& recv = ast.get(calleeNode.left);
                        valid = recv.type == NodeType::IDENTIFIER && keepInt64.count(recv.name) > 0;
                    }
                } else {
                    valid = false;
                }
            }
            if (!valid) keepInt64.erase(item.name);
        }
        knownInt64ArrayVars = keepInt64;
        std::unordered_set<std::string> keepPacked = knownPackedIntArrayVars;
        for (auto it = keepPacked.begin(); it != keepPacked.end();) {
            if (!knownIntArrayVars.count(*it)) it = keepPacked.erase(it);
            else ++it;
        }
        std::vector<NodeIndex> pscan = {bodyIdx};
        while (!pscan.empty()) {
            NodeIndex cur = pscan.back(); pscan.pop_back();
            if (cur == INVALID_NODE) continue;
            const ASTNode& n = ast.get(cur);
            if (n.type == NodeType::CALL && n.left != INVALID_NODE) {
                const ASTNode& callee = ast.get(n.left);
                bool safe = false;
                if (callee.type == NodeType::IDENTIFIER) {
                    safe = callee.name == "int" || callee.name == "float" || callee.name == "type" ||
                           callee.name == "len" || callee.name == "str";
                } else if (callee.type == NodeType::MEMBER_ACCESS && n.children.size() == 1 &&
                           n.children[0] != INVALID_NODE && ast.get(n.children[0]).type == NodeType::LITERAL_INT) {
                    int64_t v = std::get<int64_t>(ast.get(n.children[0]).literal.data);
                    safe = (callee.name == "push" || callee.name == "Push") &&
                           v >= INT32_MIN && v <= INT32_MAX;
                }
                if (!safe) keepPacked.clear();
            } else if (n.type == NodeType::VAR_ASSIGN && keepPacked.count(n.name)) {
                if (n.left == INVALID_NODE) keepPacked.erase(n.name);
                else {
                    const ASTNode& rhs = ast.get(n.left);
                    bool ok = false;
                    if (rhs.type == NodeType::ARRAY_LITERAL) ok = rhs.children.empty();
                    else if (rhs.type == NodeType::IDENTIFIER) ok = keepPacked.count(rhs.name) > 0;
                    if (!ok) keepPacked.erase(n.name);
                }
            } else if (n.type == NodeType::INDEX_ASSIGN && n.left != INVALID_NODE) {
                const ASTNode& recv = ast.get(n.left);
                if (recv.type == NodeType::IDENTIFIER && keepPacked.count(recv.name)) {
                    bool ok = n.extra != INVALID_NODE && ast.get(n.extra).type == NodeType::LITERAL_INT;
                    if (ok) {
                        int64_t v = std::get<int64_t>(ast.get(n.extra).literal.data);
                        ok = v >= INT32_MIN && v <= INT32_MAX;
                    }
                    if (!ok) keepPacked.erase(recv.name);
                }
            } else if ((n.type == NodeType::FOR_STMT || n.type == NodeType::TRY_STMT) && !n.name.empty()) {
                keepPacked.erase(n.name);
            }
            if (n.left != INVALID_NODE) pscan.push_back(n.left);
            if (n.right != INVALID_NODE) pscan.push_back(n.right);
            if (n.extra != INVALID_NODE) pscan.push_back(n.extra);
            for (NodeIndex ch : n.children) if (ch != INVALID_NODE) pscan.push_back(ch);
        }
        knownPackedIntArrayVars = keepPacked;
    }

    bool changed = true;
    while (changed) {
        changed = false;
        for (NodeIndex nIdx : assignNodes) {
            const ASTNode& n = ast.get(nIdx);
            if (n.type == NodeType::VAR_ASSIGN) {
                if (knownIntVars.count(n.name) && !isStaticInt(ast, n.left)) {
                    knownIntVars.erase(n.name);
                    changed = true;
                }
                if (knownNonNegVars.count(n.name) && !isStaticNonNegative(ast, n.left)) {
                    knownNonNegVars.erase(n.name);
                    changed = true;
                }
                if (knownPositiveVars.count(n.name) && !isStaticPositive(ast, n.left)) {
                    knownPositiveVars.erase(n.name);
                    changed = true;
                }
                if (knownFloatVars.count(n.name) && !isStaticFloat(ast, n.left)) {
                    knownFloatVars.erase(n.name);
                    changed = true;
                }
                if (knownStringVars.count(n.name)) {
                    knownStringVars.erase(n.name);
                    changed = true;
                }
                if (knownIntArrayVars.count(n.name) && n.left != INVALID_NODE) {
                    const ASTNode& rhsNode = ast.get(n.left);
                    bool keepArray = (rhsNode.type == NodeType::ARRAY_LITERAL) ||
                        (rhsNode.type == NodeType::IDENTIFIER &&
                         knownIntArrayVars.count(rhsNode.name) > 0);
                    if (!keepArray) {
                        knownIntArrayVars.erase(n.name);
                        changed = true;
                    }
                }
            } else if (n.type == NodeType::FOR_STMT) {
                bool isRangeLoop = false;
                if (n.left != INVALID_NODE) {
                    const ASTNode& iter = ast.get(n.left);
                    if (iter.type == NodeType::CALL && iter.left != INVALID_NODE) {
                        const ASTNode& callee = ast.get(iter.left);
                        if (callee.type == NodeType::IDENTIFIER && callee.name == "Range" && iter.children.size() >= 2) {
                            isRangeLoop = true;
                        }
                    }
                }
                if (!isRangeLoop && knownIntVars.erase(n.name) > 0) changed = true;
                if (knownNonNegVars.erase(n.name) > 0) changed = true;
                if (knownPositiveVars.erase(n.name) > 0) changed = true;
                if (knownFloatVars.erase(n.name) > 0) changed = true;
                if (knownStringVars.erase(n.name) > 0) changed = true;
            } else if (n.type == NodeType::TRY_STMT && !n.name.empty()) {
                if (knownIntVars.erase(n.name) > 0) changed = true;
                if (knownNonNegVars.erase(n.name) > 0) changed = true;
                if (knownPositiveVars.erase(n.name) > 0) changed = true;
                if (knownFloatVars.erase(n.name) > 0) changed = true;
                if (knownStringVars.erase(n.name) > 0) changed = true;
            }
        }
    }
}

bool JIT::isPureAdditiveFloatAccum(const AST& ast, NodeIndex bodyIdx, const std::string& varName) const {
    if (bodyIdx == INVALID_NODE) return false;

    bool sawAddUpdate = false;
    std::function<bool(NodeIndex)> containsVar = [&](NodeIndex idx) -> bool {
        if (idx == INVALID_NODE) return false;
        const ASTNode& n = ast.get(idx);
        if ((n.type == NodeType::IDENTIFIER || n.type == NodeType::VAR_ASSIGN) && n.name == varName) {
            return true;
        }
        if (containsVar(n.left) || containsVar(n.right) || containsVar(n.extra)) return true;
        for (NodeIndex ch : n.children) {
            if (containsVar(ch)) return true;
        }
        return false;
    };

