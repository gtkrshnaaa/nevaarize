#include "ascii_ctype.hpp"
#include "jit_internal.hpp"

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
            if (node.unaryOp == UnaryOp::BIT_NOT || node.unaryOp == UnaryOp::NEG) return false;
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

    std::function<bool(NodeIndex)> walk = [&](NodeIndex idx) -> bool {
        if (idx == INVALID_NODE) return true;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::VAR_ASSIGN && n.name == varName) {
            if (n.left == INVALID_NODE) return false;
            const ASTNode& expr = ast.get(n.left);
            if (expr.type != NodeType::BINARY_OP || expr.binaryOp != BinaryOp::ADD) return false;
            const ASTNode& lOp = ast.get(expr.left);
            const ASTNode& rOp = ast.get(expr.right);
            if (lOp.type == NodeType::IDENTIFIER && lOp.name == varName && !containsVar(expr.right)) {
                sawAddUpdate = true;
                return true;
            }
            if (rOp.type == NodeType::IDENTIFIER && rOp.name == varName && !containsVar(expr.left)) {
                sawAddUpdate = true;
                return true;
            }
            return false;
        }
        if (n.type == NodeType::IDENTIFIER && n.name == varName) {
            return false;
        }
        if (!walk(n.left) || !walk(n.right) || !walk(n.extra)) return false;
        for (NodeIndex ch : n.children) {
            if (!walk(ch)) return false;
        }
        return true;
    };

    return walk(bodyIdx) && sawAddUpdate;
}


JITValue JIT::compileExpr(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE) {
        JITValue val;
        val.valueReg = X64Reg::RAX;
        val.typeReg = X64Reg::RAX;
        return val;
    }
    
    const ASTNode& node = ast.get(idx);
    DiagnosticSpanGuard diagnosticSpan(*this, ast, node);
    CodeBuffer& buf = codegen.getCode();
    
    switch (node.type) {
        case NodeType::LITERAL_INT: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            // Value
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(std::get<int64_t>(node.literal.data));
            
            // Type (0 for Int)
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(0);
            
            return result;
        }
        
        case NodeType::LITERAL_FLOAT: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            double value = std::get<double>(node.literal.data);
            int64_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            
            // Value
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(static_cast<uint64_t>(bits));
            
            // Type (1 for Float)
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(1);
            
            return result;
        }
        
        case NodeType::LITERAL_BOOL: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            bool value = std::get<bool>(node.literal.data);
            
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(value ? 1 : 0);
            
            // Preserve the dedicated Bool tag so maps, conversions, and type-aware
            // comparisons can distinguish it from integers.
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(2);
            
            return result;
        }
        
        case NodeType::LITERAL_STRING: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            const std::string& strVal = std::get<std::string>(node.literal.data);
            
            void* preAllocatedStr = jit_alloc_immortal_string(strVal);
            
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(reinterpret_cast<uint64_t>(preAllocatedStr));
            
            // Type 4 (String)
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(4);
            
            return result;
        }
        
        case NodeType::LITERAL_NIL: {
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            // Nil: value=0, type=3
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
            buf.emit64(0);
            
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(3);
            
            return result;
        }
        
        case NodeType::IDENTIFIER: {
            auto it = variables.find(node.name);
            if (it == variables.end()) {
                if (isVisibleGlobal(node.name)) {
                    if (compilingStandaloneFn) {
                        visibleGlobalReads.insert(node.name);
                    }
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    emitLoadGlobalVar(node.name, result.valueReg, result.typeReg);
                    return result;
                }
                std::string resolvedFn = resolveUserFunctionName(node.name);
                if (!resolvedFn.empty()) {
                    FuncInfo& fi = userFunctions.at(resolvedFn);
                    if (!fi.isCompiled && !fi.queued) {
                        fi.queued = true;
                        pendingFunctionQueue.push_back(resolvedFn);
                    }
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    fi.addrPatches.push_back(buf.getOffset());
                    buf.emit64(0);
                    emitMovImm64(buf, result.typeReg, 8); // Compiled function pointer
                    return result;
                }
                throw std::runtime_error("Undefined variable: " + node.name + " at " +
                                         sourceLocationFor(ast, node));
            }

            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            if (it->second.isXMMRegister) {
                    // XMM-pinned float variable: movq result.valueReg, xmmN
                    X64Reg srcXMM = it->second.reg;
                    uint8_t xmmIdx = static_cast<uint8_t>(srcXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0x7E);
                    buf.emit8(0xC0 | (xmmIdx << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Type = Float (1)
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                } else if (it->second.isRegister) {
                    // Move from assigned register
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool srcHigh = static_cast<uint8_t>(it->second.reg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0) | (srcHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(it->second.reg) & 0x7) << 3) | 
                              (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Fetch true dynamic type from memory unless statically known
                    int32_t offset = it->second.stackOffset;
                    if (knownIntVars.count(node.name) > 0) {
                        emitXorReg(buf, result.typeReg);
                    } else if (knownFloatVars.count(node.name) > 0) {
                        emitMovImm64(buf, result.typeReg, 1);
                    } else {
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                        buf.emit8(0x8B);
                        buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(offset + 8));
                    }
                } else {
                    int32_t offset = it->second.stackOffset;
                    
                    // Load Value
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(offset));
                    
                    // Load Type
                    if (knownIntVars.count(node.name) > 0) {
                        emitXorReg(buf, result.typeReg);
                    } else if (knownFloatVars.count(node.name) > 0) {
                        emitMovImm64(buf, result.typeReg, 1);
                    } else {
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                        buf.emit8(0x8B);
                        buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(offset + 8));
                    }
                }
            return result;
        }
        
        case NodeType::BINARY_OP: {
            // Fuse (dividend / divisor + dividend % divisor) into one signed
            // divide when operands are simple and the divisor is known positive.
            if (!disableOptimizations && node.binaryOp == BinaryOp::ADD &&
                node.left != INVALID_NODE && node.right != INVALID_NODE) {
                const ASTNode& ln = ast.get(node.left);
                const ASTNode& rn = ast.get(node.right);
                if (ln.type == NodeType::BINARY_OP && rn.type == NodeType::BINARY_OP &&
                    ((ln.binaryOp == BinaryOp::DIV && rn.binaryOp == BinaryOp::MOD) ||
                     (ln.binaryOp == BinaryOp::MOD && rn.binaryOp == BinaryOp::DIV))) {
                    const ASTNode& divNode = ln.binaryOp == BinaryOp::DIV ? ln : rn;
                    const ASTNode& modNode = ln.binaryOp == BinaryOp::MOD ? ln : rn;
                    auto sameSimple = [&](NodeIndex a, NodeIndex b) {
                        if (a == INVALID_NODE || b == INVALID_NODE) return false;
                        const ASTNode& na = ast.get(a);
                        const ASTNode& nb = ast.get(b);
                        if (na.type != nb.type) return false;
                        if (na.type == NodeType::IDENTIFIER) return na.name == nb.name;
                        if (na.type == NodeType::LITERAL_INT) {
                            return std::get<int64_t>(na.literal.data) ==
                                   std::get<int64_t>(nb.literal.data);
                        }
                        return false;
                    };
                    if (sameSimple(divNode.left, modNode.left) &&
                        sameSimple(divNode.right, modNode.right) &&
                        isStaticInt(ast, divNode.left) && isStaticInt(ast, divNode.right) &&
                        isStaticPositive(ast, divNode.right)) {
                        JITValue lhsVal = compileExpr(ast, divNode.left);
                        JITValue rhsVal = compileExpr(ast, divNode.right);
                        X64Reg outReg = lhsVal.valueReg;
                        X64Reg rhsReg = rhsVal.valueReg;
                        if (lhsVal.typeReg != X64Reg::RSP && lhsVal.typeReg != outReg) freeReg(lhsVal.typeReg);
                        if (rhsVal.typeReg != X64Reg::RSP && rhsVal.typeReg != rhsReg) freeReg(rhsVal.typeReg);
                        emitCheckedIntDivMod(buf, outReg, rhsReg, false, regInUse, true, true);
                        if (rhsReg != outReg) freeReg(rhsReg);
                        JITValue result;
                        result.valueReg = outReg;
                        result.typeReg = allocateReg();
                        emitXorReg(buf, result.typeReg);
                        return result;
                    }
                }
            }
            // Constant Folding Optimization
            const ASTNode& lNodeFold = ast.get(node.left);
            const ASTNode& rNodeFold = ast.get(node.right);
            
            if (!disableOptimizations && lNodeFold.type == NodeType::LITERAL_INT && rNodeFold.type == NodeType::LITERAL_INT) {
                int64_t leftVal = std::get<int64_t>(lNodeFold.literal.data);
                int64_t rightVal = std::get<int64_t>(rNodeFold.literal.data);
                int64_t resFold = 0;
                bool folded = true;

                switch (node.binaryOp) {
                    case BinaryOp::ADD: resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) + static_cast<uint64_t>(rightVal)); break;
                    case BinaryOp::SUB: resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) - static_cast<uint64_t>(rightVal)); break;
                    case BinaryOp::MUL: resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) * static_cast<uint64_t>(rightVal)); break;
                    case BinaryOp::DIV: if (rightVal != 0 && !(leftVal == (-9223372036854775807LL - 1) && rightVal == -1)) resFold = leftVal / rightVal; else folded = false; break;
                    case BinaryOp::MOD: if (rightVal != 0 && !(leftVal == (-9223372036854775807LL - 1) && rightVal == -1)) resFold = leftVal % rightVal; else folded = false; break;
                    case BinaryOp::EQ:  resFold = (leftVal == rightVal); break;
                    case BinaryOp::NEQ: resFold = (leftVal != rightVal); break;
                    case BinaryOp::LT:  resFold = (leftVal < rightVal); break;
                    case BinaryOp::LTE: resFold = (leftVal <= rightVal); break;
                    case BinaryOp::GT:  resFold = (leftVal > rightVal); break;
                    case BinaryOp::GTE: resFold = (leftVal >= rightVal); break;
                    case BinaryOp::BIT_AND: resFold = leftVal & rightVal; break;
                    case BinaryOp::BIT_OR:  resFold = leftVal | rightVal; break;
                    case BinaryOp::BIT_XOR: resFold = leftVal ^ rightVal; break;
                    case BinaryOp::SHL:     resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) << (rightVal & 63)); break;
                    case BinaryOp::SHR:     resFold = static_cast<int64_t>(static_cast<uint64_t>(leftVal) >> (rightVal & 63)); break;
                    default: folded = false; break;
                }

                if (folded) {
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    
                    bool vh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (vh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(resFold);

                    bool th = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (th ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int
                    return result;
                }
            }

            // Float Constant Folding
            if (!disableOptimizations && lNodeFold.type == NodeType::LITERAL_FLOAT && rNodeFold.type == NodeType::LITERAL_FLOAT) {
                double leftVal = std::get<double>(lNodeFold.literal.data);
                double rightVal = std::get<double>(rNodeFold.literal.data);
                double resFold = 0.0;
                bool folded = true;

                switch (node.binaryOp) {
                    case BinaryOp::ADD: resFold = leftVal + rightVal; break;
                    case BinaryOp::SUB: resFold = leftVal - rightVal; break;
                    case BinaryOp::MUL: resFold = leftVal * rightVal; break;
                    case BinaryOp::DIV: if (rightVal != 0.0) resFold = leftVal / rightVal; else folded = false; break;
                    default: folded = false; break;
                }

                if (folded) {
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();

                    uint64_t bits;
                    std::memcpy(&bits, &resFold, sizeof(bits));

                    bool vh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (vh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(bits);

                    bool th = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (th ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1); // Float type tag
                    return result;
                }
            }

            if (node.binaryOp == BinaryOp::AND || node.binaryOp == BinaryOp::OR) {
                bool isAnd = (node.binaryOp == BinaryOp::AND);
                int32_t resSlot = allocateStackSlot();

                auto emitTruthyTest = [&](JITValue& val) {
                    bool vHi = static_cast<uint8_t>(val.valueReg) >= 8;
                    bool tHi = static_cast<uint8_t>(val.typeReg) >= 8;
                    uint8_t vCode = static_cast<uint8_t>(val.valueReg) & 0x7;
                    uint8_t tCode = static_cast<uint8_t>(val.typeReg) & 0x7;

                    // nil (type == 5) is always falsy
                    buf.emit8(0x48 | (tHi ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | tCode);
                    buf.emit8(5);
                    buf.emit8(0x75); size_t notNilPatch = buf.getOffset(); buf.emit8(0);
                    emitXorReg(buf, val.valueReg);
                    buf.patch8(notNilPatch, static_cast<uint8_t>(buf.getOffset() - (notNilPatch + 1)));

                    // Float (type == 1): shift left 1 to treat -0.0 symmetrically with +0.0
                    buf.emit8(0x48 | (tHi ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | tCode);
                    buf.emit8(1);
                    buf.emit8(0x75); size_t notFloatPatch = buf.getOffset(); buf.emit8(0);
                    buf.emit8(0x48 | (vHi ? 0x04 : 0) | (tHi ? 0x01 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC0 | (vCode << 3) | tCode);
                    buf.emit8(0x48 | (tHi ? 0x01 : 0));
                    buf.emit8(0xD1);
                    buf.emit8(0xE0 | tCode);
                    buf.emit8(0x48 | (tHi ? 0x04 : 0) | (vHi ? 0x01 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC0 | (tCode << 3) | vCode);
                    buf.patch8(notFloatPatch, static_cast<uint8_t>(buf.getOffset() - (notFloatPatch + 1)));

                    // test val.valueReg, val.valueReg
                    buf.emit8(0x48 | (vHi ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | (vCode << 3) | vCode);
                };

                JITValue left = compileExpr(ast, node.left);
                emitTruthyTest(left);
                freeReg(left.valueReg);
                freeReg(left.typeReg);

                buf.emit8(0x0F); buf.emit8(isAnd ? 0x84 : 0x85);
                size_t scJumpPatch = buf.getOffset();
                buf.emit32(0);

                JITValue right = compileExpr(ast, node.right);
                emitTruthyTest(right);
                bool rvHi = static_cast<uint8_t>(right.valueReg) >= 8;
                uint8_t rvCode = static_cast<uint8_t>(right.valueReg) & 0x7;
                buf.emit8(0x40 | (rvHi ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0x95); buf.emit8(0xC0 | rvCode); // setnz right8
                buf.emit8(0x48 | (rvHi ? 0x05 : 0));
                buf.emit8(0x0F); buf.emit8(0xB6); buf.emit8(0xC0 | (rvCode << 3) | rvCode);
                buf.emit8(0x48 | (rvHi ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | (rvCode << 3));
                buf.emit32(static_cast<uint32_t>(resSlot));
                freeReg(right.valueReg);
                freeReg(right.typeReg);

                buf.emit8(0xE9);
                size_t doneJumpPatch = buf.getOffset();
                buf.emit32(0);

                size_t scTarget = buf.getOffset();
                buf.patch32(scJumpPatch, static_cast<uint32_t>(scTarget - (scJumpPatch + 4)));
                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                buf.emit32(static_cast<uint32_t>(resSlot));
                buf.emit32(isAnd ? 0 : 1);

                size_t doneTarget = buf.getOffset();
                buf.patch32(doneJumpPatch, static_cast<uint32_t>(doneTarget - (doneJumpPatch + 4)));

                JITValue result;
                result.valueReg = allocateReg();
                result.typeReg = allocateReg();
                bool resHi = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (resHi ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(resSlot));
                emitXorReg(buf, result.typeReg);
                return result;
            }

            if (node.binaryOp == BinaryOp::MOD && node.left != INVALID_NODE &&
                node.right != INVALID_NODE && !disableOptimizations) {
                const ASTNode& modRight = ast.get(node.right);
                const ASTNode& modLeft = ast.get(node.left);
                if (modRight.type == NodeType::LITERAL_INT && modLeft.type == NodeType::CALL &&
                    modLeft.left != INVALID_NODE && modLeft.children.size() == 1) {
                    int64_t divisor = std::get<int64_t>(modRight.literal.data);
                    const ASTNode& calleeNode = ast.get(modLeft.left);
                    const ASTNode& argNode = ast.get(modLeft.children[0]);
                    bool allCallerSavedFree = true;
                    static const X64Reg kFusedCallerSaved[] = {
                        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                    };
                    for (X64Reg r : kFusedCallerSaved) {
                        if (regInUse[static_cast<int>(r)] || regPinned[static_cast<int>(r)]) {
                            allCallerSavedFree = false;
                            break;
                        }
                    }
                    const uint64_t du = static_cast<uint64_t>(divisor);
                    bool nonPowerOfTwo = divisor > 1 && divisor <= 2147483647LL &&
                                         (du & (du - 1)) != 0;
                    if (nonPowerOfTwo && allCallerSavedFree &&
                        calleeNode.type == NodeType::IDENTIFIER && calleeNode.name == "int" &&
                        argNode.type == NodeType::IDENTIFIER &&
                        knownFloatVars.count(argNode.name) > 0 &&
                        knownIntVars.count(argNode.name) == 0) {
                        auto fvIt = variables.find(argNode.name);
                        if (fvIt != variables.end() && !fvIt->second.isRegister &&
                            !fvIt->second.isXMMRegister) {
                            CodeBuffer& fbuf = codegen.getCode();
                            X64Reg resultVal = allocateReg();
                            X64Reg resultType = allocateReg();
                            X64Reg scratch = allocateReg();
                            if (resultVal == X64Reg::RAX && resultType == X64Reg::RCX &&
                                scratch == X64Reg::RDX) {
                                int32_t fvOffset = fvIt->second.stackOffset;
                                fbuf.emit8(0xF2); fbuf.emit8(0x0F); fbuf.emit8(0x10);
                                fbuf.emit8(0x85); fbuf.emit32(static_cast<uint32_t>(fvOffset));
                                fbuf.emit8(0xF2); fbuf.emit8(0x48); fbuf.emit8(0x0F); fbuf.emit8(0x2C);
                                fbuf.emit8(0xC0);
                                fbuf.emit8(0x48); fbuf.emit8(0x85); fbuf.emit8(0xC0);
                                fbuf.emit8(0x0F); fbuf.emit8(0x88);
                                size_t slowPatch = fbuf.getOffset(); fbuf.emit32(0);
                                fbuf.emit8(0x48); fbuf.emit8(0x89); fbuf.emit8(0xC1);
                                int shift = 63 - __builtin_clzll(du);
                                unsigned __int128 numerator = static_cast<unsigned __int128>(1) << (64 + shift);
                                uint64_t magic = static_cast<uint64_t>(numerator / du + 1);
                                emitLoadImm32Or64(fbuf, X64Reg::RDX, magic);
                                fbuf.emit8(0x48); fbuf.emit8(0xF7); fbuf.emit8(0xE2);
                                fbuf.emit8(0x48); fbuf.emit8(0xC1); fbuf.emit8(0xEA);
                                fbuf.emit8(static_cast<uint8_t>(shift));
                                fbuf.emit8(0x48); fbuf.emit8(0x69); fbuf.emit8(0xD2);
                                fbuf.emit32(static_cast<uint32_t>(du));
                                fbuf.emit8(0x48); fbuf.emit8(0x29); fbuf.emit8(0xD1);
                                fbuf.emit8(0x48); fbuf.emit8(0x89); fbuf.emit8(0xC8);
                                fbuf.emit8(0x31); fbuf.emit8(0xC9);
                                fbuf.emit8(0xE9);
                                size_t donePatch = fbuf.getOffset(); fbuf.emit32(0);
                                size_t slowStart = fbuf.getOffset();
                                fbuf.patch32(slowPatch, static_cast<uint32_t>(slowStart - (slowPatch + 4)));
                                fbuf.emit8(0x48); fbuf.emit8(0x8B); fbuf.emit8(0xBD);
                                fbuf.emit32(static_cast<uint32_t>(fvOffset));
                                fbuf.emit8(0xBE);
                                fbuf.emit32(static_cast<uint32_t>(divisor));
                                fbuf.emit8(0x48); fbuf.emit8(0x83); fbuf.emit8(0xEC); fbuf.emit8(0x08);
                                emitCallAddress(fbuf, reinterpret_cast<uint64_t>(jit_float_to_int_mod));
                                fbuf.emit8(0x48); fbuf.emit8(0x83); fbuf.emit8(0xC4); fbuf.emit8(0x08);
                                fbuf.emit8(0x31); fbuf.emit8(0xC9);
                                size_t doneStart = fbuf.getOffset();
                                fbuf.patch32(donePatch, static_cast<uint32_t>(doneStart - (donePatch + 4)));
                                freeReg(scratch);
                                JITValue fusedResult;
                                fusedResult.valueReg = resultVal;
                                fusedResult.typeReg = resultType;
                                return fusedResult;
                            }
                            freeReg(scratch);
                            freeReg(resultType);
                            freeReg(resultVal);
                        }
                    }
                }
            }
            JITValue left = compileExpr(ast, node.left);
            JITValue right = {X64Reg::RAX, X64Reg::RAX}; // Initialize to silence warning
            bool rightIsImm = false;
            int64_t immVal = 0;
            const ASTNode& rNode = ast.get(node.right);
            
            // Check for immediate candidate (INT literal fitting 32-bit signed)
            // DIV/MOD with a safe positive literal uses inline strength reduction.
            bool isSupportedOp = (node.binaryOp != BinaryOp::AND && node.binaryOp != BinaryOp::OR);
            if (isSupportedOp && rNode.type == NodeType::LITERAL_INT) {
                 int64_t v = std::get<int64_t>(rNode.literal.data);
                 if (node.binaryOp == BinaryOp::SHL || node.binaryOp == BinaryOp::SHR) {
                     if (v >= 0 && v <= 63) {
                         rightIsImm = true;
                         immVal = v;
                     }
                 } else if (node.binaryOp == BinaryOp::DIV || node.binaryOp == BinaryOp::MOD) {
                     if (v > 0 && v <= 2147483647LL) {
                         rightIsImm = true;
                         immVal = v;
                     }
                 } else if (v >= -2147483648LL && v <= 2147483647LL) {
                     rightIsImm = true;
                     immVal = v;
                 }
            }
            
            if (!rightIsImm) {
                auto isInlineLiteralIndex = [&](const ASTNode& n) {
                    if (n.type != NodeType::INDEX_ACCESS || n.left == INVALID_NODE ||
                        n.right == INVALID_NODE) return false;
                    const ASTNode& ln = ast.get(n.left);
                    if (ln.type != NodeType::IDENTIFIER || inlineArrays.count(ln.name) == 0) return false;
                    return ast.get(n.right).type == NodeType::LITERAL_INT;
                };
                // Check if right subtree has function calls that could clobber caller-saved registers
                bool rightHasCalls = false;
                std::vector<NodeIndex> checkStack = {node.right};
                while (!checkStack.empty()) {
                    NodeIndex cur = checkStack.back();
                    checkStack.pop_back();
                    if (cur == INVALID_NODE) continue;
                    const ASTNode& n = ast.get(cur);
                    bool inlineIndex = isInlineLiteralIndex(n);
                    if (!inlineIndex && (n.type == NodeType::CALL ||
                        n.type == NodeType::INDEX_ACCESS ||
                        n.type == NodeType::INDEX_ASSIGN ||
                        n.type == NodeType::MEMBER_ACCESS ||
                        n.type == NodeType::ARRAY_LITERAL ||
                        n.type == NodeType::MAP_LITERAL ||
                        n.type == NodeType::STRUCT_INIT ||
                        n.type == NodeType::AWAIT_EXPR)) {
                        rightHasCalls = true;
                        break;
                    }
                    if (inlineIndex) continue;
                    if (n.left != INVALID_NODE) checkStack.push_back(n.left);
                    if (n.right != INVALID_NODE) checkStack.push_back(n.right);
                    if (n.extra != INVALID_NODE) checkStack.push_back(n.extra);
                    for (NodeIndex ch : n.children) checkStack.push_back(ch);
                }

                int freeRegs = 0;
                for (int r = 0; r < 16; ++r) {
                    if (!regInUse[r]) freeRegs++;
                }
                bool rightInlineIndex = isInlineLiteralIndex(rNode);
                std::function<int(NodeIndex, int)> estimateRightRegs = [&](NodeIndex eidx, int depth) -> int {
                    if (eidx == INVALID_NODE || eidx >= ast.size() || depth > 24) return 64;
                    const ASTNode& en = ast.get(eidx);
                    switch (en.type) {
                        case NodeType::LITERAL_INT:
                        case NodeType::LITERAL_FLOAT:
                        case NodeType::LITERAL_BOOL:
                        case NodeType::LITERAL_NIL:
                            return 1;
                        case NodeType::IDENTIFIER:
                            return 2;
                        case NodeType::UNARY_OP:
                            return estimateRightRegs(en.left, depth + 1);
                        case NodeType::BINARY_OP: {
                            if (en.left == INVALID_NODE || en.right == INVALID_NODE) return 64;
                            int l = estimateRightRegs(en.left, depth + 1);
                            int r = estimateRightRegs(en.right, depth + 1);
                            if (l >= 64 || r >= 64) return 64;
                            int v = std::max(l, 2 + r);
                            return v > 64 ? 64 : v;
                        }
                        case NodeType::INDEX_ACCESS: {
                            if (isInlineLiteralIndex(en)) return std::max(3, estimateRightRegs(en.right, depth + 1));
                            if (en.left != INVALID_NODE) {
                                const ASTNode& base = ast.get(en.left);
                                if (base.type == NodeType::IDENTIFIER &&
                                    (knownIntArrayVars.count(base.name) > 0 ||
                                     knownPackedIntArrayVars.count(base.name) > 0)) {
                                    return std::max(3, estimateRightRegs(en.right, depth + 1));
                                }
                            }
                            return 64;
                        }
                        default:
                            return 64;
                    }
                };
                int rightEstimate = estimateRightRegs(node.right, 0);
                bool rightIsComplex = (rightHasCalls || freeRegs < rightEstimate);

                if (rightHasCalls || rightIsComplex) {
                    int32_t savedLeftValSlot = allocateStackSlot();
                    int32_t savedLeftTypeSlot = allocateStackSlot();
                    
                    // mov [rbp + savedLeftValSlot], left.valueReg
                    bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                    buf.emit8(0x48 | (lValHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftValSlot));
                    
                    // mov [rbp + savedLeftTypeSlot], left.typeReg
                    bool lTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
                    buf.emit8(0x48 | (lTypeHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftTypeSlot));
                    
                    freeReg(left.valueReg);
                    freeReg(left.typeReg);

                    right = compileExpr(ast, node.right);

                    left.valueReg = allocateReg();
                    left.typeReg = allocateReg();
                    
                    // mov left.valueReg, [rbp + savedLeftValSlot]
                    bool reValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                    buf.emit8(0x48 | (reValHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftValSlot));
                    
                    // mov left.typeReg, [rbp + savedLeftTypeSlot]
                    bool reTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
                    buf.emit8(0x48 | (reTypeHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(left.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(savedLeftTypeSlot));
                } else {
                    right = compileExpr(ast, node.right);
                }
            }
            
            // Allocate register for results - OPTIMIZATION: Reuse left as result
            JITValue result;
            result.valueReg = left.valueReg;
            result.typeReg = left.typeReg;
            
            bool isBitwiseOp = (node.binaryOp == BinaryOp::BIT_AND ||
                                node.binaryOp == BinaryOp::BIT_OR  ||
                                node.binaryOp == BinaryOp::BIT_XOR ||
                                node.binaryOp == BinaryOp::SHL     ||
                                node.binaryOp == BinaryOp::SHR);
            bool isLogicalOrBitwise = isBitwiseOp ||
                                      node.binaryOp == BinaryOp::AND ||
                                      node.binaryOp == BinaryOp::OR;

            // Static type inference: skip runtime type dispatch for pure-int operations
            bool staticIntPath = isStaticInt(ast, node.left) && 
                                 (rightIsImm || isStaticInt(ast, node.right));
            
            // Static float inference: skip runtime dispatch for pure-float operations
            bool staticFloatPath = !isLogicalOrBitwise && !staticIntPath && isStaticFloat(ast, node.left) &&
                                   (isStaticFloat(ast, node.right) || isStaticInt(ast, node.right));
            
            std::vector<size_t> floatJumpPatches;
            std::vector<size_t> strJumpPatches;
            bool lTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
            
            if (!staticIntPath && !staticFloatPath && !isLogicalOrBitwise) {
                if (node.binaryOp == BinaryOp::ADD) {
                    // Check if left is string (Type 4)
                    buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                    buf.emit8(0x04);
                    buf.emit8(0x0F); buf.emit8(0x84); // JE near
                    strJumpPatches.push_back(buf.getOffset());
                    buf.emit32(0);

                    if (!rightIsImm) {
                        bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                        buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                        buf.emit8(0x04);
                        buf.emit8(0x0F); buf.emit8(0x84); // JE near
                        strJumpPatches.push_back(buf.getOffset());
                        buf.emit32(0);
                    }
                }

                // Check if left is float (Type 1)
                buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                buf.emit8(0x01);
                buf.emit8(0x0F); buf.emit8(0x84); // JE near
                floatJumpPatches.push_back(buf.getOffset());
                buf.emit32(0);

                if (!rightIsImm) {
                    bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                    buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                    buf.emit8(0x01);
                    buf.emit8(0x0F); buf.emit8(0x84); // JE near
                    floatJumpPatches.push_back(buf.getOffset());
                    buf.emit32(0);
                }
            }
            
            // === INTEGER PATH (skipped when staticFloatPath) ===
            
            if (!staticFloatPath) {
            switch (node.binaryOp) {
                case BinaryOp::ADD: {
                    if (staticIntPath) {
                        // Optim 3: Skip string check for static int
                        if (rightIsImm) {
                            // Optim 5: Use INC for +1
                            if (immVal == 1) {
                                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                                buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                                buf.emit8(0xFF); // Group 5
                                buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // 0 = INC
                            } else {
                                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                                buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                                buf.emit8(0x81); // ADD r/m64, imm32
                                buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                                buf.emit32(static_cast<uint32_t>(immVal));
                            }
                        } else {
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                            buf.emit8(0x01);
                            buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        }
                    } else {
                        // Standard dynamic path - pure integer add when neither is string/float
                        if (rightIsImm) {
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0x81); // ADD r/m64, imm32
                            buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                            buf.emit32(static_cast<uint32_t>(immVal));
                        } else {
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                            buf.emit8(0x01);
                            buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        }

                        // Jump over string concat
                        buf.emit8(0xE9);
                        size_t jmpEndAdd = buf.getOffset();
                        buf.emit32(0);

                        // === STRING CONCAT TARGET ===
                        size_t strConcatStart = buf.getOffset();
                        for (size_t patch : strJumpPatches) {
                            int32_t offset = static_cast<int32_t>(strConcatStart - (patch + 4));
                            buf.patch32(patch, static_cast<uint32_t>(offset));
                        }
                        emitGCSafepoint();
                        const X64Reg callerSavedRegs[] = {
                            X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                            X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                        };
                        std::vector<X64Reg> savedOuter;
                        for (X64Reg r : callerSavedRegs) {
                            if (!regInUse[static_cast<int>(r)]) continue;
                            if (r == result.valueReg || r == result.typeReg) continue;
                            savedOuter.push_back(r);
                        }
                        for (X64Reg r : savedOuter) emitPushRegRaw(buf, r);
                        auto pushImm64Raw = [&](uint64_t v) {
                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08);
                            buf.emit8(0xC7); buf.emit8(0x04); buf.emit8(0x24);
                            buf.emit32(static_cast<uint32_t>(v & 0xFFFFFFFFull));
                            buf.emit8(0xC7); buf.emit8(0x44); buf.emit8(0x24); buf.emit8(0x04);
                            buf.emit32(static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFull));
                        };
                        bool concatStrInt = false;
                        bool concatIntStr = false;
                        if (!rightIsImm && node.left != INVALID_NODE && node.right != INVALID_NODE) {
                            const ASTNode& leftTextNode = ast.get(node.left);
                            const ASTNode& rightTextNode = ast.get(node.right);
                            if (leftTextNode.type == NodeType::LITERAL_STRING &&
                                isStaticInt(ast, node.right)) {
                                concatStrInt = true;
                            } else if (isStaticInt(ast, node.left) &&
                                       rightTextNode.type == NodeType::LITERAL_STRING) {
                                concatIntStr = true;
                            }
                        }
                        if (rightIsImm) pushImm64Raw(0);
                        else emitPushRegRaw(buf, right.typeReg);
                        if (rightIsImm) pushImm64Raw(static_cast<uint64_t>(immVal));
                        else emitPushRegRaw(buf, right.valueReg);
                        emitPushRegRaw(buf, result.typeReg);
                        emitPushRegRaw(buf, result.valueReg);
                        emitPopRegRaw(buf, X64Reg::RDI);
                        emitPopRegRaw(buf, X64Reg::RSI);
                        emitPopRegRaw(buf, X64Reg::RDX);
                        emitPopRegRaw(buf, X64Reg::RCX);
                        if (concatStrInt || concatIntStr) {
                            emitMovRegRegRaw(buf, X64Reg::RSI, X64Reg::RDX);
                        }
                        buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                        uint64_t concatHelper = reinterpret_cast<uint64_t>(jit_string_concat_dynamic);
                        if (concatStrInt) concatHelper = reinterpret_cast<uint64_t>(jit_string_concat_str_int);
                        else if (concatIntStr) concatHelper = reinterpret_cast<uint64_t>(jit_string_concat_int_str);
                        emitCallAddress(buf, concatHelper);
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
                        emitMovRegRegRaw(buf, result.valueReg, X64Reg::RAX);
                        emitMovImm64(buf, result.typeReg, 4);
                        for (auto it = savedOuter.rbegin(); it != savedOuter.rend(); ++it) {
                            emitPopRegRaw(buf, *it);
                        }

                        // Patch jmpEndAdd to here
                        size_t endAddTarget = buf.getOffset();
                        buf.patch32(jmpEndAdd, static_cast<uint32_t>(endAddTarget - (jmpEndAdd + 4)));
                    }
                    break;
                }
                case BinaryOp::SUB:
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                         // Optim 5b: Use DEC for -1
                         if (staticIntPath && immVal == 1) {
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xFF); // Group 5
                            buf.emit8(0xC8 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // 1 = DEC
                         } else {
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0x81); // SUB r/m64, imm32 (Group 1 /5)
                            buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                            buf.emit32(static_cast<uint32_t>(immVal));
                         }
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x29); // SUB r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) |
                                          (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::MUL:
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x69); // IMUL r64, r/m64, imm32
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (rValHigh ? 0x01 : 0));
                        buf.emit8(0x0F);
                        buf.emit8(0xAF); // IMUL r64, r/m64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::LT:
                case BinaryOp::GT:
                case BinaryOp::LTE:
                case BinaryOp::GTE: {
                     // Comparison code (cmp + setcc + movzx)
                     bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                     if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                     } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39); // CMP r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                     }
                     
                     // setcc al
                     uint8_t setcc = 0;
                     switch (node.binaryOp) {
                         case BinaryOp::LT: setcc = 0x9C; break; // setl (signed)
                         case BinaryOp::GT: setcc = 0x9F; break; // setg
                         case BinaryOp::LTE: setcc = 0x9E; break; // setle
                         case BinaryOp::GTE: setcc = 0x9D; break; // setge
                         default: break;
                     }
                     buf.emit8(0x40 | (resHigh ? 0x01 : 0));
                     buf.emit8(0x0F);
                     buf.emit8(setcc);
                     buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                     
                     // movzx result, result (low 8-bit to 64-bit)
                     buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                     buf.emit8(0x0F);
                     buf.emit8(0xB6);
                     buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));

                     emitXorReg(buf, result.typeReg);
                     break;
                }
                case BinaryOp::EQ:
                case BinaryOp::NEQ: {
                     bool isEq = (node.binaryOp == BinaryOp::EQ);
                     bool resValHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                     bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;

                     if (staticIntPath) {
                         // Fast path for static integers
                         if (rightIsImm) {
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x81); // CMP r/m64, imm32
                             buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(static_cast<uint32_t>(immVal));
                         } else {
                             bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                             buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x39); // CMP r/m64, r64
                             buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         }
                         buf.emit8(0x40 | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(isEq ? 0x94 : 0x95); // sete / setne
                         buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         
                         buf.emit8(0x48 | (resValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(0xB6);
                         buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                     } else {
                         // Dynamic path: check if either operand is String (Type 4)
                         buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                         buf.emit8(0x83);
                         buf.emit8(0xF8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                         buf.emit8(0x04);
                         buf.emit8(0x74); // je isString
                         size_t jeLeftStr = buf.getOffset();
                         buf.emit8(0x00);

                         size_t jeRightStr = 0;
                         if (!rightIsImm) {
                             bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                             buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                             buf.emit8(0x83);
                             buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                             buf.emit8(0x04);
                             buf.emit8(0x74); // je isString
                             jeRightStr = buf.getOffset();
                             buf.emit8(0x00);
                         }

                         // Standard integer/pointer comparison
                         if (rightIsImm) {
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x81); // CMP r/m64, imm32
                             buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(static_cast<uint32_t>(immVal));
                         } else {
                             bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                             buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                             buf.emit8(0x39); // CMP r/m64, r64
                             buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         }
                         buf.emit8(0x40 | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(isEq ? 0x94 : 0x95); // sete / setne
                         buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         
                         buf.emit8(0x48 | (resValHigh ? 0x04 : 0) | (resValHigh ? 0x01 : 0));
                         buf.emit8(0x0F);
                         buf.emit8(0xB6);
                         buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));

                         buf.emit8(0xE9); // jmp doneEq
                         size_t jmpDoneEq = buf.getOffset();
                         buf.emit32(0);

                         // === STRING EQUALITY PATH ===
                         size_t isStringPos = buf.getOffset();
                         buf.patch8(jeLeftStr, static_cast<uint8_t>(isStringPos - (jeLeftStr + 1)));
                         if (!rightIsImm) {
                             buf.patch8(jeRightStr, static_cast<uint8_t>(isStringPos - (jeRightStr + 1)));
                         }

                         if (rightIsImm) {
                             // String compared with int literal: always false (or true if NEQ)
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0xC7);
                             buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(isEq ? 0 : 1);
                         } else {
                             // Check if both are strings: cmp left.typeReg, right.typeReg
                             bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                             buf.emit8(0x48 | (rTypeHigh ? 0x04 : 0) | (resTypeHigh ? 0x01 : 0));
                             buf.emit8(0x39);
                             buf.emit8(0xC0 | ((static_cast<uint8_t>(right.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(result.typeReg) & 0x7));
                             
                             buf.emit8(0x74); // je typesMatch
                             size_t jeTypesMatch = buf.getOffset();
                             buf.emit8(0x00);

                             // Types mismatch: EQ -> 0, NEQ -> 1
                             buf.emit8(0x48 | (resValHigh ? 0x01 : 0));
                             buf.emit8(0xC7);
                             buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                             buf.emit32(isEq ? 0 : 1);

                             buf.emit8(0xEB); // jmp afterStrCall
                             size_t jmpAfterStrCall = buf.getOffset();
                             buf.emit8(0x00);

                             // typesMatch:
                             size_t typesMatchPos = buf.getOffset();
                             buf.patch8(jeTypesMatch, static_cast<uint8_t>(typesMatchPos - (jeTypesMatch + 1)));

                             // Call jit_string_eq(result.valueReg, right.valueReg)
                             int32_t sRet = allocateStackSlot();
                             int32_t sVal1 = allocateStackSlot();
                             int32_t sVal2 = allocateStackSlot();

                             // Save val1 and val2
                             buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
                             buf.emit8(0x89);
                             buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                             buf.emit32(static_cast<uint32_t>(sVal1));

                             bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                             buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                             buf.emit8(0x89);
                             buf.emit8(0x85 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                             buf.emit32(static_cast<uint32_t>(sVal2));

                             // Save caller-saved registers
                             buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                             buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                             buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                             buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                             // Load rdi = sVal1, rsi = sVal2
                             buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                             buf.emit32(static_cast<uint32_t>(sVal1));
                             buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                             buf.emit32(static_cast<uint32_t>(sVal2));

                             // Align stack for CALL
                             buf.emit8(0x53); // push rbx
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                             buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                              emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_eq));

                             // Restore stack
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                             buf.emit8(0x5B); // pop rbx

                             if (!isEq) {
                                 // xor eax, 1
                                 buf.emit8(0x83); buf.emit8(0xF0); buf.emit8(0x01);
                             }

                             // Save RAX to sRet
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                             buf.emit32(static_cast<uint32_t>(sRet));

                             // Restore caller-saved registers
                             buf.emit8(0x41); buf.emit8(0x5B); // pop r11
                             buf.emit8(0x41); buf.emit8(0x5A); // pop r10
                             buf.emit8(0x41); buf.emit8(0x59); // pop r9
                             buf.emit8(0x41); buf.emit8(0x58); // pop r8
                             buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
                             buf.emit8(0x5A); // pop rdx
                             buf.emit8(0x59); // pop rcx
                             buf.emit8(0x58); // pop rax

                             // Load result into result.valueReg
                             buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
                             buf.emit8(0x8B);
                             buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                             buf.emit32(static_cast<uint32_t>(sRet));

                             size_t afterStrCallPos = buf.getOffset();
                             buf.patch8(jmpAfterStrCall, static_cast<uint8_t>(afterStrCallPos - (jmpAfterStrCall + 1)));
                         }

                         size_t doneEqPos = buf.getOffset();
                         buf.patch32(jmpDoneEq, static_cast<uint32_t>(doneEqPos - (jmpDoneEq + 4)));
                     }

                     emitXorReg(buf, result.typeReg);
                     break;
                }
                case BinaryOp::DIV: {
                    if (rightIsImm && immVal > 0) {
                        emitConstIntDivMod(buf, result, immVal, false, regInUse,
                                           isStaticNonNegative(ast, node.left));
                    } else {
                        emitCheckedIntDivMod(buf, result.valueReg, right.valueReg, false, regInUse,
                                             isStaticPositive(ast, node.right));
                    }
                    break;
                }
                case BinaryOp::MOD: {
                    if (rightIsImm && immVal > 0) {
                        emitConstIntDivMod(buf, result, immVal, true, regInUse,
                                           isStaticNonNegative(ast, node.left));
                    } else {
                        emitCheckedIntDivMod(buf, result.valueReg, right.valueReg, true, regInUse,
                                             isStaticPositive(ast, node.right));
                    }
                    break;
                }
                case BinaryOp::AND: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // false:
                    size_t falseTarget = buf.getOffset();
                    buf.patch32(jz1, static_cast<uint32_t>(falseTarget - (jz1 + 4)));
                    buf.patch32(jz2, static_cast<uint32_t>(falseTarget - (jz2 + 4)));
                    
                    // xor result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::OR: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // xor result, result (false)
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // true:
                    size_t trueTarget = buf.getOffset();
                    buf.patch32(jnz1, static_cast<uint32_t>(trueTarget - (jnz1 + 4)));
                    buf.patch32(jnz2, static_cast<uint32_t>(trueTarget - (jnz2 + 4)));
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::BIT_AND: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // AND r/m64, imm32
                        buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x21); // AND r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                }
                case BinaryOp::BIT_OR: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // OR r/m64, imm32
                        buf.emit8(0xC8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x09); // OR r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                }
                case BinaryOp::BIT_XOR: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // XOR r/m64, imm32
                        buf.emit8(0xF0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x31); // XOR r/m64, r64
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                }
                case BinaryOp::SHL: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0xC1); // SHL r/m64, imm8
                        buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit8(static_cast<uint8_t>(immVal & 0x3F));
                    } else {
                        if (result.valueReg == X64Reg::RCX) {
                            buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            buf.emit8(0x48); buf.emit8(0xD3); buf.emit8(0x24); buf.emit8(0x24); // shl qword ptr [rsp], cl
                            buf.emit8(0x59); // pop rcx
                        } else if (right.valueReg == X64Reg::RCX) {
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shl result, cl
                        } else {
                            bool needSaveRcx = regInUse[static_cast<int>(X64Reg::RCX)];
                            if (needSaveRcx) buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shl result, cl
                            if (needSaveRcx) buf.emit8(0x59); // pop rcx
                        }
                    }
                    break;
                }
                case BinaryOp::SHR: {
                    if (rightIsImm) {
                        bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0xC1); // SHR r/m64, imm8
                        buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit8(static_cast<uint8_t>(immVal & 0x3F));
                    } else {
                        if (result.valueReg == X64Reg::RCX) {
                            buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            buf.emit8(0x48); buf.emit8(0xD3); buf.emit8(0x2C); buf.emit8(0x24); // shr qword ptr [rsp], cl
                            buf.emit8(0x59); // pop rcx
                        } else if (right.valueReg == X64Reg::RCX) {
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shr result, cl
                        } else {
                            bool needSaveRcx = regInUse[static_cast<int>(X64Reg::RCX)];
                            if (needSaveRcx) buf.emit8(0x51); // push rcx
                            bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                            buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right.valueReg
                            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xD3);
                            buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // shr result, cl
                            if (needSaveRcx) buf.emit8(0x59); // pop rcx
                        }
                    }
                    break;
                }
                default: break;
            }

            if (staticIntPath || isLogicalOrBitwise) {
                emitXorReg(buf, result.typeReg);
            }
            } // end if (!staticFloatPath)
            
            if (staticFloatPath) {
                // Emit direct XMM operations without any type-check dispatch.
                bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                
                // movq xmm0, left.valueReg
                buf.emit8(0x66);
                buf.emit8(0x48 | (lValHigh ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0x6E);
                buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
                
                if (!rightIsImm) {
                    bool rValHigh2 = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // Check if right operand is int (needs conversion)
                    bool rightIsIntType = isStaticInt(ast, node.right);
                    if (rightIsIntType) {
                        // cvtsi2sd xmm1, right.valueReg
                        buf.emit8(0xF2);
                        buf.emit8(0x48 | (rValHigh2 ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x2A);
                        buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    } else {
                        // movq xmm1, right.valueReg
                        buf.emit8(0x66);
                        buf.emit8(0x48 | (rValHigh2 ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x6E);
                        buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    }
                } else {
                    // Immediate int -> convert to double in XMM1
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(immVal));
                    
                    buf.emit8(0xF2);
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0x2A);
                    buf.emit8(0xC8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                }
                
                // Perform float operation
                bool isComparison = (node.binaryOp == BinaryOp::LT  || node.binaryOp == BinaryOp::GT  ||
                                     node.binaryOp == BinaryOp::LTE || node.binaryOp == BinaryOp::GTE ||
                                     node.binaryOp == BinaryOp::EQ  || node.binaryOp == BinaryOp::NEQ);
                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                if (isComparison) {
                    emitFloatComparison(buf, node.binaryOp, result.valueReg);
                    emitXorReg(buf, result.typeReg);
                } else {
                    switch (node.binaryOp) {
                        case BinaryOp::ADD: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58); buf.emit8(0xC1); break;
                        case BinaryOp::SUB: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5C); buf.emit8(0xC1); break;
                        case BinaryOp::MUL: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x59); buf.emit8(0xC1); break;
                        case BinaryOp::DIV: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5E); buf.emit8(0xC1); break;
                        default: break;
                    }
                    
                    // movq result.valueReg, xmm0
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0x7E);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Set type to FLOAT (1)
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                }
            }
            
            if (!staticIntPath && !staticFloatPath && !isLogicalOrBitwise) {
                // Jump over float path
                // jmp near end
                buf.emit8(0xE9);
                size_t jmpPatch = buf.getOffset();
                buf.emit32(0);
            
                // === FLOAT PATH ===
                size_t floatStart = buf.getOffset();
                for (size_t patch : floatJumpPatches) {
                    int32_t offset = static_cast<int32_t>(floatStart - (patch + 4));
                    buf.patch32(patch, static_cast<uint32_t>(offset));
                }

                // Runtime type guard: numeric operands are INT (0), FLOAT (1), or BOOL (2).
                // Anything else (STRING, ARRAY, MAP, NIL, STRUCT) skips the float path.
                bool lTypeHighG = static_cast<uint8_t>(left.typeReg) >= 8;
                buf.emit8(0x48 | (lTypeHighG ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                buf.emit8(0x02); // cmp typeReg, 2

                buf.emit8(0x0F); buf.emit8(0x87); // JA near (jump if type > 2)
                size_t jaIntPathPatch = buf.getOffset();
                buf.emit32(0);

                size_t jaRightIntPathPatch = 0;
                if (!rightIsImm) {
                    bool rTypeHighG = static_cast<uint8_t>(right.typeReg) >= 8;
                    buf.emit8(0x48 | (rTypeHighG ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                    buf.emit8(0x02);
                    buf.emit8(0x0F); buf.emit8(0x87);
                    jaRightIntPathPatch = buf.getOffset();
                    buf.emit32(0);
                }
                
                // Check Left Type: type 1 is float, types 0 and 2 convert as integer.
                bool lTypeHigh = static_cast<uint8_t>(left.typeReg) >= 8;
                buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
                buf.emit8(0x83); 
                buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
                buf.emit8(0x01);
                
                buf.emit8(0x74); // je is_float
                size_t l_jne = buf.getOffset();
                buf.emit8(0x00);
                
                // Left is Int -> Convert
                bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                buf.emit8(0xF2);
                buf.emit8(0x48 | (lValHigh ? 0x01 : 0)); // REX.W
                buf.emit8(0x0F);
                buf.emit8(0x2A); // cvtsi2sd xmm0, r/m64
                buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
                
                buf.emit8(0xEB); // jmp done_left
                size_t l_jmp = buf.getOffset();
                buf.emit8(0x00);
                
                // Left is Float (at l_jne)
                size_t l_float = buf.getOffset();
                buf.patch8(l_jne, static_cast<uint8_t>(l_float - (l_jne + 1)));
                
                buf.emit8(0x66);
                buf.emit8(0x48 | (lValHigh ? 0x01 : 0));
                buf.emit8(0x0F);
                buf.emit8(0x6E); // movq xmm0, r/m64
                buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
                
                size_t l_done = buf.getOffset();
                buf.patch8(l_jmp, static_cast<uint8_t>(l_done - (l_jmp + 1)));
                
                // Check Right Type / Load Right
                if (rightIsImm) {
                     // cvtsi2sd xmm1, imm32? No, load imm to reg then convert.
                     // But we pushed the imm logic earlier? No. 
                     // We need a scratch reg for imm if we don't have one. 
                     // Actually `typeScratch` is free now!
                     // But `typeScratch` was freed.
                     // We can use right.valueReg? NO, right.valueReg doesn't exist if rightIsImm.
                     // We can use result.typeReg as scratch? Yes, we will overwrite it anyway.
                     
                     // mov result.typeReg, imm
                     bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                     buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                     buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                     buf.emit64(static_cast<uint64_t>(immVal));
                     
                     // cvtsi2sd xmm1, typeReg
                     buf.emit8(0xF2);
                     buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                     buf.emit8(0x0F);
                     buf.emit8(0x2A);
                     buf.emit8(0xC8 | (static_cast<uint8_t>(result.typeReg) & 0x7)); // xmm1
                } else {
                    // Similar checks for Right: type 1 is float, types 0 and 2 convert as integer.
                    bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                    buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83); 
                    buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                    buf.emit8(0x01);
                    
                    buf.emit8(0x74); // je is_float
                    size_t r_jne = buf.getOffset();
                    buf.emit8(0x00);
                    
                    // Right is Int
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    buf.emit8(0xF2);
                    buf.emit8(0x48 | (rValHigh ? 0x01 : 0)); // REX.W
                    buf.emit8(0x0F);
                    buf.emit8(0x2A); // cvtsi2sd xmm1, r/m64
                    buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7)); // xmm1 (1<<3) = 8. C8.
                    
                    buf.emit8(0xEB); // jmp done_right
                    size_t r_jmp = buf.getOffset();
                    buf.emit8(0x00);
                    
                    // Right is Float
                    size_t r_float = buf.getOffset();
                    buf.patch8(r_jne, static_cast<uint8_t>(r_float - (r_jne + 1)));
                    
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (rValHigh ? 0x01 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0x6E); // movq xmm1, r/m64
                    buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    size_t r_done = buf.getOffset();
                    buf.patch8(r_jmp, static_cast<uint8_t>(r_done - (r_jmp + 1)));
                }
                
                // Do Float Op
                bool isComparison = (node.binaryOp == BinaryOp::LT  || node.binaryOp == BinaryOp::GT  ||
                                     node.binaryOp == BinaryOp::LTE || node.binaryOp == BinaryOp::GTE ||
                                     node.binaryOp == BinaryOp::EQ  || node.binaryOp == BinaryOp::NEQ);
                bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                if (isComparison) {
                    emitFloatComparison(buf, node.binaryOp, result.valueReg);
                    emitXorReg(buf, result.typeReg);
                } else {
                    switch(node.binaryOp) {
                        case BinaryOp::ADD: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58); buf.emit8(0xC1); // addsd xmm0, xmm1
                            break;
                        case BinaryOp::SUB: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5C); buf.emit8(0xC1); // subsd xmm0, xmm1
                            break;
                        case BinaryOp::MUL: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x59); buf.emit8(0xC1); // mulsd xmm0, xmm1
                            break;
                        case BinaryOp::DIV: 
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5E); buf.emit8(0xC1); // divsd xmm0, xmm1
                            break;
                        default: break;
                    }
                    
                    // movq result.valueReg, xmm0
                    buf.emit8(0x66);
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0x7E); // movq r/m64, xmm0
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // mov result.typeReg, 1
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                }

                // Jump over intCompStart for the FLOAT path
                buf.emit8(0xE9); 
                size_t jmpOverIntComp = buf.getOffset();
                buf.emit32(0);
                // === INTEGER COMPARISON PATH (for non-INT/FLOAT types: MAP, ARRAY, STRING, etc.) ===
                size_t intCompStart = buf.getOffset();
                buf.patch32(jaIntPathPatch, static_cast<uint32_t>(intCompStart - (jaIntPathPatch + 4)));
                if (jaRightIntPathPatch != 0) {
                    buf.patch32(jaRightIntPathPatch, static_cast<uint32_t>(intCompStart - (jaRightIntPathPatch + 4)));
                }

                // result.valueReg already contains left value from IDENTIFIER load
                // Perform integer comparison (CMP + SETcc)
                bool resHighI = static_cast<uint8_t>(result.valueReg) >= 8;
                if (rightIsImm) {
                    buf.emit8(0x48 | (resHighI ? 0x01 : 0));
                    buf.emit8(0x81); // CMP r/m64, imm32
                    buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(static_cast<uint32_t>(immVal));
                } else {
                    bool rHighI = static_cast<uint8_t>(right.valueReg) >= 8;
                    buf.emit8(0x48 | (rHighI ? 0x04 : 0) | (resHighI ? 0x01 : 0));
                    buf.emit8(0x39);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                }

                switch (node.binaryOp) {
                    case BinaryOp::EQ:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0)); // REX
                        buf.emit8(0x0F); buf.emit8(0x94); // SETE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::NEQ:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0)); // REX
                        buf.emit8(0x0F); buf.emit8(0x95); // SETNE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::LT:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9C); // SETL
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::LTE:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9E); // SETLE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::GT:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9F); // SETG
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    case BinaryOp::GTE:
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x9D); // SETGE
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                    default:
                        // For ADD/SUB/MUL/DIV on non-numeric types, just use integer ops
                        buf.emit8(0x40 | (resHighI ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0x94); // SETE (default)
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        break;
                }

                // MOVZX r64, r8 (zero-extend)
                buf.emit8(0x48 | (resHighI ? 0x04 : 0) | (resHighI ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0xB6);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));

                // Set type to INT (0)
                bool resTypeHighI = static_cast<uint8_t>(result.typeReg) >= 8;
                buf.emit8(0x48 | (resTypeHighI ? 0x01 : 0));
                buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                buf.emit64(0);

                // === TRUE END TARGET ===
                size_t trueEndPos = buf.getOffset();

                // 1. Patch the float path's jump over intCompStart
                buf.patch32(jmpOverIntComp, static_cast<uint32_t>(trueEndPos - (jmpOverIntComp + 4)));

                // 2. Patch the integer path's jump to the VERY END
                int32_t jmpOffset = static_cast<int32_t>(trueEndPos - (jmpPatch + 4));
                buf.patch32(jmpPatch, static_cast<uint32_t>(jmpOffset));

            } // end if (!staticIntPath && !staticFloatPath && !isBitwiseOp)
            
            if (!rightIsImm) {
                freeReg(right.valueReg); freeReg(right.typeReg);
            }
            return result;
            // === INTEGER PATH ===
            // Copy left value to result value register if needed
            if (result.valueReg != left.valueReg) {
                bool resValHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
                buf.emit8(0x48 | (resValHigh ? 0x01 : 0) | (lValHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(left.valueReg) & 0x7) << 3) | 
                          (static_cast<uint8_t>(result.valueReg) & 0x7));
            }
            
            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            bool rValHigh = (!rightIsImm && static_cast<uint8_t>(right.valueReg) >= 8);
            
            switch (node.binaryOp) {
                case BinaryOp::ADD: {
                    // Check if either operand is a string (Type 4)
                    // cmp typeReg, 4
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit8(4);
                    
                    // jne int_add
                    buf.emit8(0x75);
                    size_t jneOffset = buf.getOffset();
                    buf.emit8(0x00); // 1-byte placeholder
                    
                    // === STRING CONCAT ===
                    // Call jit_string_concat(result.valueReg, right.valueReg)
                    emitGCSafepoint();
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    // rdi = result.valueReg (left)
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    
                    // rsi = rightIsImm ? immVal : right.valueReg (right)
                    if (rightIsImm) {
                        buf.emit8(0x48); buf.emit8(0xBE);
                        buf.emit64(static_cast<uint64_t>(immVal)); // This won't work for string literals if rightIsImm. 
                        // But string literals are never "imm" in this JIT.
                    } else {
                        bool rHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                        buf.emit8(0x48 | (rHigh ? 0x01 : 0));
                        buf.emit8(0x89); buf.emit8(0xD6 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                    }
                    
                    // rax = jit_string_concat
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_string_concat));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    // Move result to result.valueReg
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    // jmp end
                    buf.emit8(0xEB);
                    size_t jmpOffset = buf.getOffset();
                    buf.emit8(0x00);
                    
                    // === INT ADD ===
                    size_t intAddPos = buf.getOffset();
                    buf.patch8(jneOffset, static_cast<uint8_t>(intAddPos - (jneOffset + 1)));

                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // ADD r/m64, imm32
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x01);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    
                    // jmp_end:
                    size_t endPos = buf.getOffset();
                    buf.patch8(jmpOffset, static_cast<uint8_t>(endPos - (jmpOffset + 1)));
                    
                    break;
                }
                case BinaryOp::SUB:
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // SUB r/m64, imm32 (Group 1 /5)
                        buf.emit8(0xE8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x29);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::MUL:
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0)); // dest=res, src=res
                        buf.emit8(0x69); // IMUL r64, r/m64, imm32
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (rValHigh ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0xAF);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    }
                    break;
                case BinaryOp::LT: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32 (Group 1 /7)
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETL al
                    buf.emit8(0x0F); buf.emit8(0x9C); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::GT: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETG al
                    buf.emit8(0x0F); buf.emit8(0x9F); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::LTE: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETLE al
                    buf.emit8(0x0F); buf.emit8(0x9E); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::GTE: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETGE al
                    buf.emit8(0x0F); buf.emit8(0x9D); buf.emit8(0xC0);
                    // MOVZX
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    break;
                }
                case BinaryOp::EQ: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETE reg8 (result.valueReg)
                    if (resHigh) buf.emit8(0x41); // REX.B
                    buf.emit8(0x0F); buf.emit8(0x94); 
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // MOVZX r64, r8 (Zero-extend the 1-bit result to full register)
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    break;
                }
                case BinaryOp::NEQ: {
                    if (rightIsImm) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x81); // CMP r/m64, imm32
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit32(static_cast<uint32_t>(immVal));
                    } else {
                        buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                        buf.emit8(0x39);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    }
                    // SETNE reg8 (result.valueReg)
                    buf.emit8(0x40 | (resHigh ? 0x01 : 0)); // REX
                    buf.emit8(0x0F); buf.emit8(0x95); 
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // MOVZX r64, r8
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0xB6);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    break;
                }
                case BinaryOp::AND: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x84); // jz false
                    size_t jz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // false:
                    size_t falseTarget = buf.getOffset();
                    buf.patch32(jz1, static_cast<uint32_t>(falseTarget - (jz1 + 4)));
                    buf.patch32(jz2, static_cast<uint32_t>(falseTarget - (jz2 + 4)));
                    
                    // xor result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::OR: {
                    bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                    
                    // test result, result
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz1 = buf.getOffset();
                    buf.emit32(0);
                    
                    // test right, right
                    buf.emit8(0x48 | (rValHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(right.valueReg) & 0x7));
                    
                    buf.emit8(0x0F); buf.emit8(0x85); // jnz true
                    size_t jnz2 = buf.getOffset();
                    buf.emit32(0);
                    
                    // xor result, result (false)
                    buf.emit8(0x48 | (resHigh ? 0x05 : 0));
                    buf.emit8(0x31);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    buf.emit8(0xE9); // jmp done
                    size_t jmpDone = buf.getOffset();
                    buf.emit32(0);
                    
                    // true:
                    size_t trueTarget = buf.getOffset();
                    buf.patch32(jnz1, static_cast<uint32_t>(trueTarget - (jnz1 + 4)));
                    buf.patch32(jnz2, static_cast<uint32_t>(trueTarget - (jnz2 + 4)));
                    
                    // mov result, 1
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit32(1);
                    
                    // done:
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(jmpDone, static_cast<uint32_t>(doneTarget - (jmpDone + 4)));
                    break;
                }
                case BinaryOp::DIV: {
                    // Integer division: result / right
                    // Linux x86-64 IDIV: divides RDX:RAX by operand, quotient in RAX
                    // CRITICAL: right may be in RAX or RDX, save it to RCX first
                    
                    // Save registers that will be clobbered
                    buf.emit8(0x51); // push rcx
                    buf.emit8(0x52); // push rdx
                    
                    // Move divisor (right) to RCX (safe location)
                    buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3)); // mov rcx, right
                    
                    // Move dividend (result) to RAX
                    if (result.valueReg != X64Reg::RAX) {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3)); // mov rax, result
                    }
                    
                    // Sign-extend RAX into RDX (CQO)
                    buf.emit8(0x48); buf.emit8(0x99);
                    
                    // IDIV rcx (divide RDX:RAX by RCX)
                    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF9);
                    
                    // Move quotient (RAX) to result
                    if (result.valueReg != X64Reg::RAX) {
                        buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7)); // mov result, rax
                    }
                    
                    // Restore registers
                    buf.emit8(0x5A); // pop rdx
                    buf.emit8(0x59); // pop rcx
                    break;
                }
                case BinaryOp::MOD: {
                    // Integer modulo: result % right
                    // Linux x86-64 IDIV: remainder in RDX
                    
                    buf.emit8(0x51); // push rcx
                    buf.emit8(0x52); // push rdx
                    
                    // Move divisor (right) to RCX
                    buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xC1 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                    
                    // Move dividend (result) to RAX
                    if (result.valueReg != X64Reg::RAX) {
                        buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    }
                    
                    // Sign-extend RAX into RDX (CQO)
                    buf.emit8(0x48); buf.emit8(0x99);
                    
                    // IDIV rcx
                    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF9);
                    
                    // Move remainder (RDX) to result
                    buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0xD0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                    
                    // Pop saved registers (order matters!)
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08); // add rsp, 8 (discard rdx save)
                    buf.emit8(0x59); // pop rcx
                    break;
                }
                default: break;
            }
            
            // jmp end
            buf.emit8(0xE9);
            size_t jmpPatch = buf.getOffset();
            buf.emit32(0);
            
            // === FLOAT PATH ===
            size_t floatStart = buf.getOffset();
            size_t jnzPatch = 0;
            int32_t jnzOffset = static_cast<int32_t>(floatStart - (jnzPatch + 4));
            buf.patch32(jnzPatch, static_cast<uint32_t>(jnzOffset));
            
            // Strategy: Convert BOTH to Double then OP
            // Use XMM0 and XMM1 as scratch
            
            // Load Left to XMM0
            // Check left.type (if 0, cvtsi2sd)
            // cmp left.type, 0
            buf.emit8(0x48 | (lTypeHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(left.typeReg) & 0x7));
            buf.emit8(0x00);
            
            // jnz left_is_float
            buf.emit8(0x75);
            buf.emit8(0x07); // Skip 7 bytes (cvtsi2sd (5) + jmp (2))
            
            // cvtsi2sd xmm0, left.val
            bool lValHigh = static_cast<uint8_t>(left.valueReg) >= 8;
            buf.emit8(0xF2); 
            buf.emit8(0x48 | (lValHigh ? 0x01 : 0)); // REX.W | REX.B
            buf.emit8(0x0F); buf.emit8(0x2A);
            buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
            
            // jmp left_ready
            buf.emit8(0xEB); buf.emit8(0x05); // Skip 5 bytes (movq)
            
            // left_is_float: movq xmm0, left.val
            buf.emit8(0x66); buf.emit8(0x48 | (lValHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x6E);
            buf.emit8(0xC0 | (static_cast<uint8_t>(left.valueReg) & 0x7));
            
            // Similar for Right to XMM1
            if (rightIsImm) {
                // If immediate, it's INT (0). Load to XMM1.
                // Need a scratch reg
                X64Reg rScratch = allocateReg();
                bool rScHigh = static_cast<uint8_t>(rScratch) >= 8;
                
                // mov scratch, imm64
                buf.emit8(0x48 | (rScHigh ? 0x01 : 0));
                buf.emit8(0xB8 + (static_cast<uint8_t>(rScratch) & 0x7));
                buf.emit64(static_cast<uint64_t>(immVal));
                
                // cvtsi2sd xmm1, scratch
                buf.emit8(0xF2);
                buf.emit8(0x48 | (rScHigh ? 0x01 : 0));
                buf.emit8(0x0F); buf.emit8(0x2A);
                buf.emit8(0xC8 | (static_cast<uint8_t>(rScratch) & 0x7)); // XMM1
                
                freeReg(rScratch);
            } else {
                // cmp right.type, 0
                bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                buf.emit8(0x00);
                
                // jnz right_is_float
                buf.emit8(0x75);
                buf.emit8(0x07); // Skip 7 bytes (cvtsi2sd (5) + jmp (2))
                
                // cvtsi2sd xmm1, right.val
                bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                buf.emit8(0xF2);
                buf.emit8(0x48 | (rValHigh ? 0x01 : 0)); // REX.W | REX.B
                buf.emit8(0x0F); buf.emit8(0x2A);
                buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7)); // XMM1
                
                // jmp right_ready
                buf.emit8(0xEB); buf.emit8(0x05);
                
                // right_is_float: movq xmm1, right.val
                buf.emit8(0x66); buf.emit8(0x48 | (rValHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x6E);
                buf.emit8(0xC8 | (static_cast<uint8_t>(right.valueReg) & 0x7)); // XMM1
            }
            
            // Perform Float Op
            switch (node.binaryOp) {
                case BinaryOp::ADD: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58); buf.emit8(0xC1); break; // addsd xmm0, xmm1
                case BinaryOp::SUB: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5C); buf.emit8(0xC1); break; // subsd xmm0, xmm1
                case BinaryOp::MUL: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x59); buf.emit8(0xC1); break; // mulsd xmm0, xmm1
                case BinaryOp::DIV: buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x5E); buf.emit8(0xC1); break; // divsd xmm0, xmm1
                case BinaryOp::LT: {
                    // UCOMISD xmm0, xmm1 (compare floats, sets CF if xmm0 < xmm1)
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    
                    // XOR rax, rax (clear for setb)
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    
                    // SETB al (set byte if CF=1, i.e. unordered or less than)
                    buf.emit8(0x0F); buf.emit8(0x92); buf.emit8(0xC0);
                    
                    // CVTSI2SD xmm0, rax (convert 0/1 to 0.0/1.0)
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::GT: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETA al (above = CF=0 AND ZF=0)
                    buf.emit8(0x0F); buf.emit8(0x97); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::LTE: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETBE al (below or equal = CF=1 OR ZF=1)
                    buf.emit8(0x0F); buf.emit8(0x96); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::GTE: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETAE al (above or equal = CF=0)
                    buf.emit8(0x0F); buf.emit8(0x93); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::EQ: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETE al (equal = ZF=1)
                    buf.emit8(0x0F); buf.emit8(0x94); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                case BinaryOp::NEQ: {
                    // UCOMISD xmm0, xmm1
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x2E); buf.emit8(0xC1);
                    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0);
                    // SETNE al (not equal = ZF=0)
                    buf.emit8(0x0F); buf.emit8(0x95); buf.emit8(0xC0);
                    buf.emit8(0xF2); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0);
                    break;
                }
                default: break;
            }
            
            // Move result back to resultReg: movq result.valueReg, xmm0
            // 66 REX 0F 7E C0 (movd r/m64, xmm)
            buf.emit8(0x66);
            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
            buf.emit8(0x0F);
            buf.emit8(0x7E);
            buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
            
            // === END ===
            buf.emit8(0x48 | (static_cast<uint8_t>(result.typeReg) >= 8 ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(1);
            
            // === END ===
            size_t endPos = buf.getOffset();
            int32_t jmpOffset = static_cast<int32_t>(endPos - (jmpPatch + 4));
            buf.patch32(jmpPatch, static_cast<uint32_t>(jmpOffset));
            
            // freeReg(left.valueReg); freeReg(left.typeReg); // Reused as result
            if (!rightIsImm) {
                freeReg(right.valueReg); freeReg(right.typeReg);
            }
            return result;
        }
        
        case NodeType::UNARY_OP: {
            if (node.unaryOp == UnaryOp::NEG) {
                const ASTNode& child = ast.get(node.left);
                if (child.type == NodeType::LITERAL_INT) {
                    int64_t val = -std::get<int64_t>(child.literal.data);
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(val));
                    emitXorReg(buf, result.typeReg);
                    return result;
                }
                if (child.type == NodeType::LITERAL_FLOAT) {
                    double val = -std::get<double>(child.literal.data);
                    int64_t bits;
                    std::memcpy(&bits, &val, sizeof(bits));
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(bits));
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1);
                    return result;
                }
            }

            JITValue operand = compileExpr(ast, node.left);
            
            JITValue result;
            result.valueReg = operand.valueReg; // Reuse register for result
            result.typeReg = operand.typeReg;
            
            switch (node.unaryOp) {
                case UnaryOp::NEG: {
                    bool valHigh = static_cast<uint8_t>(operand.valueReg) >= 8;
                    if (isStaticInt(ast, node.left)) {
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0xF7);
                        buf.emit8(0xD8 | (static_cast<uint8_t>(operand.valueReg) & 0x7)); // neg operand
                        emitXorReg(buf, result.typeReg);
                    } else if (isStaticFloat(ast, node.left)) {
                        // btc operand.valueReg, 63
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0xBA);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(operand.valueReg) & 0x7));
                        buf.emit8(0x3F);
                    } else {
                        // Dynamic check
                        bool typeHigh = static_cast<uint8_t>(operand.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(operand.typeReg) & 0x7));
                        buf.emit8(0x00);
                        
                        buf.emit8(0x75); // jnz float_neg
                        size_t jnzPatch = buf.getOffset();
                        buf.emit8(0x00);
                        
                        // INT NEG
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0xF7);
                        buf.emit8(0xD8 | (static_cast<uint8_t>(operand.valueReg) & 0x7));
                        
                        buf.emit8(0xEB); // jmp end
                        size_t jmpPatch = buf.getOffset();
                        buf.emit8(0x00);
                        
                        // FLOAT NEG: btc operand, 63
                        size_t floatStart = buf.getOffset();
                        buf.patch8(jnzPatch, static_cast<uint8_t>(floatStart - (jnzPatch + 1)));
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0x0F); buf.emit8(0xBA);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(operand.valueReg) & 0x7));
                        buf.emit8(0x3F);
                        
                        size_t endPos = buf.getOffset();
                        buf.patch8(jmpPatch, static_cast<uint8_t>(endPos - (jmpPatch + 1)));
                    }
                    break;
                }
                    
                case UnaryOp::NOT: {
                    bool valHigh = static_cast<uint8_t>(operand.valueReg) >= 8;
                    uint8_t valCode = static_cast<uint8_t>(operand.valueReg) & 0x7;

                    // test operand, operand
                    buf.emit8(0x48 | (valHigh ? 0x05 : 0));
                    buf.emit8(0x85);
                    buf.emit8(0xC0 | (valCode << 3) | valCode);

                    // setz operand8 (preserves RAX when operand != RAX)
                    buf.emit8(0x40 | (valHigh ? 0x01 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0x94);
                    buf.emit8(0xC0 | valCode);

                    // movzx operand, operand8
                    buf.emit8(0x48 | (valHigh ? 0x05 : 0));
                    buf.emit8(0x0F);
                    buf.emit8(0xB6);
                    buf.emit8(0xC0 | (valCode << 3) | valCode);

                    // Set type to INT (0)
                    emitXorReg(buf, operand.typeReg);
                    break;
                }

                case UnaryOp::BIT_NOT: {
                    bool valHigh = static_cast<uint8_t>(operand.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                    buf.emit8(0xF7);
                    buf.emit8(0xD0 | (static_cast<uint8_t>(operand.valueReg) & 0x7)); // not operand

                    emitXorReg(buf, operand.typeReg);
                    break;
                }
            }
            
            return result;
        }
        
        case NodeType::CALL: {
            // Handle function call as expression
            if (node.left == INVALID_NODE) {
                throw std::runtime_error("Invalid call expression with missing callee");
            }
            const ASTNode& callee = ast.get(node.left);
            bool needsEntrySafepoint = true;
            if (callee.type == NodeType::IDENTIFIER) {
                if (callee.name == "int" || callee.name == "float" ||
                    callee.name == "type" || callee.name == "typeof" ||
                    callee.name == "len") {
                    needsEntrySafepoint = false;
                }
            } else if (callee.type == NodeType::MEMBER_ACCESS) {
                if (callee.name == "charCodeAt" || callee.name == "CharCodeAt") {
                    needsEntrySafepoint = false;
                } else if (callee.left != INVALID_NODE && ast.get(callee.left).type == NodeType::IDENTIFIER) {
                    const ASTNode& aliasNode = ast.get(callee.left);
                    auto aliasIt = stdlibAliases.find(aliasNode.name);
                    if (aliasIt != stdlibAliases.end() && aliasIt->second == "time" &&
                        (callee.name == "nanos" || callee.name == "Nanos")) {
                        needsEntrySafepoint = false;
                    }
                }
            }
            if (needsEntrySafepoint) emitGCSafepoint();
            bool keepIntArrayTypes = false;
            bool keepMapTypes = false;
            if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE) {
                const ASTNode& recv = ast.get(callee.left);
                if (recv.type == NodeType::IDENTIFIER && knownMapVars.count(recv.name) > 0 &&
                    (callee.name == "reserve" || callee.name == "Reserve")) {
                    keepMapTypes = true;
                }
            }
            if (!keepMapTypes) knownMapVars.clear();
            if (callee.type == NodeType::IDENTIFIER) {
                const std::string& fn = callee.name;
                if (fn == "len" || fn == "int" || fn == "float" || fn == "type" || fn == "str") {
                    keepIntArrayTypes = true;
                }
            } else if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE) {
                const ASTNode& recv = ast.get(callee.left);
                if (recv.type == NodeType::IDENTIFIER && knownIntArrayVars.count(recv.name)) {
                    if ((callee.name == "push" || callee.name == "Push") && !node.children.empty() &&
                        isStaticInt(ast, node.children[0])) {
                        keepIntArrayTypes = true;
                    } else if (callee.name == "sort" || callee.name == "Sort" ||
                               callee.name == "mulAdd" || callee.name == "MulAdd" ||
                               callee.name == "addScalar" || callee.name == "AddScalar") {
                        keepIntArrayTypes = true;
                    }
                }
            }
            if (!keepIntArrayTypes) {
                knownIntArrayVars.clear();
                knownInt64ArrayVars.clear();
            }
            bool keepPackedTypes = false;
            if (callee.type == NodeType::IDENTIFIER) {
                const std::string& fn = callee.name;
                if (fn == "len" || fn == "int" || fn == "float" || fn == "type" || fn == "str") {
                    keepPackedTypes = true;
                }
            } else if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE &&
                       !node.children.empty() && node.children[0] != INVALID_NODE) {
                const ASTNode& recv = ast.get(callee.left);
                const ASTNode& arg = ast.get(node.children[0]);
                if (recv.type == NodeType::IDENTIFIER && knownPackedIntArrayVars.count(recv.name) > 0 &&
                    (callee.name == "push" || callee.name == "Push")) {
                    if (arg.type == NodeType::LITERAL_INT) {
                        int64_t v = std::get<int64_t>(arg.literal.data);
                        keepPackedTypes = (v >= INT32_MIN && v <= INT32_MAX);
                    } else if (arg.type == NodeType::BINARY_OP &&
                               (arg.binaryOp == BinaryOp::MOD || arg.binaryOp == BinaryOp::BIT_AND) &&
                               arg.right != INVALID_NODE && ast.get(arg.right).type == NodeType::LITERAL_INT &&
                               arg.left != INVALID_NODE && isStaticInt(ast, arg.left)) {
                        int64_t d = std::get<int64_t>(ast.get(arg.right).literal.data);
                        keepPackedTypes = d > 0 && d <= INT32_MAX;
                    }
                }
            }
            if (!keepPackedTypes) knownPackedIntArrayVars.clear();
            if (callee.type == NodeType::IDENTIFIER) {
                const std::string& funcName = callee.name;
                
                // Handle builtin functions
                if (funcName == "len") {
                    if (node.children.empty()) {
                        X64Reg dst = allocateReg();
                        emitXorReg(buf, dst);
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        emitXorReg(buf, result.typeReg);
                        return result;
                    }
                    
                    const ASTNode& argNode = ast.get(node.children[0]);
                    if (argNode.type == NodeType::ARRAY_LITERAL) {
                        int64_t length = static_cast<int64_t>(argNode.children.size());
                        X64Reg dst = allocateReg();
                        bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                        buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
                        buf.emit64(static_cast<uint64_t>(length));
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(0); // Int
                        return result;
                    }
                    
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t lenSlot = allocateStackSlot();
                    X64Reg dst = allocateReg();
                    X64Reg dstType = allocateReg();
                    const bool valHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    const uint8_t valCode = static_cast<uint8_t>(argVal.valueReg) & 0x7;
                    const bool typeHigh = static_cast<uint8_t>(argVal.typeReg) >= 8;
                    const uint8_t typeCode = static_cast<uint8_t>(argVal.typeReg) & 0x7;
                    const bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    const uint8_t dstCode = static_cast<uint8_t>(dst) & 0x7;
                    auto emitCmpRegImm8 = [&](bool high, uint8_t code, uint8_t imm) {
                        buf.emit8(0x48 | (high ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xF8 | code);
                        buf.emit8(imm);
                    };
                    auto emitTestRegReg = [&](bool high, uint8_t code) {
                        buf.emit8(0x48 | (high ? 0x05 : 0));
                        buf.emit8(0x85);
                        buf.emit8(0xC0 | (code << 3) | code);
                    };
                    emitCmpRegImm8(typeHigh, typeCode, 4);
                    buf.emit8(0x0F); buf.emit8(0x85); // jne slow
                    size_t slowPatch1 = buf.size(); buf.emit32(0);
                    emitCmpRegImm8(typeHigh, typeCode, 6);
                    buf.emit8(0x0F); buf.emit8(0x8F); // jg slow
                    size_t slowPatch2 = buf.size(); buf.emit32(0);
                    emitTestRegReg(valHigh, valCode);
                    buf.emit8(0x0F); buf.emit8(0x84); // jz slow
                    size_t slowPatch3 = buf.size(); buf.emit32(0);
                    // mov dst, [argPtr - 8]
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0) | (valHigh ? 0x01 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x40 | (dstCode << 3) | valCode);
                    buf.emit8(0xF8);
                    emitTestRegReg(dstHigh, dstCode);
                    buf.emit8(0x0F); buf.emit8(0x88); // js slow (forwarded object)
                    size_t slowPatch4 = buf.size(); buf.emit32(0);
                    emitXorReg(buf, dstType);
                    buf.emit8(0xE9); // jmp done
                    size_t donePatch = buf.size(); buf.emit32(0);

                    size_t slowTarget = buf.size();
                    auto patchRel = [&](size_t patch, size_t target) {
                        buf.patch32(patch, static_cast<uint32_t>(static_cast<int32_t>(target - (patch + 4))));
                    };
                    patchRel(slowPatch1, slowTarget);
                    patchRel(slowPatch2, slowTarget);
                    patchRel(slowPatch3, slowTarget);
                    patchRel(slowPatch4, slowTarget);

                    // Save Scratch
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    // RDI = argVal.valueReg (ptr)
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | (valCode << 3) | 7);

                    // RSI = argVal.typeReg (type)
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | (typeCode << 3) | 6);

                    // Call jit_len
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_len));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    // Save RAX to temp stack slot
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(lenSlot));

                    // Restore Scratch
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | (dstCode << 3));
                    buf.emit32(static_cast<uint32_t>(lenSlot));
                    emitXorReg(buf, dstType);

                    size_t doneTarget = buf.size();
                    patchRel(donePatch, doneTarget);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = dstType;
                    return result;
                }
                
                if (funcName == "type") {
                    if (!node.children.empty()) {
                        JITValue val = compileExpr(ast, node.children[0]);
                        X64Reg dst = allocateReg();
                        bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                        bool srcHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                        buf.emit8(0x48 | (dstHigh ? 0x01 : 0) | (srcHigh ? 0x04 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
                        freeReg(val.valueReg);
                        freeReg(val.typeReg);
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(0); // Int
                        return result;
                    }
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
                    buf.emit64(1);
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int
                    return result;
                }
                
                if (funcName == "int" || funcName == "float" || funcName == "str") {
                    if (node.children.empty()) {
                        throw std::runtime_error("Builtin '" + funcName + "' requires an argument");
                    }
                    if (funcName == "int" && node.children.size() == 1) {
                        const ASTNode& childNode = ast.get(node.children[0]);
                        if (childNode.type == NodeType::IDENTIFIER &&
                            knownFloatVars.count(childNode.name) > 0 &&
                            knownIntVars.count(childNode.name) == 0) {
                            auto vit = variables.find(childNode.name);
                            if (vit != variables.end() && !vit->second.isXMMRegister) {
                                X64Reg dst = allocateReg();
                                X64Reg dstType = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                if (vit->second.isRegister) {
                                    X64Reg src = vit->second.reg;
                                    bool srcHigh = static_cast<uint8_t>(src) >= 8;
                                    buf.emit8(0x66);
                                    buf.emit8(srcHigh ? 0x49 : 0x48);
                                    buf.emit8(0x0F); buf.emit8(0x6E);
                                    buf.emit8(0xC0 | (static_cast<uint8_t>(src) & 7));
                                } else {
                                    buf.emit8(0xF2);
                                    buf.emit8(0x0F); buf.emit8(0x10);
                                    buf.emit8(0x85);
                                    buf.emit32(static_cast<uint32_t>(vit->second.stackOffset));
                                }
                                buf.emit8(0xF2);
                                buf.emit8(dstHigh ? 0x4C : 0x48);
                                buf.emit8(0x0F); buf.emit8(0x2C);
                                buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 7) << 3));
                                emitMovImm64(buf, dstType, 0x8000000000000000ULL);
                                bool dtHigh = static_cast<uint8_t>(dstType) >= 8;
                                buf.emit8(0x48 | (dtHigh ? 0x04 : 0) | (dstHigh ? 0x01 : 0));
                                buf.emit8(0x39);
                                buf.emit8(0xC0 | ((static_cast<uint8_t>(dstType) & 7) << 3) |
                                                 (static_cast<uint8_t>(dst) & 7));
                                buf.emit8(0x0F); buf.emit8(0x84);
                                size_t slowPatch = buf.getOffset(); buf.emit32(0);
                                emitXorReg(buf, dstType);
                                buf.emit8(0xE9);
                                size_t donePatch = buf.getOffset(); buf.emit32(0);
                                size_t slowStart = buf.getOffset();
                                buf.patch32(slowPatch, static_cast<uint32_t>(slowStart - (slowPatch + 4)));
                                int32_t valSlot = allocateStackSlot();
                                int32_t typeSlot = allocateStackSlot();
                                if (vit->second.isRegister) {
                                    emitMovRegRegRaw(buf, dst, vit->second.reg);
                                } else {
                                    emitLoadDisp32(buf, dst, X64Reg::RBP, vit->second.stackOffset);
                                }
                                emitStoreDisp32(buf, X64Reg::RBP, valSlot, dst);
                                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(typeSlot)); buf.emit32(1);
                                JITValue slowRes = emitNativeCall(
                                    reinterpret_cast<uint64_t>(jit_value_to_int),
                                    {valSlot, typeSlot}, 0, true);
                                emitMovRegRegRaw(buf, dst, slowRes.valueReg);
                                freeReg(slowRes.valueReg);
                                freeReg(slowRes.typeReg);
                                emitXorReg(buf, dstType);
                                size_t doneStart = buf.getOffset();
                                buf.patch32(donePatch, static_cast<uint32_t>(doneStart - (donePatch + 4)));
                                JITValue fastResult;
                                fastResult.valueReg = dst;
                                fastResult.typeReg = dstType;
                                return fastResult;
                            }
                        }
                    }
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    if (funcName == "int") {
                        if (isStaticInt(ast, node.children[0])) {
                            freeReg(argVal.typeReg);
                            X64Reg fastType = allocateReg();
                            emitXorReg(buf, fastType);
                            JITValue fastResult;
                            fastResult.valueReg = argVal.valueReg;
                            fastResult.typeReg = fastType;
                            return fastResult;
                        }
                        if (isStaticFloat(ast, node.children[0])) {
                            X64Reg dst = allocateReg();
                            X64Reg dstType = allocateReg();
                            uint8_t valCode = static_cast<uint8_t>(argVal.valueReg) & 0x7;
                            bool valHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            uint8_t dstCode = static_cast<uint8_t>(dst) & 0x7;
                            bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                            buf.emit8(0x66);
                            buf.emit8(static_cast<uint8_t>(0x48 | (valHigh ? 0x01 : 0)));
                            buf.emit8(0x0F); buf.emit8(0x6E);
                            buf.emit8(static_cast<uint8_t>(0xC0 | valCode));
                            buf.emit8(0xF2);
                            buf.emit8(static_cast<uint8_t>(0x48 | (dstHigh ? 0x04 : 0)));
                            buf.emit8(0x0F); buf.emit8(0x2C);
                            buf.emit8(static_cast<uint8_t>(0xC0 | (dstCode << 3)));
                            emitMovImm64(buf, dstType, static_cast<int64_t>(INT64_MIN));
                            buf.emit8(static_cast<uint8_t>(0x48 | (dstHigh ? 0x01 : 0) | (static_cast<uint8_t>(dstType) >= 8 ? 0x04 : 0)));
                            buf.emit8(0x39);
                            buf.emit8(static_cast<uint8_t>(0xC0 |
                                (((static_cast<uint8_t>(dstType) & 0x7) << 3)) |
                                dstCode));
                            buf.emit8(0x0F); buf.emit8(0x84);
                            size_t slowPatch = buf.getOffset(); buf.emit32(0);
                            emitXorReg(buf, dstType);
                            buf.emit8(0xE9);
                            size_t donePatch = buf.getOffset(); buf.emit32(0);
                            size_t slowStart = buf.getOffset();
                            buf.patch32(slowPatch, static_cast<uint32_t>(slowStart - (slowPatch + 4)));
                            int32_t valSlot = allocateStackSlot();
                            int32_t typeSlot = allocateStackSlot();
                            emitStoreDisp32(buf, X64Reg::RBP, valSlot, argVal.valueReg);
                            emitStoreDisp32(buf, X64Reg::RBP, typeSlot, argVal.typeReg);
                            JITValue slowRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_value_to_int), {valSlot, typeSlot}, 0, true);
                            emitMovRegRegRaw(buf, dst, slowRes.valueReg);
                            freeReg(slowRes.valueReg);
                            freeReg(slowRes.typeReg);
                            emitXorReg(buf, dstType);
                            size_t doneStart = buf.getOffset();
                            buf.patch32(donePatch, static_cast<uint32_t>(doneStart - (donePatch + 4)));
                            freeReg(argVal.valueReg);
                            freeReg(argVal.typeReg);
                            JITValue result;
                            result.valueReg = dst;
                            result.typeReg = dstType;
                            return result;
                        }
                        X64Reg dst = argVal.valueReg;
                        X64Reg dstType = argVal.typeReg;
                        uint8_t regCode = static_cast<uint8_t>(dstType) & 0x7;
                        bool regHigh = static_cast<uint8_t>(dstType) >= 8;
                        uint8_t rex = regHigh ? 0x4D : 0x48;
                        buf.emit8(rex); buf.emit8(0x85); buf.emit8(0xC0 | (regCode << 3) | regCode);
                        buf.emit8(0x0F); buf.emit8(0x85);
                        size_t slowPatch = buf.getOffset(); buf.emit32(0);
                        buf.emit8(0xE9);
                        size_t donePatch = buf.getOffset(); buf.emit32(0);
                        size_t slowStart = buf.getOffset();
                        buf.patch32(slowPatch, static_cast<uint32_t>(slowStart - (slowPatch + 4)));
                        int32_t valSlot = allocateStackSlot();
                        int32_t typeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, valSlot, dst);
                        emitStoreDisp32(buf, X64Reg::RBP, typeSlot, dstType);
                        JITValue slowRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_value_to_int), {valSlot, typeSlot}, 0, true);
                        emitMovRegRegRaw(buf, dst, slowRes.valueReg);
                        freeReg(slowRes.valueReg);
                        freeReg(slowRes.typeReg);
                        emitXorReg(buf, dstType);
                        size_t doneStart = buf.getOffset();
                        buf.patch32(donePatch, static_cast<uint32_t>(doneStart - (donePatch + 4)));
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = dstType;
                        return result;
                    }
                    int32_t valSlot = allocateStackSlot();
                    int32_t typeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, valSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, typeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    if (funcName == "float") {
                        return emitNativeCall(reinterpret_cast<uint64_t>(jit_value_to_float), {valSlot, typeSlot}, 1, false);
                    }
                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_value_to_string), {valSlot, typeSlot}, 4);
                }
                
                // Struct constructor - check if funcName is a registered struct
                auto structIt = structs.find(funcName);
                if (structIt != structs.end()) {
                    const StructInfo& info = structIt->second;
                    
                    int64_t numFields = static_cast<int64_t>(info.fieldNames.size());
                    CodeBuffer& buf = codegen.getCode();
                    
                    // Allocate struct on heap via jit_alloc_struct(numFields)
                    // Save Scratch
                    buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
                    buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
                    
                    // 16-byte stack align
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // mov rdi, numFields; mov rsi, info.structId
                    emitMovImm64(buf, X64Reg::RDI, static_cast<uint64_t>(numFields));
                    emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(info.structId));

                    // call jit_alloc_struct_typed
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_struct_typed));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    // Restore stack
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    // Save returned struct ptr from RAX to structSlot
                    int32_t structSlot = allocateStackSlot();
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(structSlot));

                    // Restore Scratch
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                    buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                    buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx

                    // Initialize each field
                    for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                        int32_t fieldOffset = static_cast<int32_t>(i * 16);
                        
                        if (i < node.children.size()) {
                            JITValue val = compileExpr(ast, node.children[i]);
                            
                            // Load struct ptr into R11: mov r11, [rbp + structSlot]
                            buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                            buf.emit32(static_cast<uint32_t>(structSlot));
                            
                            // mov [r11 + fieldOffset], val.valueReg
                            bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                            buf.emit8(0x49 | (valHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            if (fieldOffset < 128) {
                                buf.emit8(0x40 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset));
                            } else {
                                buf.emit8(0x80 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset));
                            }
                            
                            // mov [r11 + fieldOffset + 8], val.typeReg
                            bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                            buf.emit8(0x49 | (typeHigh ? 0x04 : 0));
                            buf.emit8(0x89);
                            if (fieldOffset + 8 < 128) {
                                buf.emit8(0x40 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                            } else {
                                buf.emit8(0x80 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                            }
                            
                            freeReg(val.valueReg);
                            freeReg(val.typeReg);
                        } else {
                            // Load struct ptr into R11: mov r11, [rbp + structSlot]
                            buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                            buf.emit32(static_cast<uint32_t>(structSlot));

                            // mov qword ptr [r11 + fieldOffset], 0
                            buf.emit8(0x49); buf.emit8(0xC7);
                            if (fieldOffset < 128) {
                                buf.emit8(0x40 | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset));
                            } else {
                                buf.emit8(0x80 | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset));
                            }
                            buf.emit32(0);

                            // mov qword ptr [r11 + fieldOffset + 8], 0
                            buf.emit8(0x49); buf.emit8(0xC7);
                            if (fieldOffset + 8 < 128) {
                                buf.emit8(0x40 | 3);
                                buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                            } else {
                                buf.emit8(0x80 | 3);
                                buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                            }
                            buf.emit32(0);
                        }
                    }
                    
                    // Return pointer to heap struct
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    
                    // mov result.valueReg, [rbp + structSlot]
                    bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(structSlot));
                    
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(7); // Struct pointer type
                    
                    return result;
                }
                
                // User-defined functions (check module prefix first when inside an imported module)
                std::string resolvedFunc = resolveUserFunctionName(funcName);
                if (!resolvedFunc.empty()) {
                    return compileUserCall(ast, idx, resolvedFunc);
                }
            } else if (callee.type == NodeType::MEMBER_ACCESS) {
                const std::string& memberName = callee.name;
                
                // Check for module namespace calls (e.g., math.square())
                if (callee.left != INVALID_NODE) {
                    const ASTNode& moduleNode = ast.get(callee.left);
                    if (moduleNode.type == NodeType::IDENTIFIER && modules.count(moduleNode.name)) {
                        std::string namespacedName = moduleNode.name + "_" + memberName;
                        if (userFunctions.count(namespacedName)) {
                            return compileUserCall(ast, idx, namespacedName);
                        }
                    }
                }
                
                // CSV stdlib dispatch (must be before compileExpr on callee.left)
                if (callee.left != INVALID_NODE) {
                    const ASTNode& aliasNode = ast.get(callee.left);
                    if (aliasNode.type == NodeType::IDENTIFIER && (stdlibAliases.count(aliasNode.name) || aliasNode.name == "simd")) {
                        const std::string& moduleName = stdlibAliases.count(aliasNode.name) ? stdlibAliases.at(aliasNode.name) : aliasNode.name;

                        auto evalArgsToSlots = [&](const std::vector<NodeIndex>& children) -> std::vector<int32_t> {
                            CodeBuffer& b = codegen.getCode();
                            std::vector<int32_t> slots;
                            for (NodeIndex child : children) {
                                JITValue v = compileExpr(ast, child);
                                int32_t s = allocateStackSlot();
                                bool vHigh = static_cast<uint8_t>(v.valueReg) >= 8;
                                b.emit8(0x48 | (vHigh ? 0x04 : 0));
                                b.emit8(0x89);
                                b.emit8(0x85 | ((static_cast<uint8_t>(v.valueReg) & 0x7) << 3));
                                b.emit32(static_cast<uint32_t>(s));
                                freeReg(v.valueReg);
                                freeReg(v.typeReg);
                                slots.push_back(s);
                            }
                            return slots;
                        };

                        auto padSlotZero = [&](std::vector<int32_t>& slots) {
                            CodeBuffer& b = codegen.getCode();
                            int32_t s = allocateStackSlot();
                            b.emit8(0x48); b.emit8(0xC7); b.emit8(0x85);
                            b.emit32(static_cast<uint32_t>(s));
                            b.emit32(0);
                            slots.push_back(s);
                        };

                        auto padSlotImm = [&](std::vector<int32_t>& slots, int32_t imm) {
                            CodeBuffer& b = codegen.getCode();
                            int32_t s = allocateStackSlot();
                            b.emit8(0x48); b.emit8(0xC7); b.emit8(0x85);
                            b.emit32(static_cast<uint32_t>(s));
                            b.emit32(static_cast<uint32_t>(imm));
                            slots.push_back(s);
                        };

                        auto evalTypedArgsToSlots = [&](const std::vector<NodeIndex>& children, size_t maxArgs) -> std::vector<int32_t> {
                            CodeBuffer& b = codegen.getCode();
                            std::vector<int32_t> slots;
                            for (size_t i = 0; i < maxArgs; ++i) {
                                if (i < children.size() && children[i] != INVALID_NODE) {
                                    JITValue v = compileExpr(ast, children[i]);
                                    int32_t vs = allocateStackSlot();
                                    int32_t ts = allocateStackSlot();
                                    emitStoreDisp32(b, X64Reg::RBP, vs, v.valueReg);
                                    emitStoreDisp32(b, X64Reg::RBP, ts, v.typeReg);
                                    freeReg(v.valueReg);
                                    freeReg(v.typeReg);
                                    slots.push_back(vs);
                                    slots.push_back(ts);
                                } else {
                                    padSlotZero(slots);
                                    padSlotZero(slots);
                                }
                            }
                            return slots;
                        };

                        if (moduleName == "csv" && (memberName == "WriteCSV" || memberName == "writeCSV" || 
                                                    memberName == "WriteFile" || memberName == "writeFile" || 
                                                    memberName == "SaveCSV" || memberName == "saveCSV")) {
                            jit_csv_source_dir = sourceDir;
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < 2) padSlotZero(slots);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_csv_write_file), slots, 0); // int
                        }

                        if (moduleName == "csv" && (memberName == "ParseCSV" || memberName == "ParseCSVString")) {
                            jit_csv_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();
                            
                            if (node.children.empty()) {
                                // Return empty array
                                X64Reg dst = allocateReg();
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                                
                                emitMovImm64(buf, X64Reg::RDI, 0);
                                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_alloc_array));
                                
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | (static_cast<uint8_t>(dst) & 0x7));
                                
                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                                
                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                                buf.emit64(5); // Array type
                                return result;
                            }
                            
                            JITValue argVal = compileExpr(ast, node.children[0]);
                            
                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                            
                            // RDI = string data pointer
                            bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                            
                            if (memberName == "ParseCSV") {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_csv_parse_file));
                            } else {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_csv_parse_string));
                            }
                            buf.emit8(0xFF); buf.emit8(0xD0);
                            
                            // Save return value (RAX) to stack slot before restoring
                            int32_t retSlot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(retSlot));
                            
                            // Restore scratch registers
                            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                            
                            freeReg(argVal.valueReg);
                            freeReg(argVal.typeReg);
                            
                            // Load result from saved stack slot
                            X64Reg dst = allocateReg();
                            bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                            buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                            buf.emit8(0x8B);
                            buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(retSlot));
                            
                            JITValue result;
                            result.valueReg = dst;
                            result.typeReg = allocateReg();
                            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                            buf.emit64(5); // Array type
                            return result;
                        }
                        
                        if (moduleName == "string") {
                            // Check method arity and prepare operands
                            int requiredArgs = 0;
                            bool isFirstStringArg = (memberName == "toUpperCase" || memberName == "toLowerCase" || memberName == "trim" ||
                                memberName == "length" || memberName == "Length" || memberName == "byteLength" ||
                                memberName == "ByteLength" || memberName == "isValidUtf8" || memberName == "IsValidUtf8" ||
                                memberName == "codePointCount" || memberName == "CodePointCount" ||
                                memberName == "viewRoot" || memberName == "ViewRoot" || memberName == "viewLength" ||
                                memberName == "ViewLength" || memberName == "viewToString" || memberName == "ViewToString" ||
                                memberName == "viewFree" || memberName == "ViewFree");
                            if (memberName == "fromCodePoint" || memberName == "FromCodePoint") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_string_from_codepoint), slots, 4);
                            }
                            if (isFirstStringArg) requiredArgs = 1;
                            else if (memberName == "split" || memberName == "contains" || memberName == "indexOf" || 
                                memberName == "startsWith" || memberName == "endsWith" ||
                                memberName == "charAt" || memberName == "CharAt" ||
                                memberName == "charCodeAt" || memberName == "CharCodeAt" ||
                                memberName == "codePointAt" || memberName == "CodePointAt" ||
                                memberName == "join" || memberName == "repeat" ||
                                memberName == "viewByteAt" || memberName == "ViewByteAt") requiredArgs = 2;
                            else if (memberName == "replace" || memberName == "substring" || memberName == "Substring" ||
                                memberName == "viewSlice" || memberName == "ViewSlice" ||
                                memberName == "splitJoin" || memberName == "SplitJoin") requiredArgs = 3;
                            
                            if (node.children.size() < (size_t)requiredArgs) {
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' with invalid arguments on module 'string'");
                            }
                            if (memberName == "charCodeAt" || memberName == "CharCodeAt") {
                                const ASTNode& charStrArg = ast.get(node.children[0]);
                                const ASTNode& charIdxArg = ast.get(node.children[1]);
                                auto simpleValueExpr = [](const ASTNode& gn) {
                                    return gn.type == NodeType::IDENTIFIER ||
                                           gn.type == NodeType::LITERAL_INT ||
                                           gn.type == NodeType::LITERAL_BOOL;
                                };
                                if (simpleValueExpr(charStrArg) && simpleValueExpr(charIdxArg)) {
                                    JITValue strVal = compileExpr(ast, node.children[0]);
                                    JITValue idxVal = compileExpr(ast, node.children[1]);
                                    X64Reg dst = allocateReg();
                                    X64Reg dstType = allocateReg();
                                    X64Reg lengthReg = allocateReg();
                                    std::vector<size_t> fastSlowJumps;
                                    auto ccFastJmp = [&](uint8_t opcode) {
                                        buf.emit8(0x0F); buf.emit8(opcode);
                                        fastSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
                                    };
                                    emitCmpRegImm32Raw(buf, strVal.typeReg, 4);
                                    ccFastJmp(0x85);
                                    emitTestReg64Raw(buf, strVal.valueReg);
                                    ccFastJmp(0x84);
                                    if (!isStaticInt(ast, node.children[1])) {
                                        emitCmpRegImm32Raw(buf, idxVal.typeReg, 0);
                                        ccFastJmp(0x85);
                                    }
                                    if (!isStaticNonNegative(ast, node.children[1])) {
                                        emitTestReg64Raw(buf, idxVal.valueReg);
                                        ccFastJmp(0x88);
                                    }
                                    emitLoadDisp32Raw(buf, lengthReg, strVal.valueReg, -8);
                                    emitCmpRegReg64Raw(buf, idxVal.valueReg, lengthReg);
                                    ccFastJmp(0x8D);
                                    emitLoadIndexedByteRaw(buf, dst, strVal.valueReg, idxVal.valueReg);
                                    emitXorReg(buf, dstType);
                                    buf.emit8(0xE9);
                                    size_t fastJumpDone = buf.getOffset(); buf.emit32(0);
                                    size_t slowStart = buf.getOffset();
                                    for (size_t p : fastSlowJumps) {
                                        buf.patch32(p, static_cast<uint32_t>(slowStart - (p + 4)));
                                    }
                                    int32_t strSlot = allocateStackSlot();
                                    int32_t idxSlot = allocateStackSlot();
                                    emitStoreDisp32(buf, X64Reg::RBP, strSlot, strVal.valueReg);
                                    emitStoreDisp32(buf, X64Reg::RBP, idxSlot, idxVal.valueReg);
                                    JITValue slowVal = emitNativeCall(
                                        reinterpret_cast<uint64_t>(jit_string_char_code_at),
                                        {strSlot, idxSlot}, 0);
                                    emitMovRegRegRaw(buf, dst, slowVal.valueReg);
                                    emitXorReg(buf, dstType);
                                    freeReg(slowVal.valueReg);
                                    if (slowVal.typeReg != X64Reg::RSP) freeReg(slowVal.typeReg);
                                    size_t fastDone = buf.getOffset();
                                    buf.patch32(fastJumpDone, static_cast<uint32_t>(fastDone - (fastJumpDone + 4)));
                                    freeReg(lengthReg);
                                    freeReg(dst);
                                    freeReg(dstType);
                                    freeReg(idxVal.valueReg);
                                    if (idxVal.typeReg != X64Reg::RSP) freeReg(idxVal.typeReg);
                                    freeReg(strVal.valueReg);
                                    if (strVal.typeReg != X64Reg::RSP) freeReg(strVal.typeReg);
                                    JITValue result;
                                    result.valueReg = dst;
                                    result.typeReg = dstType;
                                    return result;
                                }
                                int32_t strValSlot = allocateStackSlot();
                                int32_t strTypeSlot = allocateStackSlot();
                                JITValue strVal = compileExpr(ast, node.children[0]);
                                emitStoreDisp32(buf, X64Reg::RBP, strValSlot, strVal.valueReg);
                                emitStoreDisp32(buf, X64Reg::RBP, strTypeSlot, strVal.typeReg);
                                freeReg(strVal.valueReg);
                                freeReg(strVal.typeReg);
                                int32_t idxValSlot = allocateStackSlot();
                                int32_t idxTypeSlot = allocateStackSlot();
                                JITValue idxVal = compileExpr(ast, node.children[1]);
                                emitStoreDisp32(buf, X64Reg::RBP, idxValSlot, idxVal.valueReg);
                                emitStoreDisp32(buf, X64Reg::RBP, idxTypeSlot, idxVal.typeReg);
                                freeReg(idxVal.valueReg);
                                freeReg(idxVal.typeReg);
                                X64Reg baseReg = allocateReg();
                                X64Reg idxReg = allocateReg();
                                X64Reg tmpReg = allocateReg();
                                X64Reg dst = allocateReg();
                                X64Reg dstType = allocateReg();
                                std::vector<size_t> slowJumps;
                                auto ccJmp = [&](uint8_t opcode) {
                                    buf.emit8(0x0F); buf.emit8(opcode);
                                    slowJumps.push_back(buf.getOffset()); buf.emit32(0);
                                };
                                emitLoadDisp32(buf, baseReg, X64Reg::RBP, strValSlot);
                                emitLoadDisp32(buf, tmpReg, X64Reg::RBP, strTypeSlot);
                                emitCmpRegImm32Raw(buf, tmpReg, 4);
                                ccJmp(0x85);
                                emitTestReg64Raw(buf, baseReg);
                                ccJmp(0x84);
                                emitLoadDisp32(buf, idxReg, X64Reg::RBP, idxValSlot);
                                emitLoadDisp32(buf, tmpReg, X64Reg::RBP, idxTypeSlot);
                                emitCmpRegImm32Raw(buf, tmpReg, 0);
                                ccJmp(0x85);
                                emitTestReg64Raw(buf, idxReg);
                                ccJmp(0x88);
                                emitLoadDisp32Raw(buf, tmpReg, baseReg, -8);
                                emitCmpRegReg64Raw(buf, idxReg, tmpReg);
                                ccJmp(0x8D);
                                emitLoadIndexedByteRaw(buf, dst, baseReg, idxReg);
                                emitXorReg(buf, dstType);
                                buf.emit8(0xE9);
                                size_t fastDoneJump = buf.getOffset(); buf.emit32(0);
                                size_t slowStart = buf.getOffset();
                                for (size_t p : slowJumps) {
                                    buf.patch32(p, static_cast<uint32_t>(slowStart - (p + 4)));
                                }
                                JITValue slowRes = emitNativeCall(
                                    reinterpret_cast<uint64_t>(jit_string_char_code_at),
                                    {strValSlot, idxValSlot}, 0);
                                emitMovRegRegRaw(buf, dst, slowRes.valueReg);
                                emitXorReg(buf, dstType);
                                freeReg(slowRes.valueReg);
                                freeReg(slowRes.typeReg);
                                size_t allDone = buf.getOffset();
                                buf.patch32(fastDoneJump, static_cast<uint32_t>(allDone - (fastDoneJump + 4)));
                                freeReg(baseReg);
                                freeReg(idxReg);
                                freeReg(tmpReg);
                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = dstType;
                                return result;
                            }

                            auto slots = evalArgsToSlots(node.children);
                            slots.resize(static_cast<size_t>(requiredArgs));

                            uint64_t fnPtr = 0;
                            int64_t retType = 4; // Default to String return (Type 4)
                            
                            if (memberName == "toUpperCase") fnPtr = reinterpret_cast<uint64_t>(jit_string_to_upper);
                            else if (memberName == "toLowerCase") fnPtr = reinterpret_cast<uint64_t>(jit_string_to_lower);
                            else if (memberName == "trim") fnPtr = reinterpret_cast<uint64_t>(jit_string_trim);
                            else if (memberName == "split") { fnPtr = reinterpret_cast<uint64_t>(jit_string_split); retType = 5; }
                            else if (memberName == "replace") fnPtr = reinterpret_cast<uint64_t>(jit_string_replace);
                            else if (memberName == "substring" || memberName == "Substring") fnPtr = reinterpret_cast<uint64_t>(jit_string_substring);
                            else if (memberName == "charAt" || memberName == "CharAt") fnPtr = reinterpret_cast<uint64_t>(jit_string_char_at);
                            else if (memberName == "charCodeAt" || memberName == "CharCodeAt") { fnPtr = reinterpret_cast<uint64_t>(jit_string_char_code_at); retType = 0; }
                            else if (memberName == "contains") { fnPtr = reinterpret_cast<uint64_t>(jit_string_contains); retType = 0; }
                            else if (memberName == "indexOf") { fnPtr = reinterpret_cast<uint64_t>(jit_string_index_of); retType = 0; }
                            else if (memberName == "startsWith") { fnPtr = reinterpret_cast<uint64_t>(jit_string_starts_with); retType = 0; }
                            else if (memberName == "endsWith") { fnPtr = reinterpret_cast<uint64_t>(jit_string_ends_with); retType = 0; }
                            else if (memberName == "length" || memberName == "Length") { fnPtr = reinterpret_cast<uint64_t>(jit_string_length); retType = 0; }
                            else if (memberName == "byteLength" || memberName == "ByteLength") { fnPtr = reinterpret_cast<uint64_t>(jit_string_length); retType = 0; }
                            else if (memberName == "join" || memberName == "Join") { fnPtr = reinterpret_cast<uint64_t>(jit_string_join); retType = 4; }
                            else if (memberName == "repeat" || memberName == "Repeat") { fnPtr = reinterpret_cast<uint64_t>(jit_string_repeat); retType = 4; }
                            else if (memberName == "splitJoin" || memberName == "SplitJoin") { fnPtr = reinterpret_cast<uint64_t>(jit_string_join_parts_fast); retType = 4; }
                            else if (memberName == "isValidUtf8" || memberName == "IsValidUtf8") { fnPtr = reinterpret_cast<uint64_t>(jit_string_is_valid_utf8); retType = 0; }
                            else if (memberName == "codePointCount" || memberName == "CodePointCount") { fnPtr = reinterpret_cast<uint64_t>(jit_string_codepoint_count); retType = 0; }
                            else if (memberName == "codePointAt" || memberName == "CodePointAt") { fnPtr = reinterpret_cast<uint64_t>(jit_string_codepoint_at); retType = 0; }
                            else if (memberName == "viewRoot" || memberName == "ViewRoot") { fnPtr = reinterpret_cast<uint64_t>(jit_string_view_root); retType = 0; }
                            else if (memberName == "viewSlice" || memberName == "ViewSlice") { fnPtr = reinterpret_cast<uint64_t>(jit_string_view_slice); retType = 0; }
                            else if (memberName == "viewLength" || memberName == "ViewLength") { fnPtr = reinterpret_cast<uint64_t>(jit_string_view_length); retType = 0; }
                            else if (memberName == "viewByteAt" || memberName == "ViewByteAt") { fnPtr = reinterpret_cast<uint64_t>(jit_string_view_byte_at); retType = 0; }
                            else if (memberName == "viewToString" || memberName == "ViewToString") { fnPtr = reinterpret_cast<uint64_t>(jit_string_view_to_string); retType = 4; }
                            else if (memberName == "viewFree" || memberName == "ViewFree") { fnPtr = reinterpret_cast<uint64_t>(jit_string_view_free); retType = 0; }
                            else if (memberName == "viewActiveCount" || memberName == "ViewActiveCount") { fnPtr = reinterpret_cast<uint64_t>(jit_string_view_active_count); retType = 0; }
                            else {
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'string'");
                            }

                            return emitNativeCall(fnPtr, slots, retType);
                        }

                        if (moduleName == "buffer") {
                            uint64_t fnPtr = 0;
                            int64_t retType = 0;
                            int requiredArgs = 1;
                            if (memberName == "create" || memberName == "Create") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_create); requiredArgs = 1; }
                            else if (memberName == "free" || memberName == "Free") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_free); requiredArgs = 1; }
                            else if (memberName == "clear" || memberName == "Clear") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_clear); requiredArgs = 1; }
                            else if (memberName == "reserve" || memberName == "Reserve") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_reserve); requiredArgs = 2; }
                            else if (memberName == "append" || memberName == "Append") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_append); requiredArgs = 2; }
                            else if (memberName == "appendInt" || memberName == "AppendInt") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_appendInt); requiredArgs = 2; }
                            else if (memberName == "appendChar" || memberName == "AppendChar") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_appendChar); requiredArgs = 2; }
                            else if (memberName == "appendLine" || memberName == "AppendLine") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_appendLine); requiredArgs = 1; }
                            else if (memberName == "appendSpaces" || memberName == "AppendSpaces") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_appendSpaces); requiredArgs = 2; }
                            else if (memberName == "length" || memberName == "Length") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_length); requiredArgs = 1; }
                            else if (memberName == "capacity" || memberName == "Capacity") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_capacity); requiredArgs = 1; }
                            else if (memberName == "getByte" || memberName == "GetByte") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_getByte); requiredArgs = 2; }
                            else if (memberName == "toString" || memberName == "ToString") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_toString); requiredArgs = 1; retType = 4; }
                            else if (memberName == "activeCount" || memberName == "ActiveCount") { fnPtr = reinterpret_cast<uint64_t>(jit_buffer_activeCount); requiredArgs = 0; }
                            else {
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'buffer'");
                            }
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                            if (slots.size() > static_cast<size_t>(requiredArgs)) slots.resize(static_cast<size_t>(requiredArgs));
                            return emitNativeCall(fnPtr, slots, retType);
                        }
                        
                        if (moduleName == "harness") {
                            uint64_t fnPtr = 0;
                            int64_t retType = 0;
                            int requiredArgs = 0;
                            if (memberName == "readLine" || memberName == "ReadLine") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_read_line); requiredArgs = 0; retType = 4; }
                            else if (memberName == "eof" || memberName == "Eof") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_eof); requiredArgs = 0; }
                            else if (memberName == "lastLineTruncated" || memberName == "LastLineTruncated") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_last_line_truncated); requiredArgs = 0; }
                            else if (memberName == "writeLine" || memberName == "WriteLine") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_write_line); requiredArgs = 1; }
                            else if (memberName == "write" || memberName == "Write") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_write); requiredArgs = 1; }
                            else if (memberName == "flush" || memberName == "Flush") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_flush); requiredArgs = 0; }
                            else if (memberName == "log" || memberName == "Log") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_log); requiredArgs = 1; }
                            else if (memberName == "logEvent" || memberName == "LogEvent") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_logEvent); requiredArgs = 3; }
                            else if (memberName == "metricAdd" || memberName == "MetricAdd") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_metricAdd); requiredArgs = 2; }
                            else if (memberName == "metricSet" || memberName == "MetricSet") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_metricSet); requiredArgs = 2; }
                            else if (memberName == "metricGet" || memberName == "MetricGet") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_metricGet); requiredArgs = 1; }
                            else if (memberName == "metricRender" || memberName == "MetricRender") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_metricRender); requiredArgs = 0; retType = 4; }
                            else if (memberName == "metricReset" || memberName == "MetricReset") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_metricReset); requiredArgs = 0; }
                            else if (memberName == "bytesRead" || memberName == "BytesRead") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_bytesRead); requiredArgs = 0; }
                            else if (memberName == "bytesWritten" || memberName == "BytesWritten") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_bytesWritten); requiredArgs = 0; }
                            else if (memberName == "linesRead" || memberName == "LinesRead") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_linesRead); requiredArgs = 0; }
                            else if (memberName == "resetMetrics" || memberName == "ResetMetrics") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_resetMetrics); requiredArgs = 0; }
                            else if (memberName == "listenUnix" || memberName == "ListenUnix") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_listenUnix); requiredArgs = 1; }
                            else if (memberName == "acceptUnix" || memberName == "AcceptUnix") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_acceptUnix); requiredArgs = 0; }
                            else if (memberName == "closeUnix" || memberName == "CloseUnix") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_closeUnix); requiredArgs = 0; }
                            else if (memberName == "env" || memberName == "Env") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_env); requiredArgs = 1; retType = 4; }
                            else if (memberName == "setCapabilities" || memberName == "SetCapabilities") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_setCapabilities); requiredArgs = 1; }
                            else if (memberName == "capabilities" || memberName == "Capabilities") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_capabilities); requiredArgs = 0; }
                            else if (memberName == "jobOpen" || memberName == "JobOpen") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobOpen); requiredArgs = 1; }
                            else if (memberName == "jobClose" || memberName == "JobClose") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobClose); requiredArgs = 1; }
                            else if (memberName == "jobCancel" || memberName == "JobCancel") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobCancel); requiredArgs = 1; }
                            else if (memberName == "jobIsCancelled" || memberName == "JobIsCancelled") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobIsCancelled); requiredArgs = 1; }
                            else if (memberName == "jobActiveCount" || memberName == "JobActiveCount") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobActiveCount); requiredArgs = 0; }
                            else if (memberName == "setMaxJobs" || memberName == "SetMaxJobs") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_setMaxJobs); requiredArgs = 1; }
                            else if (memberName == "sessionOpen" || memberName == "SessionOpen") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_sessionOpen); requiredArgs = 1; }
                            else if (memberName == "sessionClose" || memberName == "SessionClose") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_sessionClose); requiredArgs = 1; }
                            else if (memberName == "sessionExists" || memberName == "SessionExists") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_sessionExists); requiredArgs = 1; }
                            else if (memberName == "sessionCount" || memberName == "SessionCount") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_sessionCount); requiredArgs = 0; }
                            else if (memberName == "runWorker" || memberName == "RunWorker") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_runWorker); requiredArgs = 3; retType = 6; }
                            else if (memberName == "jobStoreInit" || memberName == "JobStoreInit") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobStoreInit); requiredArgs = 1; }
                            else if (memberName == "jobStoreSubmit" || memberName == "JobStoreSubmit") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobStoreSubmit); requiredArgs = 3; retType = 4; }
                            else if (memberName == "jobStoreGet" || memberName == "JobStoreGet") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobStoreGet); requiredArgs = 1; retType = 4; }
                            else if (memberName == "jobStoreList" || memberName == "JobStoreList") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobStoreList); requiredArgs = 2; retType = 4; }
                            else if (memberName == "jobStoreCancel" || memberName == "JobStoreCancel") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobStoreCancel); requiredArgs = 2; retType = 4; }
                            else if (memberName == "jobStoreHealth" || memberName == "JobStoreHealth") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_jobStoreHealth); requiredArgs = 0; retType = 4; }
                            else {
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'harness'");
                            }
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                            if (slots.size() > static_cast<size_t>(requiredArgs)) slots.resize(static_cast<size_t>(requiredArgs));
                            return emitNativeCall(fnPtr, slots, retType);
                        }

                        if (moduleName == "crypto") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            uint64_t fnPtr = 0;
                            int requiredArgs = 0;
                            int64_t retType = 4;
                            if (lowerName == "randombytes") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_random_bytes); requiredArgs = 1; }
                            else if (lowerName == "sha256") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_sha256); requiredArgs = 1; }
                            else if (lowerName == "sha256hex") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_sha256_hex); requiredArgs = 1; }
                            else if (lowerName == "sha512") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_sha512); requiredArgs = 1; }
                            else if (lowerName == "sha512hex") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_sha512_hex); requiredArgs = 1; }
                            else if (lowerName == "hmacsha256") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_hmac_sha256); requiredArgs = 2; }
                            else if (lowerName == "hmacsha256hex") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_hmac_sha256_hex); requiredArgs = 2; }
                            else if (lowerName == "hmacsha512") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_hmac_sha512); requiredArgs = 2; }
                            else if (lowerName == "hmacsha512hex") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_hmac_sha512_hex); requiredArgs = 2; }
                            else if (lowerName == "pbkdf2hmacsha256") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_pbkdf2_hmac_sha256); requiredArgs = 4; }
                            else if (lowerName == "pbkdf2hmacsha256hex") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_pbkdf2_hmac_sha256_hex); requiredArgs = 4; }
                            else if (lowerName == "pbkdf2hmacsha512") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_pbkdf2_hmac_sha512); requiredArgs = 4; }
                            else if (lowerName == "pbkdf2hmacsha512hex") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_pbkdf2_hmac_sha512_hex); requiredArgs = 4; }
                            else if (lowerName == "hkdfsha256") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_hkdf_sha256); requiredArgs = 4; }
                            else if (lowerName == "constanttimeequal") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_constant_time_equal); requiredArgs = 2; retType = 0; }
                            else if (lowerName == "chacha20poly1305encrypt") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_chacha20_poly1305_encrypt); requiredArgs = 4; }
                            else if (lowerName == "chacha20poly1305decrypt") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_chacha20_poly1305_decrypt); requiredArgs = 4; }
                            else if (lowerName == "hexencode") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_hex_encode); requiredArgs = 1; }
                            else if (lowerName == "hexdecode") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_hex_decode); requiredArgs = 1; }
                            else if (lowerName == "base64encode") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_base64_encode); requiredArgs = 1; }
                            else if (lowerName == "base64decode") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_base64_decode); requiredArgs = 1; }
                            else if (lowerName == "base64urlencode") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_base64url_encode); requiredArgs = 1; }
                            else if (lowerName == "base64urldecode") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_base64url_decode); requiredArgs = 1; }
                            else {
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'crypto'");
                            }
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                            if (slots.size() > static_cast<size_t>(requiredArgs)) slots.resize(static_cast<size_t>(requiredArgs));
                            return emitNativeCall(fnPtr, slots, retType);
                        }

                        if (moduleName == "json" && (memberName == "PointerGet" || memberName == "pointerGet")) {
                            auto slots = evalTypedArgsToSlots(node.children, 2);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_pointer_get), slots, -1);
                        }
                        if (moduleName == "json" && (memberName == "MergePatch" || memberName == "mergePatch")) {
                            auto slots = evalTypedArgsToSlots(node.children, 2);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_merge_patch), slots, -1);
                        }

                        if (moduleName == "json" && (memberName == "Stringify" || memberName == "stringify")) {
                            CodeBuffer& buf = codegen.getCode();
                            if (node.children.empty()) {
                                X64Reg dst = allocateReg();
                                emitMovImm64(buf, dst, reinterpret_cast<uint64_t>(jit_alloc_immortal_string("null")));
                                JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 4);
                                return result;
                            }
                            JITValue argVal = compileExpr(ast, node.children[0]);
                            int32_t valSlot = allocateStackSlot();
                            int32_t typeSlot = allocateStackSlot();

                            bool vHi = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            buf.emit8(0x48 | (vHi ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(valSlot));

                            bool tHi = static_cast<uint8_t>(argVal.typeReg) >= 8;
                            buf.emit8(0x48 | (tHi ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.typeReg) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(typeSlot));

                            freeReg(argVal.valueReg);
                            freeReg(argVal.typeReg);

                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x56); buf.emit8(0x57);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                            buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);

                            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_json_stringify_typed));

                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);

                            int32_t retSlot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                            buf.emit8(0x5F); buf.emit8(0x5E);
                            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                            X64Reg dst = allocateReg();
                            bool dstHi = static_cast<uint8_t>(dst) >= 8;
                            buf.emit8(0x48 | (dstHi ? 0x04 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(retSlot));

                            JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                            emitMovImm64(buf, result.typeReg, 4);
                            return result;
                        }

                        if (moduleName == "json" && (memberName == "StreamCreate" || memberName == "streamCreate" ||
                                                     memberName == "StreamFree" || memberName == "streamFree" ||
                                                     memberName == "StreamReset" || memberName == "streamReset" ||
                                                     memberName == "StreamFeed" || memberName == "streamFeed" ||
                                                     memberName == "StreamFinish" || memberName == "streamFinish" ||
                                                     memberName == "StreamStatus" || memberName == "streamStatus" ||
                                                     memberName == "StreamTokenCount" || memberName == "streamTokenCount" ||
                                                     memberName == "StreamError" || memberName == "streamError")) {
                            uint64_t fnPtr = 0;
                            int64_t retType = 0;
                            int requiredArgs = 1;
                            if (memberName == "StreamCreate" || memberName == "streamCreate") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_create); requiredArgs = 0; }
                            else if (memberName == "StreamFree" || memberName == "streamFree") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_free); }
                            else if (memberName == "StreamReset" || memberName == "streamReset") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_reset); }
                            else if (memberName == "StreamFeed" || memberName == "streamFeed") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_feed); requiredArgs = 2; }
                            else if (memberName == "StreamFinish" || memberName == "streamFinish") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_finish); }
                            else if (memberName == "StreamStatus" || memberName == "streamStatus") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_status); }
                            else if (memberName == "StreamTokenCount" || memberName == "streamTokenCount") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_token_count); }
                            else if (memberName == "StreamError" || memberName == "streamError") { fnPtr = reinterpret_cast<uint64_t>(jit_json_stream_error); retType = 4; }
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                            if (slots.size() > static_cast<size_t>(requiredArgs)) slots.resize(static_cast<size_t>(requiredArgs));
                            return emitNativeCall(fnPtr, slots, retType);
                        }
                        if (moduleName == "json" && (memberName == "ScanToken" || memberName == "scanToken")) {
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < 2) padSlotZero(slots);
                            slots.resize(2);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_scan_token), slots, 6);
                        }
                        if (moduleName == "json" && (memberName == "Tokenize" || memberName == "tokenize")) {
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < 1) padSlotZero(slots);
                            slots.resize(1);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_tokenize), slots, 5);
                        }
                        if (moduleName == "json" && (memberName == "IsValid" || memberName == "isValid")) {
                            auto slots = evalArgsToSlots(node.children);
                            while (slots.size() < 1) padSlotZero(slots);
                            slots.resize(1);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_is_valid), slots, 0);
                        }
                        if (moduleName == "json" && (memberName == "LastError" || memberName == "lastError")) {
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_last_error), {}, 4);
                        }

                        if (moduleName == "json" && (memberName == "ParseJSON" || memberName == "ParseJSONString" || memberName == "StreamValue" || memberName == "streamValue")) {
                            jit_json_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();
                            if (node.children.empty()) {
                                X64Reg dst = allocateReg();
                                emitMovImm64(buf, dst, 0); // nil
                                JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 0); // nil type
                                return result;
                            }
                            JITValue argVal = compileExpr(ast, node.children[0]);
                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                            bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3) | 7);

                            // Step 1: Align Stack for CALL
                            buf.emit8(0x53); // push rbx
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                            // Step 2: Prepare second argument (RSI) as address of type slot
                            // We use ONE 16-byte slot: [rbp + slot] for Value, [rbp + slot + 8] for Type
                            int32_t slot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xB5);
                            buf.emit32(static_cast<uint32_t>(slot + 8)); // address of type field
                            
                            // Step 3: Call the function (first arg RDI already set)
                            if (memberName == "ParseJSON") {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_parse_file));
                            } else if (memberName == "StreamValue" || memberName == "streamValue") {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_stream_value));
                            } else {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_parse_string));
                            }
                            buf.emit8(0xFF); buf.emit8(0xD0);
                            
                            // Step 4: Restore Stack Pointer
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                            buf.emit8(0x5B); // pop rbx

                            // RAX = ptr. Type already in [rbp + slot + 8].

                            // Step 5: Save RAX to Value part of the slot
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(slot));

                            // Step 6: Restore scratch registers
                            buf.emit8(0x41); buf.emit8(0x5B); // pop r11
                            buf.emit8(0x41); buf.emit8(0x5A); // pop r10
                            buf.emit8(0x41); buf.emit8(0x59); // pop r9
                            buf.emit8(0x41); buf.emit8(0x58); // pop r8
                            buf.emit8(0x5A); // pop rdx
                            buf.emit8(0x59); // pop rcx
                            buf.emit8(0x58); // pop rax

                            freeReg(argVal.valueReg); freeReg(argVal.typeReg);

                            // Step 7: Restore results to fresh registers for use in JIT
                            X64Reg dstPtr = allocateReg();
                            X64Reg dstType = allocateReg();

                            // mov dstPtr, [rbp + slot]
                            buf.emit8(0x48 | (static_cast<uint8_t>(dstPtr) >= 8 ? 0x01 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dstPtr) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(slot));

                            // mov dstType, [rbp + slot + 8]
                            buf.emit8(0x48 | (static_cast<uint8_t>(dstType) >= 8 ? 0x01 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dstType) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(slot + 8));

                            JITValue result; 
                            result.valueReg = dstPtr; 
                            result.typeReg = dstType;

                            return result;
                        }

                        if (moduleName == "claw") {
                            jit_claw_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();

                            if (memberName == "CrawlFile" || memberName == "CrawlString") {
                                if (node.children.empty()) {
                                    X64Reg dst = allocateReg();
                                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                                    emitMovImm64(buf, X64Reg::RDI, 0);
                                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_alloc_array));
                                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                    buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                                    buf.emit8(0x89); buf.emit8(0xC0 | (static_cast<uint8_t>(dst) & 0x7));
                                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                                    JITValue result;
                                    result.valueReg = dst;
                                    result.typeReg = allocateReg();
                                    emitMovImm64(buf, result.typeReg, 5); // Array
                                    return result;
                                }

                                JITValue argVal = compileExpr(ast, node.children[0]);
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                // Align Stack
                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                                buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3) | 7); // RDI = argVal

                                if (memberName == "CrawlFile") {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_crawl_file));
                                } else {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_crawl_string));
                                }
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                // Restore Stack
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(argVal.valueReg);
                                freeReg(argVal.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 5); // Array
                                return result;
                            }

                            if (memberName == "Select" || memberName == "SaveCSV" || memberName == "SaveJSON") {
                                if (node.children.size() < 2) {
                                    throw std::runtime_error("Unknown stdlib method '" + memberName + "' with invalid arguments on module 'claw'");
                                }
                                auto slots = evalArgsToSlots(node.children);
                                slots.resize(2);
                                uint64_t fnPtr = reinterpret_cast<uint64_t>(jit_claw_save_json);
                                int64_t retType = 1;
                                if (memberName == "Select") {
                                    fnPtr = reinterpret_cast<uint64_t>(jit_claw_select);
                                    retType = 5;
                                } else if (memberName == "SaveCSV") {
                                    fnPtr = reinterpret_cast<uint64_t>(jit_claw_save_csv);
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            }
                        }

                        if (moduleName == "time") {
                            CodeBuffer& buf = codegen.getCode();
                            if (memberName == "millis" || memberName == "Millis" ||
                                memberName == "nanos" || memberName == "Nanos" ||
                                memberName == "nano" || memberName == "Nano" ||
                                memberName == "micros" || memberName == "Micros" ||
                                memberName == "timestamp" || memberName == "Timestamp" ||
                                memberName == "clock" || memberName == "Clock") {
                                uint64_t fnPtr = 0;
                                int64_t retType = 0; // Int
                                if (memberName == "millis" || memberName == "Millis") fnPtr = reinterpret_cast<uint64_t>(jit_time_millis);
                                else if (memberName == "nanos" || memberName == "Nanos" || memberName == "nano" || memberName == "Nano") fnPtr = reinterpret_cast<uint64_t>(jit_time_nanos);
                                else if (memberName == "micros" || memberName == "Micros") fnPtr = reinterpret_cast<uint64_t>(jit_time_micros);
                                else if (memberName == "timestamp" || memberName == "Timestamp") fnPtr = reinterpret_cast<uint64_t>(jit_time_timestamp);
                                else if (memberName == "clock" || memberName == "Clock") { fnPtr = reinterpret_cast<uint64_t>(jit_time_clock); retType = 1; }
                                if (retType == 0 && !regInUse[static_cast<int>(X64Reg::RAX)]) {
                                    static const X64Reg kFastCallerSaved[] = {
                                        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                                        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                                    };
                                    bool fastOk = true;
                                    for (X64Reg r : kFastCallerSaved) {
                                        if (regInUse[static_cast<int>(r)] || regPinned[static_cast<int>(r)]) {
                                            fastOk = false;
                                            break;
                                        }
                                    }
                                    if (fastOk) {
                                        if (fnPtr == reinterpret_cast<uint64_t>(jit_time_nanos) &&
                                            compilingStandaloneFn && jit_tsc_timer_ready()) {
                                            buf.emit8(0x0F); buf.emit8(0x31);
                                            buf.emit8(0x48); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(0x20);
                                            buf.emit8(0x48); buf.emit8(0x09); buf.emit8(0xD0);
                                            emitMovImm64(buf, X64Reg::RCX, g_jitTscMul);
                                            buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xE1);
                                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD0);
                                        } else {
                                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08);
                                            emitCallAddress(buf, fnPtr);
                                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08);
                                        }
                                        regInUse[static_cast<int>(X64Reg::RAX)] = true;
                                        regAllocOrder.push_back(X64Reg::RAX);
                                        X64Reg typeReg = allocateReg();
                                        emitXorReg(buf, typeReg);
                                        JITValue fastResult;
                                        fastResult.valueReg = X64Reg::RAX;
                                        fastResult.typeReg = typeReg;
                                        return fastResult;
                                    }
                                }
                                return emitNativeCall(fnPtr, {}, retType, false);
                            } else if (memberName == "sleep" || memberName == "Sleep") {
                                JITValue arg = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool valHigh = static_cast<uint8_t>(arg.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.valueReg) & 0x7) << 3) | 7);

                                bool typeHigh = static_cast<uint8_t>(arg.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.typeReg) & 0x7) << 3) | 6);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_time_sleep));

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);

                                JITValue result;
                                result.valueReg = allocateReg();
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.valueReg, 0);
                                emitMovImm64(buf, result.typeReg, 3); // Nil
                                return result;
                            } else if (memberName == "format" || memberName == "Format") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_format), slots, 4); // String
                            } else if (memberName == "parseIso8601" || memberName == "ParseIso8601" || memberName == "parseiso8601") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_parse_iso8601), slots, 0);
                            } else if (memberName == "formatIso8601" || memberName == "FormatIso8601" || memberName == "formatiso8601") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_format_iso8601), slots, 4);
                            } else if (memberName == "year" || memberName == "month" || memberName == "day" ||
                                       memberName == "hour" || memberName == "minute" || memberName == "second") {
                                int64_t partId = 0;
                                if (memberName == "month") partId = 1;
                                else if (memberName == "day") partId = 2;
                                else if (memberName == "hour") partId = 3;
                                else if (memberName == "minute") partId = 4;
                                else if (memberName == "second") partId = 5;
                                int32_t s = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(s));
                                buf.emit32(static_cast<uint32_t>(partId));
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_part), {s}, 0); // Int
                            }
                        }

                        if (moduleName == "math") {
                            CodeBuffer& buf = codegen.getCode();
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            if (lowerName == "pi" || lowerName == "e") {
                                double val = lowerName == "pi" ? 3.14159265358979323846 : 2.71828182845904523536;
                                uint64_t bits;
                                std::memcpy(&bits, &val, sizeof(bits));
                                JITValue result;
                                result.valueReg = allocateReg();
                                result.typeReg = allocateReg();
                                bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                                buf.emit64(bits);
                                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                                buf.emit64(1); // Float
                                return result;
                            }
                            if (lowerName == "seed") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_math_seed), slots, 0);
                            }
                            if (lowerName == "random") {
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_math_random));

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 1); // Float
                                return result;
                            } else if (lowerName == "randomint") {
                                size_t nArgs = node.children.size();
                                auto slots = evalTypedArgsToSlots(node.children, 2);
                                padSlotImm(slots, static_cast<int32_t>(nArgs));
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_math_random_int), slots, 0); // Int
                            } else if (lowerName == "pow" || lowerName == "min" || lowerName == "max" || lowerName == "atan2") {
                                auto slots = evalTypedArgsToSlots(node.children, 2);
                                uint64_t fnPtr = 0;
                                if (lowerName == "pow") fnPtr = reinterpret_cast<uint64_t>(jit_math_pow);
                                else if (lowerName == "min") fnPtr = reinterpret_cast<uint64_t>(jit_math_min);
                                else if (lowerName == "max") fnPtr = reinterpret_cast<uint64_t>(jit_math_max);
                                else if (lowerName == "atan2") fnPtr = reinterpret_cast<uint64_t>(jit_math_atan2);
                                return emitNativeCall(fnPtr, slots, 1); // Float
                            } else {
                                JITValue arg = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);

                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool valHigh = static_cast<uint8_t>(arg.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.valueReg) & 0x7) << 3) | 7);

                                bool typeHigh = static_cast<uint8_t>(arg.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.typeReg) & 0x7) << 3) | 6);

                                uint64_t fnPtr = 0;
                                if (lowerName == "sqrt") fnPtr = reinterpret_cast<uint64_t>(jit_math_sqrt);
                                else if (lowerName == "abs") fnPtr = reinterpret_cast<uint64_t>(jit_math_abs);
                                else if (lowerName == "floor") fnPtr = reinterpret_cast<uint64_t>(jit_math_floor);
                                else if (lowerName == "ceil") fnPtr = reinterpret_cast<uint64_t>(jit_math_ceil);
                                else if (lowerName == "round") fnPtr = reinterpret_cast<uint64_t>(jit_math_round);
                                else if (lowerName == "sin") fnPtr = reinterpret_cast<uint64_t>(jit_math_sin);
                                else if (lowerName == "cos") fnPtr = reinterpret_cast<uint64_t>(jit_math_cos);
                                else if (lowerName == "tan") fnPtr = reinterpret_cast<uint64_t>(jit_math_tan);
                                else if (lowerName == "asin") fnPtr = reinterpret_cast<uint64_t>(jit_math_asin);
                                else if (lowerName == "acos") fnPtr = reinterpret_cast<uint64_t>(jit_math_acos);
                                else if (lowerName == "atan") fnPtr = reinterpret_cast<uint64_t>(jit_math_atan);
                                else if (lowerName == "log") fnPtr = reinterpret_cast<uint64_t>(jit_math_log);
                                else if (lowerName == "log10") fnPtr = reinterpret_cast<uint64_t>(jit_math_log10);
                                else if (lowerName == "exp") fnPtr = reinterpret_cast<uint64_t>(jit_math_exp);
                                else throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'math'");

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitCallAddress(buf, fnPtr);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 1); // Float
                                return result;
                            }
                        }

                        if (moduleName == "io") {
                            jit_csv_source_dir = sourceDir;
                            if (memberName == "ReadFile" || memberName == "readFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_read_file), slots, 4);
                            }
                            if (memberName == "WriteFile" || memberName == "writeFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_write_file), slots, 0);
                            }
                            if (memberName == "AppendFile" || memberName == "appendFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_append_file), slots, 0);
                            }
                            if (memberName == "WriteFileAtomic" || memberName == "writeFileAtomic") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_write_file_atomic), slots, 0);
                            }
                            if (memberName == "FileExists" || memberName == "fileExists") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_fs_path_exists), slots, 0);
                            }
                            if (memberName == "ReadLine" || memberName == "readLine") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_read_line), slots, 4);
                            }
                            if (memberName == "Input" || memberName == "input") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_input), slots, 4);
                            }
                        }

                        if (moduleName == "system" || moduleName == "net" || moduleName == "sync") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (moduleName == "system") {
                                if (lowerName == "fileopen") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_open), 2, 0);
                                if (lowerName == "fileread") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_read), 2, 4);
                                if (lowerName == "filewrite") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_write), 2, 0);
                                if (lowerName == "fileseek") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_seek), 3, 0);
                                if (lowerName == "fileclose") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_close), 1, 0);
                                if (lowerName == "fileflush") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_flush), 1, 0);
                                if (lowerName == "filesize") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_size), 1, 0);
                                if (lowerName == "fileexists") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_exists), 1, 0);
                                if (lowerName == "isdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_is_dir), 1, 0);
                                if (lowerName == "isfile") return dispatch(reinterpret_cast<uint64_t>(jit_sys_is_file), 1, 0);
                                if (lowerName == "listdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_list_dir), 1, 5);
                                if (lowerName == "mkdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_mkdir), 1, 0);
                                if (lowerName == "mkdirall") return dispatch(reinterpret_cast<uint64_t>(jit_sys_mkdir_all), 1, 0);
                                if (lowerName == "remove") return dispatch(reinterpret_cast<uint64_t>(jit_sys_remove), 1, 0);
                                if (lowerName == "removeall") return dispatch(reinterpret_cast<uint64_t>(jit_sys_remove_all), 1, 0);
                                if (lowerName == "rename") return dispatch(reinterpret_cast<uint64_t>(jit_sys_rename), 2, 0);
                                if (lowerName == "cwd") return dispatch(reinterpret_cast<uint64_t>(jit_sys_cwd), 0, 4);
                                if (lowerName == "chdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_chdir), 1, 0);
                                if (lowerName == "args" || lowerName == "argv") return dispatch(reinterpret_cast<uint64_t>(jit_sys_args), 0, 5);
                                if (lowerName == "env" || lowerName == "getenv") return dispatch(reinterpret_cast<uint64_t>(jit_sys_env), 1, 4);
                                if (lowerName == "setenv") return dispatch(reinterpret_cast<uint64_t>(jit_sys_set_env), 2, 0);
                                if (lowerName == "pid") return dispatch(reinterpret_cast<uint64_t>(jit_sys_pid), 0, 0);
                                if (lowerName == "waitsignal") return dispatch(reinterpret_cast<uint64_t>(jit_sys_wait_signal), 1, 0);
                                if (lowerName == "exit") return dispatch(reinterpret_cast<uint64_t>(jit_sys_exit), 1, 0);
                                if (lowerName == "runprocess") return dispatch(reinterpret_cast<uint64_t>(jit_sys_run_process), 4, 6);
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'system'");
                            }
                            if (moduleName == "net") {
                                if (lowerName == "tcplisten" || lowerName == "listen") return dispatch(reinterpret_cast<uint64_t>(jit_net_tcp_listen), 2, 0);
                                if (lowerName == "tcpconnect" || lowerName == "connect") return dispatch(reinterpret_cast<uint64_t>(jit_net_tcp_connect), 2, 0);
                                if (lowerName == "tcpaccept" || lowerName == "accept") return dispatch(reinterpret_cast<uint64_t>(jit_net_tcp_accept), 1, 0);
                                if (lowerName == "unixlisten") return dispatch(reinterpret_cast<uint64_t>(jit_net_unix_listen), 1, 0);
                                if (lowerName == "unixconnect") return dispatch(reinterpret_cast<uint64_t>(jit_net_unix_connect), 1, 0);
                                if (lowerName == "unixaccept") return dispatch(reinterpret_cast<uint64_t>(jit_net_unix_accept), 1, 0);
                                if (lowerName == "send") return dispatch(reinterpret_cast<uint64_t>(jit_net_send), 2, 0);
                                if (lowerName == "recv") return dispatch(reinterpret_cast<uint64_t>(jit_net_recv), 2, 4);
                                if (lowerName == "close") return dispatch(reinterpret_cast<uint64_t>(jit_net_close), 1, 0);
                                if (lowerName == "localport") return dispatch(reinterpret_cast<uint64_t>(jit_net_local_port), 1, 0);
                                if (lowerName == "settimeout") return dispatch(reinterpret_cast<uint64_t>(jit_net_set_timeout), 2, 0);
                                if (lowerName == "udpbind") return dispatch(reinterpret_cast<uint64_t>(jit_net_udp_bind), 2, 0);
                                if (lowerName == "udpsendto") return dispatch(reinterpret_cast<uint64_t>(jit_net_udp_send_to), 4, 0);
                                if (lowerName == "udprecvfrom") return dispatch(reinterpret_cast<uint64_t>(jit_net_udp_recv_from), 2, 6);
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'net'");
                            }
                            if (lowerName == "mutexcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_create), 0, 0);
                            if (lowerName == "mutexlock") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_lock), 1, 0);
                            if (lowerName == "mutexunlock") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_unlock), 1, 0);
                            if (lowerName == "mutexfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_free), 1, 0);
                            if (lowerName == "mutexislocked") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_is_locked), 1, 0);
                            if (lowerName == "semcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_create), 1, 0);
                            if (lowerName == "semwait") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_wait), 1, 0);
                            if (lowerName == "sempost") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_post), 1, 0);
                            if (lowerName == "semfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_free), 1, 0);
                            if (lowerName == "channelcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_create), 1, 0);
                            if (lowerName == "channelsend") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_send), 2, 0);
                            if (lowerName == "channelrecv") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_recv), 1, 0);
                            if (lowerName == "channeltryrecv") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_try_recv), 1, 0);
                            if (lowerName == "channelclose") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_close), 1, 0);
                            if (lowerName == "channelfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_free), 1, 0);
                            if (lowerName == "channelsize") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_size), 1, 0);
                            if (lowerName == "cancelcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_create), 0, 0);
                            if (lowerName == "cancel") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_set), 1, 0);
                            if (lowerName == "iscancelled" || lowerName == "isset") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_is_set), 1, 0);
                            if (lowerName == "cancelfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_free), 1, 0);
                            if (lowerName == "atomiccreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_create), 1, 0);
                            if (lowerName == "atomicadd") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_add), 2, 0);
                            if (lowerName == "atomicget") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_get), 1, 0);
                            if (lowerName == "atomicset") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_set), 2, 0);
                            if (lowerName == "atomiccas") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_cas), 3, 0);
                            if (lowerName == "rwlockcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_create), 0, 0);
                            if (lowerName == "rwlocklockread") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_lock_read), 1, 0);
                            if (lowerName == "rwlocklockwrite") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_lock_write), 1, 0);
                            if (lowerName == "rwlockunlockread") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_unlock_read), 1, 0);
                            if (lowerName == "rwlockunlockwrite") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_unlock_write), 1, 0);
                            if (lowerName == "rwlockfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_free), 1, 0);
                            if (lowerName == "rwlockislocked") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_is_locked), 1, 0);
                            if (lowerName == "waitgroupcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_create), 0, 0);
                            if (lowerName == "waitgroupadd") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_add), 2, 0);
                            if (lowerName == "waitgroupdone") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_done), 1, 0);
                            if (lowerName == "waitgroupwait") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_wait), 1, 0);
                            if (lowerName == "waitgroupcount") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_count), 1, 0);
                            if (lowerName == "waitgroupfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_free), 1, 0);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'sync'");
                        }

                        if (moduleName == "orchestrator") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (lowerName == "create") return dispatch(reinterpret_cast<uint64_t>(jit_orch_create), 2, 0);
                            if (lowerName == "setcwd") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_cwd), 2, 0);
                            if (lowerName == "setenv") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_env), 3, 0);
                            if (lowerName == "setcapabilities") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_capabilities), 2, 0);
                            if (lowerName == "settimeout") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_timeout), 2, 0);
                            if (lowerName == "setmaxoutputbytes") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_max_output), 2, 0);
                            if (lowerName == "setcanceltoken") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_cancel_token), 2, 0);
                            if (lowerName == "start") return dispatch(reinterpret_cast<uint64_t>(jit_orch_start), 1, 0);
                            if (lowerName == "status") return dispatch(reinterpret_cast<uint64_t>(jit_orch_status), 1, 6);
                            if (lowerName == "wait") return dispatch(reinterpret_cast<uint64_t>(jit_orch_wait), 2, 6);
                            if (lowerName == "readstdout") return dispatch(reinterpret_cast<uint64_t>(jit_orch_read_stdout), 2, 4);
                            if (lowerName == "readstderr") return dispatch(reinterpret_cast<uint64_t>(jit_orch_read_stderr), 2, 4);
                            if (lowerName == "signal") return dispatch(reinterpret_cast<uint64_t>(jit_orch_signal), 2, 0);
                            if (lowerName == "cancel") return dispatch(reinterpret_cast<uint64_t>(jit_orch_cancel), 2, 6);
                            if (lowerName == "close") return dispatch(reinterpret_cast<uint64_t>(jit_orch_close), 1, 0);
                            if (lowerName == "activecount") return dispatch(reinterpret_cast<uint64_t>(jit_orch_active_count), 0, 0);
                            if (lowerName == "health") return dispatch(reinterpret_cast<uint64_t>(jit_orch_health), 0, 6);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'orchestrator'");
                        }

                        if (moduleName == "ai") {
                            jit_csv_source_dir = sourceDir;
                            if (memberName == "Zeros" || memberName == "zeros") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_zeros), slots, 5);
                            }
                            if (memberName == "Ones" || memberName == "ones") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_ones), slots, 5);
                            }
                            if (memberName == "Full" || memberName == "full") {
                                auto slots = evalArgsToSlots(node.children);
                                if (slots.size() == 2) {
                                    int32_t valSlot = slots[1];
                                    slots[1] = allocateStackSlot();
                                    CodeBuffer& b = codegen.getCode();
                                    b.emit8(0x48); b.emit8(0xC7); b.emit8(0x85);
                                    b.emit32(static_cast<uint32_t>(slots[1]));
                                    b.emit32(0);
                                    slots.push_back(valSlot);
                                }
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_full), slots, 5);
                            }
                            if (memberName == "RandN" || memberName == "randn") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_randn), slots, 5);
                            }
                            if (memberName == "RandU" || memberName == "randu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_randu), slots, 5);
                            }
                            if (memberName == "Add" || memberName == "add") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_add), slots, 5);
                            }
                            if (memberName == "Sub" || memberName == "sub") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sub), slots, 5);
                            }
                            if (memberName == "Mul" || memberName == "mul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mul), slots, 5);
                            }
                            if (memberName == "Div" || memberName == "div") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_div), slots, 5);
                            }
                            if (memberName == "Scale" || memberName == "scale") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_scale), slots, 5);
                            }
                            if (memberName == "Sum" || memberName == "sum") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sum), slots, 1);
                            }
                            if (memberName == "Mean" || memberName == "mean") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mean), slots, 1);
                            }
                            if (memberName == "Max" || memberName == "max") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_max), slots, 1);
                            }
                            if (memberName == "Min" || memberName == "min") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_min), slots, 1);
                            }
                            if (memberName == "Argmax" || memberName == "argmax") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_argmax), slots, 0);
                            }
                            if (memberName == "Argmin" || memberName == "argmin") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_argmin), slots, 0);
                            }
                            if (memberName == "Dot" || memberName == "dot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_dot), slots, 1);
                            }
                            if (memberName == "MatMul" || memberName == "matMul" || memberName == "matmul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 5) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_matmul), slots, 5);
                            }
                            if (memberName == "Transpose" || memberName == "transpose") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_transpose), slots, 5);
                            }
                            if (memberName == "ReLU" || memberName == "relu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_relu), slots, 5);
                            }
                            if (memberName == "Sigmoid" || memberName == "sigmoid") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sigmoid), slots, 5);
                            }
                            if (memberName == "Tanh" || memberName == "tanh") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_tanh), slots, 5);
                            }
                            if (memberName == "Softmax" || memberName == "softmax") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_softmax), slots, 5);
                            }
                            if (memberName == "Sequential" || memberName == "sequential") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sequential), slots, 0);
                            }
                            if (memberName == "train" || memberName == "Train") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_train), slots, 1);
                            }
                            if (memberName == "predict" || memberName == "Predict") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_predict), slots, 5);
                            }
                            if (memberName == "loadModel" || memberName == "LoadModel") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_load_model), slots, 0);
                            }
                            if (memberName == "saveModel" || memberName == "SaveModel") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_save_model), slots, 0);
                            }
                            if (memberName == "getModelInfo" || memberName == "GetModelInfo") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_get_model_info), slots, 5);
                            }
                            if (memberName == "LeakyReLU" || memberName == "leakyrelu" || memberName == "leakyReLU") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_leaky_relu), slots, 5);
                            }
                            if (memberName == "GELU" || memberName == "gelu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_gelu), slots, 5);
                            }
                            if (memberName == "SiLU" || memberName == "silu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_silu), slots, 5);
                            }
                            if (memberName == "Layer" || memberName == "layer") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_layer), slots, 5);
                            }
                            if (memberName == "Linear" || memberName == "linear") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_linear), slots, 5);
                            }
                            if (memberName == "Dropout" || memberName == "dropout") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_dropout), slots, 5);
                            }
                            if (memberName == "LayerNorm" || memberName == "layerNorm" || memberName == "layernorm") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_layer_norm), slots, 5);
                            }
                            if (memberName == "MSELoss" || memberName == "mseLoss" || memberName == "mseloss" || memberName == "mse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mse_loss), slots, 1);
                            }
                            if (memberName == "L1Loss" || memberName == "l1Loss" || memberName == "l1loss" || memberName == "l1") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_l1_loss), slots, 1);
                            }
                            if (memberName == "BCELoss" || memberName == "bceLoss" || memberName == "bceloss" || memberName == "bce") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_bce_loss), slots, 1);
                            }
                            if (memberName == "CrossEntropyLoss" || memberName == "crossEntropyLoss" || memberName == "crossentropy") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_cross_entropy_loss), slots, 1);
                            }
                            if (memberName == "HuberLoss" || memberName == "huberLoss" || memberName == "huberloss") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_huber_loss), slots, 1);
                            }
                            if (memberName == "OneHot" || memberName == "oneHot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_one_hot), slots, 5);
                            }
                            if (memberName == "Shape" || memberName == "shape") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_shape), slots, 0);
                            }
                            if (memberName == "Flatten" || memberName == "flatten") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_flatten), slots, 5);
                            }
                            if (memberName == "SampleToken" || memberName == "sampleToken") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sample_token), slots, 0);
                            }
                            if (memberName == "Embedding" || memberName == "embedding") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_embedding), slots, 5);
                            }
                            if (memberName == "TopK" || memberName == "topK") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_top_k), slots, 5);
                            }
                            if (memberName == "XavierInit" || memberName == "xavierInit") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_xavier_init), slots, 5);
                            }
                            if (memberName == "HeInit" || memberName == "heInit") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_he_init), slots, 5);
                            }
                            if (memberName == "SGDUpdate" || memberName == "sgdUpdate") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sgd_update), slots, 5);
                            }
                            if (memberName == "AdamUpdate" || memberName == "adamUpdate") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 9) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_adam_update), slots, 5);
                            }
                            if (memberName == "ClipGradNorm" || memberName == "clipGradNorm") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_clip_grad_norm), slots, 5);
                            }
                            if (memberName == "numLayers" || memberName == "NumLayers") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_model_num_layers), slots, 0);
                            }
                        }

                        if (moduleName == "http") {
                            if (memberName == "Server" || memberName == "server") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_create), slots, 0);
                            }
                            if (memberName == "Response" || memberName == "response") {
                                std::vector<NodeIndex> statusArgs;
                                if (!node.children.empty()) statusArgs.push_back(node.children[0]);
                                auto slots = evalArgsToSlots(statusArgs);
                                while (slots.size() < 1) padSlotZero(slots);
                                if (node.children.size() > 1) {
                                    auto headerSlot = evalArgsToSlots({node.children[1]});
                                    slots.push_back(headerSlot.empty() ? 0 : headerSlot[0]);
                                } else {
                                    padSlotZero(slots);
                                }
                                std::vector<NodeIndex> bodyArgs;
                                if (node.children.size() > 2) bodyArgs.push_back(node.children[2]);
                                auto typedBody = evalTypedArgsToSlots(bodyArgs, 1);
                                slots.insert(slots.end(), typedBody.begin(), typedBody.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_response), slots, 6);
                            }
                            if (memberName == "Request" || memberName == "request") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 5) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_request), slots, 6);
                            }
                            if (memberName == "Stats" || memberName == "stats") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_stats), slots, 6);
                            }
                            if (memberName == "get" || memberName == "Get") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_get), slots, 6);
                            }
                            if (memberName == "post" || memberName == "Post") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_post), slots, 6);
                            }
                            if (memberName == "parse" || memberName == "Parse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_parse), slots, 6);
                            }
                            if (memberName == "stringify" || memberName == "Stringify") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stringify), slots, 4);
                            }
                            if (memberName == "route" || memberName == "Route") {
                                if (node.children.size() >= 4) {
                                    std::vector<int32_t> prefix = evalArgsToSlots(
                                        {node.children[0], node.children[1], node.children[2]});
                                    auto handler = evalTypedArgsToSlots({node.children[3]}, 1);
                                    prefix.insert(prefix.end(), handler.begin(), handler.end());
                                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_route), prefix, 0);
                                }
                                if (node.children.size() < 3) {
                                    throw std::runtime_error("http.route requires (method, path, handler) or (server, method, path, handler)");
                                }
                                std::vector<int32_t> prefix = evalArgsToSlots({node.children[0], node.children[1]});
                                auto handler = evalTypedArgsToSlots({node.children[2]}, 1);
                                prefix.insert(prefix.end(), handler.begin(), handler.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_route), prefix, 0);
                            }
                            if (memberName == "Listen" || memberName == "listen") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_listen), slots, 0);
                            }
                            if (memberName == "ListenAsync" || memberName == "listenAsync") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_listen_async), slots, 0);
                            }
                            if (memberName == "Port" || memberName == "port") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_port), slots, 0);
                            }
                            if (memberName == "Stop" || memberName == "stop") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_stop), slots, 0);
                            }
                            if (memberName == "serve" || memberName == "Serve") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_serve), slots, 0);
                            }
                            if (memberName == "UnixServer" || memberName == "unixServer") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_unix_server), slots, 0);
                            }
                            if (memberName == "Use" || memberName == "use") {
                                if (node.children.size() < 2) {
                                    throw std::runtime_error("http.Use requires (server, handler)");
                                }
                                std::vector<int32_t> prefix = evalArgsToSlots({node.children[0]});
                                auto handler = evalTypedArgsToSlots({node.children[1]}, 1);
                                prefix.insert(prefix.end(), handler.begin(), handler.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_use), prefix, 0);
                            }
                            if (memberName == "Next" || memberName == "next") {
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_next), {}, 0);
                            }
                            if (memberName == "StreamStart" || memberName == "streamStart") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_start), slots, 0);
                            }
                            if (memberName == "StreamWrite" || memberName == "streamWrite") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_write), slots, 0);
                            }
                            if (memberName == "StreamEvent" || memberName == "streamEvent") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_event), slots, 0);
                            }
                            if (memberName == "StreamEnd" || memberName == "streamEnd") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_end), slots, 0);
                            }
                            if (memberName == "CookieParse" || memberName == "cookieParse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_cookie_parse), slots, 6);
                            }
                            if (memberName == "CookieSerialize" || memberName == "cookieSerialize") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_cookie_serialize), slots, 4);
                            }
                            if (memberName == "ParseMultipart" || memberName == "parseMultipart") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_parse_multipart), slots, 5);
                            }
                        }

                        if (moduleName == "regex") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (lowerName == "isvalid") return dispatch(reinterpret_cast<uint64_t>(jit_regex_is_valid), 1, 0);
                            if (lowerName == "ismatch") return dispatch(reinterpret_cast<uint64_t>(jit_regex_is_match), 2, 0);
                            if (lowerName == "fullmatch") return dispatch(reinterpret_cast<uint64_t>(jit_regex_full_match), 2, 0);
                            if (lowerName == "find") return dispatch(reinterpret_cast<uint64_t>(jit_regex_find), 2, 4);
                            if (lowerName == "replaceall") return dispatch(reinterpret_cast<uint64_t>(jit_regex_replace_all), 3, 4);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'regex'");
                        }

                        if (moduleName == "simd") {
                            if (memberName == "detect" || memberName == "Detect") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_detect), slots, 4); // string
                            }
                            if (memberName == "level" || memberName == "Level") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_level), slots, 0); // int
                            }
                            if (memberName == "add" || memberName == "Add" || memberName == "VectorAdd") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_add), slots, 5); // array
                            }
                            if (memberName == "sub" || memberName == "Sub" || memberName == "VectorSub") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sub), slots, 5); // array
                            }
                            if (memberName == "mul" || memberName == "Mul" || memberName == "VectorMul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_mul), slots, 5); // array
                            }
                            if (memberName == "dot" || memberName == "Dot" || memberName == "VectorDot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_dot), slots, 1); // float
                            }
                            if (memberName == "sum" || memberName == "Sum" || memberName == "VectorSum") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sum), slots, 1); // float
                            }
                            if (memberName == "min" || memberName == "Min") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_min), slots, 1); // float
                            }
                            if (memberName == "max" || memberName == "Max") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_max), slots, 1); // float
                            }
                            if (memberName == "scale" || memberName == "Scale" || memberName == "VectorScale") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_scale), slots, 5); // array
                            }
                            if (memberName == "sumLoop" || memberName == "SumLoop") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sum_loop), slots, 0); // int
                            }
                        }

                        if (moduleName == "async") {
                            if (memberName == "spawn" || memberName == "Spawn") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_async_spawn), slots, 10); // ASYNC_HANDLE
                            }
                            if (memberName == "await" || memberName == "Await") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_await_task), slots, -1);
                            }
                            if (memberName == "status" || memberName == "Status") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_task_status), slots, 4); // string
                            }
                            if (memberName == "isTask" || memberName == "IsTask") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_is_task), slots, 0); // int
                            }
                            if (memberName == "free" || memberName == "Free") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_task_free), slots, 0);
                            }
                        }

                        if (!variables.count(aliasNode.name)) {
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module '" + moduleName + "'");
                        }
                    }
                }
                
                // Specialized inline path for simple integer array pushes:
                // arr.push(i) where arr is a local variable and i is a statically-int local/literal.
                if (memberName == "push" && callee.left != INVALID_NODE && !node.children.empty()) {
                    const ASTNode& recvNode = ast.get(callee.left);
                    const ASTNode& argNode = ast.get(node.children[0]);
                    bool recvOk = recvNode.type == NodeType::IDENTIFIER && variables.count(recvNode.name) &&
                                  !variables[recvNode.name].isXMMRegister;
                    bool argSymbol = argNode.type == NodeType::IDENTIFIER && knownIntVars.count(argNode.name) > 0 &&
                                     variables.count(argNode.name) && !variables[argNode.name].isXMMRegister;
                    bool argLiteral = argNode.type == NodeType::LITERAL_INT;
                    if (recvOk && (argSymbol || argLiteral)) {
                        VarLocation recvLoc = variables[recvNode.name];
                        VarLocation argLoc{};
                        bool argInReg = false;
                        bool argFromStack = false;
                        int64_t argImm = 0;
                        X64Reg argValReg = X64Reg::R8;
                        if (argSymbol) {
                            argLoc = variables[argNode.name];
                            if (argLoc.isRegister) {
                                argInReg = true;
                                argValReg = argLoc.reg;
                            } else {
                                argFromStack = true;
                            }
                        } else {
                            argImm = std::get<int64_t>(argNode.literal.data);
                        }

                        int32_t retSlot = allocateStackSlot();
                        int32_t rspSaveSlot = allocateStackSlot();
                        const X64Reg scratchOrder[] = {
                            X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                            X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                        };
                        std::vector<X64Reg> savedScratch;
                        for (X64Reg r : scratchOrder) {
                            if (regInUse[static_cast<int>(r)]) {
                                bool hi = static_cast<uint8_t>(r) >= 8;
                                if (hi) buf.emit8(0x41);
                                buf.emit8(0x50 + (static_cast<uint8_t>(r) & 0x7));
                                savedScratch.push_back(r);
                            }
                        }
                        auto emitStoreIndexed = [&](X64Reg base, X64Reg index, X64Reg src) {
                            bool sh = static_cast<uint8_t>(src) >= 8;
                            buf.emit8(0x48 | (sh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0x04 | ((static_cast<uint8_t>(src) & 0x7) << 3));
                            buf.emit8(0xCF); // SIB: scale 8, index=rcx, base=rdi
                            (void)base; (void)index;
                        };

                        // Fast path
                        if (recvLoc.isRegister) {
                            emitMovRegReg(X64Reg::RDI, recvLoc.reg);
                        } else {
                            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, recvLoc.stackOffset);
                        }
                        // Verify receiver is an array via its dynamic type slot.
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                        buf.emit32(static_cast<uint32_t>(recvLoc.stackOffset + 8));
                        buf.emit8(5);
                        buf.emit8(0x0F); buf.emit8(0x85);
                        size_t typeSlowPatch = buf.getOffset(); buf.emit32(0);

                        emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);
                        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
                        buf.emit8(0x0F); buf.emit8(0x88); // js slow (forwarded alias)
                        size_t sizeSlowPatch = buf.getOffset(); buf.emit32(0);
                        emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16);
                        buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD1); // cmp rcx, rdx
                        buf.emit8(0x0F); buf.emit8(0x8D); // jge slow
                        size_t capSlowPatch = buf.getOffset(); buf.emit32(0);

                        // Element type must match int (0) for the fast path.
                        buf.emit8(0x83); buf.emit8(0x7F); buf.emit8(0xEC); buf.emit8(0);
                        buf.emit8(0x0F); buf.emit8(0x85);
                        size_t elemSlowPatch = buf.getOffset(); buf.emit32(0);

                        if (argFromStack) {
                            emitLoadDisp32(buf, X64Reg::R8, X64Reg::RBP, argLoc.stackOffset);
                        } else if (!argInReg) {
                            emitMovImm64(buf, X64Reg::R8, static_cast<uint64_t>(argImm));
                        }
                        emitStoreIndexed(X64Reg::RDI, X64Reg::RCX, argValReg);
                        buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0xC1); // inc rcx
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x4F); buf.emit8(0xF8); // mov [rdi-8], rcx
                        emitStoreDisp32(buf, X64Reg::RBP, retSlot, X64Reg::RDI);
                        buf.emit8(0xE9);
                        size_t fastDonePatch = buf.getOffset(); buf.emit32(0);

                        size_t slowStart = buf.getOffset();
                        buf.patch32(typeSlowPatch, static_cast<uint32_t>(slowStart - (typeSlowPatch + 4)));
                        buf.patch32(capSlowPatch, static_cast<uint32_t>(slowStart - (capSlowPatch + 4)));
                        buf.patch32(elemSlowPatch, static_cast<uint32_t>(slowStart - (elemSlowPatch + 4)));
                        buf.patch32(sizeSlowPatch, static_cast<uint32_t>(slowStart - (sizeSlowPatch + 4)));

                        // Slow path: runtime growth / type transition / non-array behavior.
                        emitActivePinnedSync();
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xA5);
                        buf.emit32(static_cast<uint32_t>(rspSaveSlot)); // mov [rbp+slot], rsp
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                        if (recvLoc.isRegister) {
                            emitMovRegReg(X64Reg::RDI, recvLoc.reg);
                        } else {
                            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, recvLoc.stackOffset);
                        }
                        if (argInReg) {
                            emitMovRegReg(X64Reg::RSI, argLoc.reg);
                        } else if (argFromStack) {
                            emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, argLoc.stackOffset);
                        } else {
                            emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(argImm));
                        }
                        buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xD2); // xor rdx, rdx
                        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_push_typed));
                        emitLoadDisp32(buf, X64Reg::RSP, X64Reg::RBP, rspSaveSlot);
                        emitStoreDisp32(buf, X64Reg::RBP, retSlot, X64Reg::RAX);
                        if (recvLoc.isRegister) {
                            emitMovRegReg(recvLoc.reg, X64Reg::RAX);
                        } else {
                            emitStoreDisp32(buf, X64Reg::RBP, recvLoc.stackOffset, X64Reg::RAX);
                        }

                        size_t donePos = buf.getOffset();
                        buf.patch32(fastDonePatch, static_cast<uint32_t>(donePos - (fastDonePatch + 4)));

                        for (auto it = savedScratch.rbegin(); it != savedScratch.rend(); ++it) {
                            X64Reg r = *it;
                            bool hi = static_cast<uint8_t>(r) >= 8;
                            if (hi) buf.emit8(0x41);
                            buf.emit8(0x58 + (static_cast<uint8_t>(r) & 0x7));
                        }

                        X64Reg dst = allocateReg();
                        emitLoadDisp32(buf, dst, X64Reg::RBP, retSlot);
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        emitMovImm64(buf, result.typeReg, 5);
                        return result;
                    }
                }

                // Module function calls like ai.loadModel()
                // Compile the object first
                JITValue objVal = compileExpr(ast, callee.left);
                X64Reg objReg = objVal.valueReg;

                // Instance string methods share the exact native implementations
                // used by namespace calls (str.toUpperCase(), str.split(...), ...).
                std::string lowerMember = memberName;
                std::transform(lowerMember.begin(), lowerMember.end(), lowerMember.begin(),
                               [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                {
                    uint64_t stringFn = 0;
                    int64_t stringRet = 4;
                    int requiredAfterObject = -1;
                    if (lowerMember == "touppercase") { stringFn = reinterpret_cast<uint64_t>(jit_string_to_upper); requiredAfterObject = 0; }
                    else if (lowerMember == "tolowercase") { stringFn = reinterpret_cast<uint64_t>(jit_string_to_lower); requiredAfterObject = 0; }
                    else if (lowerMember == "trim") { stringFn = reinterpret_cast<uint64_t>(jit_string_trim); requiredAfterObject = 0; }
                    else if (lowerMember == "split") { stringFn = reinterpret_cast<uint64_t>(jit_string_split); stringRet = 5; requiredAfterObject = 1; }
                    else if (lowerMember == "replace") { stringFn = reinterpret_cast<uint64_t>(jit_string_replace); requiredAfterObject = 2; }
                    else if (lowerMember == "substring") { stringFn = reinterpret_cast<uint64_t>(jit_string_substring); requiredAfterObject = 2; }
                    else if (lowerMember == "charat") { stringFn = reinterpret_cast<uint64_t>(jit_string_char_at); requiredAfterObject = 1; }
                    else if (lowerMember == "charcodeat") { stringFn = reinterpret_cast<uint64_t>(jit_string_char_code_at); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "contains") { stringFn = reinterpret_cast<uint64_t>(jit_string_contains); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "indexof") { stringFn = reinterpret_cast<uint64_t>(jit_string_index_of); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "startswith") { stringFn = reinterpret_cast<uint64_t>(jit_string_starts_with); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "endswith") { stringFn = reinterpret_cast<uint64_t>(jit_string_ends_with); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "length" || lowerMember == "bytelength") { stringFn = reinterpret_cast<uint64_t>(jit_string_length); stringRet = 0; requiredAfterObject = 0; }
                    else if (lowerMember == "join") { stringFn = reinterpret_cast<uint64_t>(jit_string_join); requiredAfterObject = 1; }
                    else if (lowerMember == "repeat") { stringFn = reinterpret_cast<uint64_t>(jit_string_repeat); requiredAfterObject = 1; }
                    else if (lowerMember == "splitjoin") { stringFn = reinterpret_cast<uint64_t>(jit_string_join_parts_fast); requiredAfterObject = 2; }
                    else if (lowerMember == "isvalidutf8") { stringFn = reinterpret_cast<uint64_t>(jit_string_is_valid_utf8); stringRet = 0; requiredAfterObject = 0; }
                    if (requiredAfterObject >= 0) {
                        int32_t objSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                        std::vector<int32_t> slots = {objSlot};
                        for (int i = 0; i < requiredAfterObject; ++i) {
                            int32_t slot = allocateStackSlot();
                            if (static_cast<size_t>(i) < node.children.size()) {
                                JITValue arg = compileExpr(ast, node.children[i]);
                                emitStoreDisp32(buf, X64Reg::RBP, slot, arg.valueReg);
                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);
                            } else {
                                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(slot));
                                buf.emit32(0);
                            }
                            slots.push_back(slot);
                        }
                        return emitNativeCall(stringFn, slots, stringRet);
                    }
                }
                
                if (memberName == "clock" || memberName == "nanos") {
                    CodeBuffer& buf = codegen.getCode();
                    
                    // Allocate space for timespec (16 bytes)
                    // sub rsp, 16
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x10);
                    
                    // mov rax, 228 (sys_clock_gettime)
                    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(228);
                    
                    // mov rdi, 1 (CLOCK_MONOTONIC)
                    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
                    
                    // mov rsi, rsp (buffer ptr)
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
                    
                    // syscall
                    buf.emit8(0x0F); buf.emit8(0x05);
                    
                    // Convert to nanoseconds: sec * 1e9 + nsec
                    // sec is at [rsp], nsec at [rsp+8]
                    
                    // mov rax, [rsp]
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x04); buf.emit8(0x24);
                    
                    // mov rcx, 1000000000
                    buf.emit8(0x48); buf.emit8(0xB9); buf.emit64(1000000000);
                    
                    // imul rax, rcx
                    buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0xAF); buf.emit8(0xC1);
                    
                    // add rax, [rsp+8]
                    buf.emit8(0x48); buf.emit8(0x03); buf.emit8(0x44); buf.emit8(0x24); buf.emit8(0x08);
                    
                    // Free stack
                    // add rsp, 16
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x10);
                    
                    // Result is in RAX. Move to destination register.
                    X64Reg dst = allocateReg()
;
                    if (dst != X64Reg::RAX) {
                        // mov dst, rax
                        bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                        buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(dst) & 0x7));
                    }
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Int (nanoseconds)
                    return result;
                }
                
                // Model object method: model.predict(input)
                if (memberName == "predict" || memberName == "Predict") {
                    int32_t objSlot = allocateStackSlot();
                    bool objSaveHigh = static_cast<uint8_t>(objVal.valueReg) >= 8;
                    buf.emit8(0x48 | (objSaveHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    JITValue argVal = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                    buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(argSlot));

                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = [rbp + objSlot] (modelId)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    // RSI = [rbp + argSlot] (inputPtr)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                    buf.emit32(static_cast<uint32_t>(argSlot));

                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_ai_predict));

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);
                    freeReg(argVal.valueReg); freeReg(argVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 5); // Array
                    return result;
                }

                // Model object method: model.train(xData, yData, config)
                if (memberName == "train" || memberName == "Train") {
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    JITValue xVal = compileExpr(ast, node.children.size() >= 1 ? node.children[0] : INVALID_NODE);
                    int32_t xSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, xSlot, xVal.valueReg);
                    freeReg(xVal.valueReg); freeReg(xVal.typeReg);

                    JITValue yVal = compileExpr(ast, node.children.size() >= 2 ? node.children[1] : INVALID_NODE);
                    int32_t ySlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, ySlot, yVal.valueReg);
                    freeReg(yVal.valueReg); freeReg(yVal.typeReg);

                    int32_t cfgSlot = allocateStackSlot();
                    if (node.children.size() >= 3) {
                        JITValue cVal = compileExpr(ast, node.children[2]);
                        emitStoreDisp32(buf, X64Reg::RBP, cfgSlot, cVal.valueReg);
                        freeReg(cVal.valueReg); freeReg(cVal.typeReg);
                    } else {
                        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                        buf.emit32(static_cast<uint32_t>(cfgSlot));
                        buf.emit32(0);
                    }

                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_train), {objSlot, xSlot, ySlot, cfgSlot}, 1); // Float
                }

                // Model object method: model.save(path) / model.saveModel(path)
                if (memberName == "save" || memberName == "Save" || memberName == "saveModel" || memberName == "SaveModel") {
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    JITValue argVal = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argSlot, argVal.valueReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);

                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_save_model), {objSlot, argSlot}, 2); // Bool
                }

                // Model object method: model.info() / model.getModelInfo()
                if (memberName == "info" || memberName == "Info" || memberName == "getModelInfo" || memberName == "GetModelInfo") {
                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = objReg
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));

                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_ai_get_model_info));

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 5); // Array
                    return result;
                }

                // Model object method: model.numLayers()
                if (memberName == "numLayers" || memberName == "NumLayers") {
                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = objReg
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));

                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_ai_model_num_layers));

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, 0); // Int
                    return result;
                }

                // Array reduction methods: arr.argmax(), arr.argmin(), arr.max(), arr.min(), arr.mean(), arr.shape()
                if (memberName == "argmax" || memberName == "Argmax" || memberName == "argmin" || memberName == "Argmin" ||
                    memberName == "max" || memberName == "Max" || memberName == "min" || memberName == "Min" ||
                    memberName == "mean" || memberName == "Mean" || memberName == "shape" || memberName == "Shape") {
                    int32_t retSlot = allocateStackSlot();

                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = objReg
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));

                    uint64_t targetFn = 0;
                    int64_t resType = 0; // INT
                    if (memberName == "argmax" || memberName == "Argmax") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_argmax);
                        resType = 0;
                    } else if (memberName == "argmin" || memberName == "Argmin") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_argmin);
                        resType = 0;
                    } else if (memberName == "shape" || memberName == "Shape") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_shape);
                        resType = 0;
                    } else if (memberName == "max" || memberName == "Max") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_max);
                        resType = 1;
                    } else if (memberName == "min" || memberName == "Min") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_min);
                        resType = 1;
                    } else if (memberName == "mean" || memberName == "Mean") {
                        targetFn = reinterpret_cast<uint64_t>(jit_ai_mean);
                        resType = 1;
                    }

                    emitCallAddress(buf, targetFn);

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));

                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                    freeReg(objVal.valueReg); freeReg(objVal.typeReg);

                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));

                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.typeReg, resType);
                    return result;
                }
                
                if (memberName == "push") {
                    // arr.push(val)
                    if (node.children.empty()) return objVal;

                    // Save objVal to stack slot to protect against clobber during compileExpr
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    // Compile argument (the value to push)
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t valSlot = allocateStackSlot();
                    int32_t typeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, valSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, typeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);

                    int32_t retSlot = allocateStackSlot();
                    int32_t rspSaveSlot = allocateStackSlot();

                    const X64Reg scratchOrder[] = {
                        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                    };
                    std::vector<X64Reg> savedScratch;
                    for (X64Reg r : scratchOrder) {
                        if (regInUse[static_cast<int>(r)]) {
                            bool hi = static_cast<uint8_t>(r) >= 8;
                            if (hi) buf.emit8(0x41);
                            buf.emit8(0x50 + (static_cast<uint8_t>(r) & 0x7));
                            savedScratch.push_back(r);
                        }
                    }

                    // Inline append fast path: capacity check, elemType check, store data + tag, increment size.
                    // Falls back to jit_array_push_typed only for growth or array element type transitions.
                    emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, objSlot);
                    emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);   // size
                    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9);   // test rcx, rcx
                    buf.emit8(0x0F); buf.emit8(0x88);                    // js slow (forwarded alias)
                    size_t sizeSlowPatch2 = buf.getOffset();
                    buf.emit32(0);
                    emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16);  // capacity
                    buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD1);   // cmp rcx, rdx
                    buf.emit8(0x0F); buf.emit8(0x8D);                    // jge slow
                    size_t jgeSlowPatch = buf.getOffset();
                    buf.emit32(0);

                    buf.emit8(0x8B); buf.emit8(0x47); buf.emit8(0xEC);   // mov eax, dword [rdi - 20] (elemType)
                    buf.emit8(0x3B); buf.emit8(0x85);                    // cmp eax, dword [rbp + typeSlot]
                    buf.emit32(static_cast<uint32_t>(typeSlot));
                    buf.emit8(0x0F); buf.emit8(0x85);                    // jne slow
                    size_t jneSlowPatch = buf.getOffset();
                    buf.emit32(0);

                    emitLoadDisp32(buf, X64Reg::R8, X64Reg::RBP, valSlot);
                    buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0x04); buf.emit8(0xCF); // mov [rdi + rcx*8], r8
                    buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0xC1);                   // inc rcx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x4F); buf.emit8(0xF8);  // mov [rdi - 8], rcx
                    emitStoreDisp32(buf, X64Reg::RBP, retSlot, X64Reg::RDI);
                    buf.emit8(0xE9);
                    size_t fastDoneJumpPatch = buf.getOffset();
                    buf.emit32(0);

                    size_t slowStart = buf.getOffset();
                    buf.patch32(jgeSlowPatch, static_cast<uint32_t>(slowStart - (jgeSlowPatch + 4)));
                    buf.patch32(jneSlowPatch, static_cast<uint32_t>(slowStart - (jneSlowPatch + 4)));
                    buf.patch32(sizeSlowPatch2, static_cast<uint32_t>(slowStart - (sizeSlowPatch2 + 4)));

                    emitActivePinnedSync();
                    // Save caller-save scratch registers (rcx, rdx, rsi, rdi, r8-r11) - don't save rax
                    buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
                    buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
                    
                    // 16-byte stack alignment without clobbering pinned RBX
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xA5);
                    buf.emit32(static_cast<uint32_t>(rspSaveSlot));
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                    // RDI = [rbp + objSlot] (reloaded array ptr)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                    buf.emit32(static_cast<uint32_t>(objSlot));

                    // RSI = [rbp + valSlot] (reloaded value)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                    buf.emit32(static_cast<uint32_t>(valSlot));

                    // RDX = [rbp + typeSlot] (reloaded type tag)
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                    buf.emit32(static_cast<uint32_t>(typeSlot));

                    // Call jit_array_push_typed
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_array_push_typed));
                    buf.emit8(0xFF); buf.emit8(0xD0);

                    // Restore stack frame
                    emitLoadDisp32(buf, X64Reg::RSP, X64Reg::RBP, rspSaveSlot);
                    
                    // Resulting array pointer is in RAX (may have changed due to realloc)
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    // Restore scratch registers
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                    buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                    buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx

                    // Update target container if array was reallocated
                    if (ast.get(node.left).left != INVALID_NODE) {
                         const ASTNode& targetNode = ast.get(ast.get(node.left).left);
                         if (targetNode.type == NodeType::IDENTIFIER) {
                             const std::string& varName = targetNode.name;
                             if (variables.count(varName)) {
                                 int32_t offset = variables[varName].stackOffset;
                                 buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                                 buf.emit32(static_cast<uint32_t>(retSlot));
                                 buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                 buf.emit32(static_cast<uint32_t>(offset));
                                 if (variables[varName].isRegister) {
                                     X64Reg targetReg = variables[varName].reg;
                                     bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                                     buf.emit8(0x48 | (regHigh ? 0x01 : 0));
                                     buf.emit8(0x89);
                                     buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7)); // mov targetReg, rax
                                 }
                             } else if (isVisibleGlobal(varName)) {
                                 int32_t gOff = topLevelVars.at(varName).stackOffset;
                                 buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                                 buf.emit32(static_cast<uint32_t>(retSlot));
                                 emitMovImm64(buf, X64Reg::RCX, reinterpret_cast<uint64_t>(&g_jitMainFrameRbp));
                                 emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RCX, 0);
                                 emitStoreDisp32(buf, X64Reg::RCX, gOff, X64Reg::RAX);
                             }
                         } else if (targetNode.type == NodeType::INDEX_ACCESS) {
                             // targetNode is container[index] -> update the entry to the new array pointer.
                             // The container may be an array (replace element) or a map (replace value).
                             JITValue containerVal = compileExpr(ast, targetNode.left);
                             JITValue indexVal = compileExpr(ast, targetNode.right);
                             int32_t contValSlot = allocateStackSlot();
                             int32_t contTypeSlot = allocateStackSlot();
                             int32_t keyValSlot = allocateStackSlot();
                             int32_t keyTypeSlot = allocateStackSlot();
                             emitStoreDisp32(buf, X64Reg::RBP, contValSlot, containerVal.valueReg);
                             emitStoreDisp32(buf, X64Reg::RBP, contTypeSlot, containerVal.typeReg);
                             emitStoreDisp32(buf, X64Reg::RBP, keyValSlot, indexVal.valueReg);
                             emitStoreDisp32(buf, X64Reg::RBP, keyTypeSlot, indexVal.typeReg);
                             freeReg(containerVal.valueReg); freeReg(containerVal.typeReg);
                             freeReg(indexVal.valueReg); freeReg(indexVal.typeReg);

                             // Save scratch registers
                             buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
                             buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                             buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                             buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11

                             // 16-byte stack align
                             buf.emit8(0x53); // push rbx
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                             buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                             // cmp qword [rbp + contTypeSlot], 6 (MAP)
                             buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                             buf.emit32(static_cast<uint32_t>(contTypeSlot));
                             buf.emit8(6);
                             buf.emit8(0x0F); buf.emit8(0x84);
                             size_t mapBranchPatch = buf.getOffset();
                             buf.emit32(0);

                             // Array path: jit_array_set_typed(container, index, retPtr, 5)
                             emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, contValSlot);
                             emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, keyValSlot);
                             emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RBP, retSlot);
                             buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC1);
                             buf.emit32(5);
                             emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_set_typed));
                             buf.emit8(0xE9);
                             size_t afterUpdateJump = buf.getOffset();
                             buf.emit32(0);

                             // Map path: jit_map_set_typed(container, key, retPtr, keyType, 5)
                             size_t mapTarget = buf.getOffset();
                             buf.patch32(mapBranchPatch, static_cast<uint32_t>(mapTarget - (mapBranchPatch + 4)));
                             emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, contValSlot);
                             emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, keyValSlot);
                             emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RBP, retSlot);
                             emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, keyTypeSlot);
                             buf.emit8(0x49); buf.emit8(0xC7); buf.emit8(0xC0);
                             buf.emit32(5);
                             emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_map_set_typed));

                             size_t afterUpdateTarget = buf.getOffset();
                             buf.patch32(afterUpdateJump, static_cast<uint32_t>(afterUpdateTarget - (afterUpdateJump + 4)));

                             // Restore stack frame
                             buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                             buf.emit8(0x5B); // pop rbx

                             // Restore scratch registers
                             buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                             buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                             buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                             buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx
                         } else if (targetNode.type == NodeType::MEMBER_ACCESS) {
                             // targetNode is structObj.field -> update structObj.field = newArrayPtr
                             JITValue structVal = compileExpr(ast, targetNode.left);
                             int32_t fieldIndex = -1;
                             for (auto const& [name, sInfo] : structs) {
                                 for (size_t fi = 0; fi < sInfo.fieldNames.size(); ++fi) {
                                     if (sInfo.fieldNames[fi] == targetNode.name) {
                                         fieldIndex = static_cast<int32_t>(fi);
                                         break;
                                     }
                                 }
                                 if (fieldIndex != -1) break;
                             }
                             if (fieldIndex == -1) fieldIndex = 0;
                             int32_t fieldOffset = fieldIndex * 16;
                             
                             // Load new array ptr into RAX
                             buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                             buf.emit32(static_cast<uint32_t>(retSlot));
                             
                             // mov [structVal.valueReg + fieldOffset], rax
                             bool sHigh = static_cast<uint8_t>(structVal.valueReg) >= 8;
                             buf.emit8(0x48 | (sHigh ? 0x01 : 0));
                             buf.emit8(0x89);
                             if (fieldOffset < 128) {
                                 buf.emit8(0x40 | (0 << 3) | (static_cast<uint8_t>(structVal.valueReg) & 0x7));
                                 buf.emit8(static_cast<uint8_t>(fieldOffset));
                             } else {
                                 buf.emit8(0x80 | (0 << 3) | (static_cast<uint8_t>(structVal.valueReg) & 0x7));
                                 buf.emit32(static_cast<uint32_t>(fieldOffset));
                             }
                             freeReg(structVal.valueReg);
                             freeReg(structVal.typeReg);
                         }
                    }
                    

                    size_t donePos = buf.getOffset();
                    buf.patch32(fastDoneJumpPatch, static_cast<uint32_t>(donePos - (fastDoneJumpPatch + 4)));

                    for (auto it = savedScratch.rbegin(); it != savedScratch.rend(); ++it) {
                        X64Reg r = *it;
                        bool hi = static_cast<uint8_t>(r) >= 8;
                        if (hi) buf.emit8(0x41);
                        buf.emit8(0x58 + (static_cast<uint8_t>(r) & 0x7));
                    }

                    X64Reg resReg = allocateReg();
                    bool resHigh = static_cast<uint8_t>(resReg) >= 8;
                    buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(resReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = resReg;
                    result.typeReg = allocateReg();
                    bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(5); // ARRAY type tag
                    
                    return result;
                }
                
                // --- Map and Array method dispatch ---
                
                if (memberName == "pop") {
                    // arr.pop() -> returns JITArrayGetResult { int64_t value, int64_t type } in RAX and RDX
                    int32_t valSlot = allocateStackSlot();
                    int32_t typeSlot = allocateStackSlot();
                    
                    // Save caller-save scratch registers (except RAX, RDX)
                    buf.emit8(0x51); // push rcx
                    buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
                    
                    // Align Stack (16-byte boundary)
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                    
                    // RDI = objReg (pointer to array data)
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(objReg) & 0x7) << 3) | 7);
                    
                    // Call jit_array_pop
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_array_pop));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    // Restore stack alignment
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    // Save RAX (value) and RDX (type) to stack slots
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(valSlot));
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
                    buf.emit32(static_cast<uint32_t>(typeSlot));
                    
                    // Restore caller-save registers
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
                    buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
                    buf.emit8(0x59);                                                     // pop rcx
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    // Load result into fresh registers
                    X64Reg valReg = allocateReg();
                    bool valHigh = static_cast<uint8_t>(valReg) >= 8;
                    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(valReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(valSlot));
                    
                    X64Reg typeReg = allocateReg();
                    bool typeHigh = static_cast<uint8_t>(typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(typeSlot));
                    
                    JITValue result;
                    result.valueReg = valReg;
                    result.typeReg = typeReg;
                    return result;
                }
                
                if (memberName == "size" || memberName == "length") {
                    // map.size(), arr.size(), arr.length(), str.length()
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    // Align Stack (16-byte boundary)
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                    
                    // RDI = objReg (pointer)
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(objReg) & 0x7) << 3) | 7);
                    
                    // RSI = objVal.typeReg (type tag)
                    bool typeHi = static_cast<uint8_t>(objVal.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(objVal.typeReg) & 0x7) << 3) | 6);

                    // Call jit_len
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_len));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    // Restore stack alignment
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    // Save return value to stack before restoring registers
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(0); // Type tag 0 = INT (JIT convention)
                    return result;
                }
                
                if (memberName == "reserve" || memberName == "Reserve") {
                    if (node.children.empty()) return objVal;
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t argValSlot = allocateStackSlot();
                    int32_t argTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argValSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_map_reserve),
                                          {objSlot, argValSlot, argTypeSlot}, 6);
                }
                if (memberName == "has") {
                    // map.has(key)
                    if (node.children.empty()) return objVal;
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    int32_t argTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);

                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_map_has_key_typed), {objSlot, argSlot, argTypeSlot}, 0);
                }
                
                if (memberName == "remove") {
                    // map.remove(key) or array.remove(index)
                    if (node.children.empty()) return objVal;
                    int32_t objSlot = allocateStackSlot();
                    int32_t objTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, objTypeSlot, objVal.typeReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    int32_t argTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);

                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_remove_value_typed), {objSlot, objTypeSlot, argSlot, argTypeSlot}, 0);
                }
                
                if (memberName == "keys") {
                    // map.keys() -> returns JITArray
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_keys));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(ValueType::ARRAY));
                    return result;
                }
                
                if (memberName == "values") {
                    // map.values() -> returns JITArray
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_values));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(ValueType::ARRAY));
                    return result;
                }
                
                if (memberName == "sum") {
                    // arr.sum() -> uses SIMD acceleration
                    int32_t retSlot = allocateStackSlot();
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_simd_sum));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1); // FLOAT
                    return result;
                }
                
                if (memberName == "sort" || memberName == "Sort") {
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_array_sort), {objSlot}, 5, false);
                }
                if (memberName == "addScalar" || memberName == "AddScalar" ||
                    memberName == "mulAdd" || memberName == "MulAdd" || memberName == "affine") {
                    if (!node.children.empty()) {
                        int32_t objSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                        bool isMulAdd = memberName == "mulAdd" || memberName == "MulAdd" || memberName == "affine";
                        JITValue argVal = compileExpr(ast, node.children[0]);
                        int32_t argValSlot = allocateStackSlot();
                        int32_t argTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, argValSlot, argVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                        freeReg(argVal.valueReg);
                        freeReg(argVal.typeReg);
                        if (!isMulAdd) {
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_add_scalar),
                                                  {objSlot, argValSlot, argTypeSlot}, 5);
                        }
                        if (node.children.size() < 2) {
                            return objVal;
                        }
                        JITValue addVal = compileExpr(ast, node.children[1]);
                        int32_t addValSlot = allocateStackSlot();
                        int32_t addTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, addValSlot, addVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, addTypeSlot, addVal.typeReg);
                        freeReg(addVal.valueReg);
                        freeReg(addVal.typeReg);
                        return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_mul_add),
                                              {objSlot, argValSlot, argTypeSlot, addValSlot, addTypeSlot}, 5);
                    }
                }

                if (memberName == "dot" || memberName == "add" || memberName == "sub" || memberName == "mul" || memberName == "scale") {
                    if (!node.children.empty()) {
                        int32_t objSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);

                        JITValue argVal = compileExpr(ast, node.children[0]);
                        int32_t argValSlot = allocateStackSlot();
                        int32_t argTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, argValSlot, argVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                        freeReg(argVal.valueReg);
                        freeReg(argVal.typeReg);

                        uint64_t targetFn = reinterpret_cast<uint64_t>(jit_simd_add);
                        int64_t resType = 5; // ARRAY
                        if (memberName == "sub") targetFn = reinterpret_cast<uint64_t>(jit_simd_sub);
                        else if (memberName == "mul") targetFn = reinterpret_cast<uint64_t>(jit_simd_mul);
                        else if (memberName == "dot") { targetFn = reinterpret_cast<uint64_t>(jit_simd_dot); resType = 1; }
                        else if (memberName == "scale") targetFn = reinterpret_cast<uint64_t>(jit_simd_scale);

                        return emitNativeCall(targetFn, {objSlot, argValSlot, argTypeSlot}, resType);
                    }
                }
                
                freeReg(objVal.valueReg);
                freeReg(objVal.typeReg);
            }

            throw std::runtime_error("Unsupported call or unknown function/method: '" + callee.name + "'");
        }
        
        case NodeType::ARRAY_LITERAL: {
            // Allocate array using JIT runtime helper
            size_t elemCount = node.children.size();
            if (elemCount == 0) {
                return emitNativeCall(reinterpret_cast<uint64_t>(jit_alloc_empty_array), {}, 5, false);
            }
            CodeBuffer& buf = codegen.getCode();
            std::function<bool(NodeIndex)> isStrictIntTree = [&](NodeIndex idx) -> bool {
                if (idx == INVALID_NODE) return false;
                const ASTNode& en = ast.get(idx);
                if (en.type == NodeType::LITERAL_INT) return true;
                if (en.type == NodeType::IDENTIFIER) {
                    return knownIntVars.count(en.name) > 0 && !knownFloatVars.count(en.name);
                }
                if (en.type == NodeType::UNARY_OP) return isStrictIntTree(en.left);
                if (en.type == NodeType::BINARY_OP) {
                    if (en.binaryOp == BinaryOp::ADD || en.binaryOp == BinaryOp::SUB ||
                        en.binaryOp == BinaryOp::MUL || en.binaryOp == BinaryOp::DIV ||
                        en.binaryOp == BinaryOp::MOD) {
                        return isStrictIntTree(en.left) && isStrictIntTree(en.right);
                    }
                }
                return false;
            };
            bool allStrictInt = elemCount > 0;
            for (size_t i = 0; i < elemCount; ++i) {
                if (!isStrictIntTree(node.children[i])) { allStrictInt = false; break; }
            }
            if (allStrictInt) {
                const X64Reg callerSaved[] = {
                    X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                    X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                };
                std::vector<X64Reg> liveScratch;
                for (X64Reg r : callerSaved) {
                    if (regInUse[static_cast<int>(r)]) liveScratch.push_back(r);
                }
                X64Reg arrReg = allocateReg();
                for (X64Reg r : liveScratch) emitPushRegRaw(buf, r);
                buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                emitMovImm64(buf, X64Reg::RDI, static_cast<uint64_t>(elemCount));
                emitXorReg(buf, X64Reg::RSI);
                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_alloc_typed_array_uninit));
                emitMovRegRegRaw(buf, arrReg, X64Reg::RAX);
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
                for (auto it = liveScratch.rbegin(); it != liveScratch.rend(); ++it) {
                    emitPopRegRaw(buf, *it);
                }
                bool prevPinned = regPinned[static_cast<int>(arrReg)];
                regPinned[static_cast<int>(arrReg)] = true;
                for (size_t i = 0; i < elemCount; ++i) {
                    JITValue elemVal = compileExpr(ast, node.children[i]);
                    emitStoreDisp32Raw(buf, arrReg, static_cast<int32_t>(i * 8), elemVal.valueReg);
                    freeReg(elemVal.valueReg);
                    if (elemVal.typeReg != X64Reg::RSP) freeReg(elemVal.typeReg);
                }
                regPinned[static_cast<int>(arrReg)] = prevPinned;
                JITValue fastResult;
                fastResult.valueReg = arrReg;
                fastResult.typeReg = allocateReg();
                emitMovImm64(buf, fastResult.typeReg, 5);
                return fastResult;
            }
            emitGCSafepoint();
            
            int64_t litElemType = 0; // default INT
            int64_t firstKnownType = -1;
            bool mixedElemTypes = false;
            for (size_t i = 0; i < elemCount; ++i) {
                int64_t t = inferStaticArrayElemType(ast, node.children[i]);
                if (isStaticFloat(ast, node.children[i])) t = 1;
                if (t < 0) continue;
                if (firstKnownType < 0) {
                    firstKnownType = t;
                } else if (firstKnownType != t) {
                    mixedElemTypes = true;
                }
            }
            if (mixedElemTypes) {
                litElemType = 255;
            } else if (firstKnownType >= 0) {
                litElemType = firstKnownType;
            }
            
            // Call jit_alloc_typed_array(elemCount, litElemType)
            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57);                  // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            // RDI = elemCount
            buf.emit8(0x48); buf.emit8(0xBF);
            buf.emit64(static_cast<uint64_t>(elemCount));
            
            // RSI = litElemType
            buf.emit8(0x48); buf.emit8(0xBE);
            buf.emit64(static_cast<uint64_t>(litElemType));
            
            // Call jit_alloc_typed_array
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_typed_array));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // RAX now holds dataPtr. Save it.
            int32_t tempOffset = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(tempOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                  // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58); // pop rdx, rcx, rax
            
            // Store each element
            for (size_t i = 0; i < elemCount; ++i) {
                JITValue elemVal = compileExpr(ast, node.children[i]);
                
                int32_t elemValSlot = allocateStackSlot();
                int32_t elemTypeSlot = allocateStackSlot();
                
                // Save elemVal.valueReg to elemValSlot
                bool valHigh = static_cast<uint8_t>(elemVal.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | ((static_cast<uint8_t>(elemVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(elemValSlot));
                
                // Save elemVal.typeReg to elemTypeSlot
                bool typeHigh = static_cast<uint8_t>(elemVal.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | ((static_cast<uint8_t>(elemVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(elemTypeSlot));
                
                freeReg(elemVal.valueReg);
                freeReg(elemVal.typeReg);
                
                // Save Scratch
                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                
                // Align stack
                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                // RDI = [rbp + tempOffset] (reloaded array base ptr)
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                buf.emit32(static_cast<uint32_t>(tempOffset));
                
                // RSI = i
                buf.emit8(0x48); buf.emit8(0xBE); // mov rsi, imm64
                buf.emit64(static_cast<uint64_t>(i));
                
                // RDX = [rbp + elemValSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                buf.emit32(static_cast<uint32_t>(elemValSlot));
                
                // RCX = [rbp + elemTypeSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
                buf.emit32(static_cast<uint32_t>(elemTypeSlot));
                
                // Call jit_array_set_typed
                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_set_typed));
                
                // Restore stack
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                // Restore Scratch
                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            // Reload baseReg as array pointer
            X64Reg baseReg = allocateReg();
            bool baseHigh = static_cast<uint8_t>(baseReg) >= 8;
            buf.emit8(0x48 | (baseHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(baseReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(tempOffset));

            JITValue result;
            result.valueReg = baseReg;
            result.typeReg = allocateReg();
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(5); // ARRAY type tag
            return result;
        }
        
        case NodeType::MAP_LITERAL: {
            size_t elemCount = node.children.size() / 2;
            if (node.children.empty()) {
                return emitNativeCall(reinterpret_cast<uint64_t>(jit_alloc_empty_map), {}, 6, false);
            }
            CodeBuffer& buf = codegen.getCode();
            if (elemCount > 0 && node.children.size() == elemCount * 2) {
                bool templateEligible = true;
                uint32_t dynamicCount = 0;
                std::vector<std::string> keys;
                keys.reserve(elemCount);
                for (size_t i = 0; i < elemCount; ++i) {
                    const ASTNode& keyNode = ast.get(node.children[i * 2]);
                    if (keyNode.type != NodeType::LITERAL_STRING) {
                        templateEligible = false;
                        break;
                    }
                    const std::string& key = std::get<std::string>(keyNode.literal.data);
                    for (const std::string& prior : keys) {
                        if (prior == key) {
                            templateEligible = false;
                            break;
                        }
                    }
                    if (!templateEligible) break;
                    keys.push_back(key);
                    const ASTNode& valueNode = ast.get(node.children[i * 2 + 1]);
                    bool constant = valueNode.type == NodeType::LITERAL_STRING ||
                                    valueNode.type == NodeType::LITERAL_INT ||
                                    valueNode.type == NodeType::LITERAL_FLOAT ||
                                    valueNode.type == NodeType::LITERAL_BOOL ||
                                    valueNode.type == NodeType::LITERAL_NIL;
                    if (!constant) ++dynamicCount;
                }
                if (templateEligible && dynamicCount <= 2) {
                    uint32_t desired = static_cast<uint32_t>(elemCount > 0 ? elemCount : 1);
                    uint32_t capacity = 1;
                    while (capacity < desired) capacity *= 2;
                    size_t templateBytes = sizeof(JitMapLiteralTemplate) +
                        (elemCount > 0 ? (elemCount - 1) * sizeof(JitMapLiteralEntry) : 0);
                    auto storage = std::make_unique<char[]>(templateBytes);
                    auto* mapTemplate = reinterpret_cast<JitMapLiteralTemplate*>(storage.get());
                    mapTemplate->capacity = capacity;
                    mapTemplate->count = static_cast<uint32_t>(elemCount);
                    mapTemplate->dynamicCount = dynamicCount;
                    mapTemplate->usedSlotMask = 0;
                    mapTemplate->jsonId = 0;
                    mapTemplate->reserved = static_cast<uint32_t>(
                        sizeof(JITMap) + static_cast<size_t>(capacity - 1) * sizeof(JITMapEntry));
                    mapTemplate->dynamicSlot0 = 0;
                    mapTemplate->dynamicSlot1 = 0;
                    mapTemplate->mapImage = nullptr;
                    std::vector<uint8_t> occupied(capacity, 0);
                    uint32_t nextDynamic = 0;
                    for (size_t i = 0; i < elemCount; ++i) {
                        JitMapLiteralEntry& entry = mapTemplate->entries[i];
                        const std::string& key = keys[i];
                        entry.key = reinterpret_cast<int64_t>(jit_alloc_immortal_string(key));
                        uint32_t hash = jitHashBytes32(key.data(), key.size());
                        uint32_t slot = hash & (capacity - 1);
                        while (occupied[slot]) slot = (slot + 1) & (capacity - 1);
                        occupied[slot] = 1;
                        if (capacity <= 32) mapTemplate->usedSlotMask |= (1u << slot);
                        entry.slot = slot;
                        entry.reserved = 0;
                        const ASTNode& valueNode = ast.get(node.children[i * 2 + 1]);
                        entry.dynamicIndex = -1;
                        entry.constantType = 3;
                        entry.constantValue = 0;
                        switch (valueNode.type) {
                            case NodeType::LITERAL_STRING: {
                                entry.constantValue = reinterpret_cast<int64_t>(
                                    jit_alloc_immortal_string(std::get<std::string>(valueNode.literal.data)));
                                entry.constantType = 4;
                                break;
                            }
                            case NodeType::LITERAL_INT:
                                entry.constantValue = std::get<int64_t>(valueNode.literal.data);
                                entry.constantType = 0;
                                break;
                            case NodeType::LITERAL_FLOAT: {
                                double value = std::get<double>(valueNode.literal.data);
                                int64_t bits = 0;
                                std::memcpy(&bits, &value, sizeof(bits));
                                entry.constantValue = bits;
                                entry.constantType = 1;
                                break;
                            }
                            case NodeType::LITERAL_BOOL:
                                entry.constantValue = std::get<bool>(valueNode.literal.data) ? 1 : 0;
                                entry.constantType = 2;
                                break;
                            case NodeType::LITERAL_NIL:
                                entry.constantValue = 0;
                                entry.constantType = 3;
                                break;
                            default:
                                entry.dynamicIndex = static_cast<int8_t>(nextDynamic++);
                                if (entry.dynamicIndex == 0) mapTemplate->dynamicSlot0 = slot;
                                else if (entry.dynamicIndex == 1) mapTemplate->dynamicSlot1 = slot;
                                break;
                        }
                    }
                    void* templatePtr = storage.get();
                    mapTemplate->jsonId = jit_register_map_literal_template_json(mapTemplate);
                    {
                        const size_t imageBytes = mapTemplate->reserved;
                        auto image = std::make_unique<char[]>(imageBytes);
                        JITMap* imageMap = reinterpret_cast<JITMap*>(image.get());
                        imageMap->magic = JIT_MAP_MAGIC;
                        imageMap->padding = mapTemplate->jsonId | JIT_MAP_REF_FLAG;
                        imageMap->capacity = static_cast<int64_t>(capacity);
                        imageMap->size = static_cast<int64_t>(elemCount);
                        for (size_t i = 0; i < elemCount; ++i) {
                            const JitMapLiteralEntry& entry = mapTemplate->entries[i];
                            JITMapEntry& target = imageMap->entries[entry.slot];
                            target.key = entry.key;
                            target.value = entry.dynamicIndex < 0 ? entry.constantValue : 0;
                            target.state = 1;
                            target.keyType = 4;
                            target.valType = entry.dynamicIndex < 0
                                ? entry.constantType : static_cast<int8_t>(3);
                        }
                        mapTemplate->mapImage = image.get();
                        mapLiteralImages.push_back(std::move(image));
                    }
                    mapLiteralTemplates.push_back(std::move(storage));
                    std::vector<int32_t> valueSlots;
                    std::vector<int32_t> typeSlots;
                    valueSlots.reserve(dynamicCount);
                    typeSlots.reserve(dynamicCount);
                    for (size_t i = 0; i < elemCount; ++i) {
                        const ASTNode& valueNode = ast.get(node.children[i * 2 + 1]);
                        bool constant = valueNode.type == NodeType::LITERAL_STRING ||
                                        valueNode.type == NodeType::LITERAL_INT ||
                                        valueNode.type == NodeType::LITERAL_FLOAT ||
                                        valueNode.type == NodeType::LITERAL_BOOL ||
                                        valueNode.type == NodeType::LITERAL_NIL;
                        if (constant) continue;
                        JITValue valVal = compileExpr(ast, node.children[i * 2 + 1]);
                        int32_t vValSlot = allocateStackSlot();
                        int32_t vTypeSlot = allocateStackSlot();
                        bool vh = static_cast<uint8_t>(valVal.valueReg) >= 8;
                        buf.emit8(0x48 | (vh ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.valueReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(vValSlot));
                        bool vth = static_cast<uint8_t>(valVal.typeReg) >= 8;
                        buf.emit8(0x48 | (vth ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.typeReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(vTypeSlot));
                        freeReg(valVal.valueReg);
                        freeReg(valVal.typeReg);
                        valueSlots.push_back(vValSlot);
                        typeSlots.push_back(vTypeSlot);
                    }
                    int32_t templateSlot = allocateStackSlot();
                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(templatePtr));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(templateSlot));
                    std::vector<int32_t> argSlots;
                    argSlots.push_back(templateSlot);
                    uint64_t helper = reinterpret_cast<uint64_t>(jit_map_create_const_template);
                    if (dynamicCount == 1) {
                        argSlots.push_back(valueSlots[0]);
                        argSlots.push_back(typeSlots[0]);
                        helper = reinterpret_cast<uint64_t>(jit_map_create_template1);
                    } else if (dynamicCount == 2) {
                        argSlots.push_back(valueSlots[0]);
                        argSlots.push_back(typeSlots[0]);
                        argSlots.push_back(valueSlots[1]);
                        argSlots.push_back(typeSlots[1]);
                        helper = reinterpret_cast<uint64_t>(jit_map_create_template2);
                    }
                    return emitNativeCall(helper, argSlots, 6);
                }
            }
            emitGCSafepoint();
            
            // Call jit_alloc_map(elemCount)
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57);                  // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = elemCount
            buf.emit8(0x48); buf.emit8(0xBF);
            buf.emit64(static_cast<uint64_t>(elemCount));
            
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_map));
            buf.emit8(0xFF); buf.emit8(0xD0);

            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx
            
            int32_t tempOffset = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(tempOffset));
            
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                  // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58); // pop rdx, rcx, rax
            
            for (size_t i = 0; i < node.children.size() && i + 1 < node.children.size(); i += 2) {
                JITValue keyVal = compileExpr(ast, node.children[i]);
                int32_t kValSlot = allocateStackSlot();
                int32_t kTypeSlot = allocateStackSlot();
                bool kh = static_cast<uint8_t>(keyVal.valueReg) >= 8;
                buf.emit8(0x48 | (kh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(keyVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(kValSlot));
                bool kth = static_cast<uint8_t>(keyVal.typeReg) >= 8;
                buf.emit8(0x48 | (kth ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(keyVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(kTypeSlot));
                freeReg(keyVal.valueReg);
                freeReg(keyVal.typeReg);
                
                JITValue valVal = compileExpr(ast, node.children[i + 1]);
                int32_t vValSlot = allocateStackSlot();
                int32_t vTypeSlot = allocateStackSlot();
                bool vh = static_cast<uint8_t>(valVal.valueReg) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(vValSlot));
                bool vth = static_cast<uint8_t>(valVal.typeReg) >= 8;
                buf.emit8(0x48 | (vth ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(vTypeSlot));
                freeReg(valVal.valueReg);
                freeReg(valVal.typeReg);
                
                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); 
                buf.emit8(0x56); buf.emit8(0x57);                  
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); 
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); 

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                
                // RDI = [rbp + tempOffset], RSI = [rbp + kValSlot], RDX = [rbp + vValSlot]
                // RCX = [rbp + kTypeSlot], R8 = [rbp + vTypeSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(tempOffset));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(kValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95); buf.emit32(static_cast<uint32_t>(vValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(kTypeSlot));
                buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(vTypeSlot));
                
                // Call jit_map_set_typed (returns new map ptr in RAX)
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_map_set_typed));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx
                
                // Update [rbp + tempOffset] with returned pointer (may differ after resize)
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                buf.emit32(static_cast<uint32_t>(tempOffset));
                
                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            X64Reg baseReg = allocateReg();
            bool baseHigh = static_cast<uint8_t>(baseReg) >= 8;
            buf.emit8(0x48 | (baseHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(baseReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(tempOffset));

            JITValue result;
            result.valueReg = baseReg;
            result.typeReg = allocateReg();
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(static_cast<uint64_t>(ValueType::MAP));
            
            return result;
        }
        
        case NodeType::INDEX_ACCESS: {
            // map/array[index] - load element dynamically based on type
            CodeBuffer& buf = codegen.getCode();
            if (!disableOptimizations && node.left != INVALID_NODE && node.right != INVALID_NODE) {
                const ASTNode& inlineLeft = ast.get(node.left);
                if (inlineLeft.type == NodeType::IDENTIFIER && inlineArrays.count(inlineLeft.name)) {
                    const ASTNode& indexNode = ast.get(node.right);
                    if (indexNode.type == NodeType::LITERAL_INT) {
                        ensureInlineArraySlots(inlineLeft.name);
                        const InlineArrayInfo& info = inlineArrays[inlineLeft.name];
                        int64_t indexValue = std::get<int64_t>(indexNode.literal.data);
                        X64Reg valReg = allocateReg();
                        X64Reg typeReg = allocateReg();
                        if (indexValue < 0 || indexValue >= info.maxLen) {
                            emitXorReg(buf, valReg);
                            emitXorReg(buf, typeReg);
                        } else {
                            emitLoadDisp32(buf, valReg, X64Reg::RBP, info.slots[static_cast<size_t>(indexValue)].first);
                            if (info.allInt) emitXorReg(buf, typeReg);
                            else emitLoadDisp32(buf, typeReg, X64Reg::RBP, info.slots[static_cast<size_t>(indexValue)].second);
                        }
                        JITValue result;
                        result.valueReg = valReg;
                        result.typeReg = typeReg;
                        return result;
                    }
                }
            }
            if (!disableOptimizations && node.left != INVALID_NODE && node.right != INVALID_NODE) {
                const ASTNode& fastLeft = ast.get(node.left);
                if (fastLeft.type == NodeType::IDENTIFIER && variables.count(fastLeft.name) &&
                    !variables[fastLeft.name].isXMMRegister && isStaticInt(ast, node.right)) {
                    VarLocation arrLoc = variables[fastLeft.name];
                    bool trustedPackedArray = knownPackedIntArrayVars.count(fastLeft.name) > 0;
                    bool trustedInt64Array = knownInt64ArrayVars.count(fastLeft.name) > 0;
                    bool trustedMapArray = knownMapVars.count(fastLeft.name) > 0;
                    bool trustedIntArray = knownIntArrayVars.count(fastLeft.name) > 0 || trustedPackedArray || trustedInt64Array;
                    JITValue idxVal = compileExpr(ast, node.right);
                    X64Reg idxReg = idxVal.valueReg;
                    if (idxVal.typeReg != X64Reg::RSP) freeReg(idxVal.typeReg);
                    X64Reg baseReg = allocateReg();
                    X64Reg typeReg = allocateReg();
                    if (arrLoc.isRegister) {
                        emitMovRegRegRaw(buf, baseReg, arrLoc.reg);
                    } else {
                        emitLoadDisp32(buf, baseReg, X64Reg::RBP, arrLoc.stackOffset);
                    }
                    std::vector<size_t> fastSlowJumps;
                    auto fastJmp = [&](uint8_t opcode) {
                        buf.emit8(0x0F); buf.emit8(opcode);
                        fastSlowJumps.push_back(buf.getOffset());
                        buf.emit32(0);
                    };
                    size_t earlyMapJump = 0;
                    size_t directMapJump = 0;
                    if (trustedMapArray) {
                        buf.emit8(0xE9);
                        directMapJump = buf.getOffset(); buf.emit32(0);
                    } else if (!trustedIntArray) {
                        emitLoadDisp32(buf, typeReg, X64Reg::RBP, arrLoc.stackOffset + 8);
                        emitCmpRegImm32SignExt(buf, typeReg, 6);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        earlyMapJump = buf.getOffset(); buf.emit32(0);
                        emitCmpRegImm32SignExt(buf, typeReg, 5);
                        fastJmp(0x85); // jne slow
                        emitTestReg64(buf, baseReg);
                        fastJmp(0x84); // jz slow
                    }
                    emitLoadDisp32(buf, typeReg, baseReg, -8);
                    if (trustedPackedArray || trustedInt64Array) {
                        emitCmpRegReg64(buf, idxReg, typeReg);
                        fastJmp(0x83); // jae slow (negative or out of bounds)
                    } else {
                        if (!(trustedIntArray && isStaticNonNegative(ast, node.right))) {
                            emitTestReg64(buf, idxReg);
                            fastJmp(0x88); // js slow
                        }
                        if (!trustedIntArray) {
                            emitTestReg64(buf, typeReg);
                            fastJmp(0x88); // js slow forwarded
                        }
                        emitCmpRegReg64(buf, idxReg, typeReg);
                        fastJmp(0x8D); // jge slow
                    }
                    size_t fastDoneJump = 0;
                    if (trustedPackedArray) {
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 2, true);
                        emitLoadImm32Or64(buf, typeReg, 0);
                        buf.emit8(0xE9);
                        fastDoneJump = buf.getOffset(); buf.emit32(0);
                    } else if (trustedInt64Array) {
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 3, false);
                        emitLoadImm32Or64(buf, typeReg, 0);
                        buf.emit8(0xE9);
                        fastDoneJump = buf.getOffset(); buf.emit32(0);
                    } else {
                        emitLoadDisp8_32(buf, typeReg, baseReg, -20);
                        emitCmpRegImm32SignExt(buf, typeReg, 254);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t fastPackedJump = buf.getOffset(); buf.emit32(0);
                        emitTestReg64(buf, typeReg);
                        fastJmp(0x85); // jne slow
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 3, false);
                        buf.emit8(0xE9);
                        size_t fastLoadDone = buf.getOffset(); buf.emit32(0);
                        size_t fastPacked = buf.getOffset();
                        buf.patch32(fastPackedJump, static_cast<uint32_t>(fastPacked - (fastPackedJump + 4)));
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 2, true);
                        size_t fastLoadDonePos = buf.getOffset();
                        buf.patch32(fastLoadDone, static_cast<uint32_t>(fastLoadDonePos - (fastLoadDone + 4)));
                        emitLoadImm32Or64(buf, typeReg, 0);
                        buf.emit8(0xE9);
                        fastDoneJump = buf.getOffset(); buf.emit32(0);
                    }

                    size_t slowStart = buf.getOffset();
                    for (size_t patch : fastSlowJumps) {
                        buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                    }
                    // Slow path keeps the same live registers and dispatches via runtime helpers.
                    int32_t slotMark = nextStackSlot;
                    int32_t slowArrSlot = allocateStackSlot();
                    int32_t slowIdxSlot = allocateStackSlot();
                    int32_t slowIdxTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, slowArrSlot, baseReg);
                    emitStoreDisp32(buf, X64Reg::RBP, slowIdxSlot, idxReg);
                    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(slowIdxTypeSlot));
                    buf.emit32(0);
                    emitLoadDisp32(buf, typeReg, X64Reg::RBP, arrLoc.stackOffset + 8);
                    emitCmpRegImm32SignExt(buf, typeReg, 6);
                    buf.emit8(0x0F); buf.emit8(0x84);
                    size_t mapBranchPatch = buf.getOffset(); buf.emit32(0);
                    emitCmpRegImm32SignExt(buf, typeReg, 5);
                    buf.emit8(0x0F); buf.emit8(0x85);
                    size_t errBranchPatch = buf.getOffset(); buf.emit32(0);
                    JITValue arrayRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_array_get),
                                                       {slowArrSlot, slowIdxSlot}, -1);
                    emitMovRegRegRaw(buf, baseReg, arrayRes.valueReg);
                    emitMovRegRegRaw(buf, typeReg, arrayRes.typeReg);
                    freeReg(arrayRes.valueReg);
                    freeReg(arrayRes.typeReg);
                    buf.emit8(0xE9);
                    size_t arrayDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t errTarget = buf.getOffset();
                    buf.patch32(errBranchPatch, static_cast<uint32_t>(errTarget - (errBranchPatch + 4)));
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_raise_index_access_error));
                    size_t mapTarget = buf.getOffset();
                    buf.patch32(mapBranchPatch, static_cast<uint32_t>(mapTarget - (mapBranchPatch + 4)));
                    if (earlyMapJump != 0) {
                        buf.patch32(earlyMapJump, static_cast<uint32_t>(mapTarget - (earlyMapJump + 4)));
                    }
                    if (directMapJump != 0) {
                        buf.patch32(directMapJump, static_cast<uint32_t>(mapTarget - (directMapJump + 4)));
                    }
                    std::vector<size_t> mapFastDoneJumps;
                    {
                        X64Reg slotReg = allocateReg();
                        X64Reg tmpReg = allocateReg();
                        X64Reg countReg = allocateReg();
                        std::vector<size_t> mapFallbackJumps;
                        auto mapJcc = [&](uint8_t opcode) {
                            buf.emit8(0x0F); buf.emit8(opcode);
                            mapFallbackJumps.push_back(buf.getOffset());
                            buf.emit32(0);
                        };
                        if (!trustedMapArray) {
                            emitTestReg64Raw(buf, baseReg);
                            mapJcc(0x84);
                            emitLoadDisp32(buf, slotReg, baseReg, -8);
                            emitTestReg64Raw(buf, slotReg);
                            mapJcc(0x88);
                        }
                        emitLoadDisp32(buf, typeReg, baseReg, -16);
                        if (!trustedMapArray) {
                            emitCmpRegImm32Raw(buf, typeReg, 0);
                            mapJcc(0x8E);
                        }
                        emitMovRegRegRaw(buf, countReg, typeReg);
                        emitAddRegImm32Raw(buf, typeReg, -1);
                        emitMovRegRegRaw(buf, slotReg, idxReg);
                        emitAndRegReg64Raw(buf, slotReg, typeReg);
                        size_t probeStart = buf.getOffset();
                        emitImulRegRegImm8Raw(buf, tmpReg, slotReg, 24);
                        emitAddRegReg64Raw(buf, tmpReg, baseReg);
                        emitCmpMemImm32Raw(buf, tmpReg, 16, 0);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t notFoundPatch = buf.getOffset(); buf.emit32(0);
                        emitCmpMemImm32Raw(buf, tmpReg, 16, 1);
                        mapJcc(0x85);
                        emitCmpMemReg64Raw(buf, tmpReg, 0, idxReg);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t foundPatch = buf.getOffset(); buf.emit32(0);
                        emitAddRegImm32Raw(buf, slotReg, 1);
                        emitAndRegReg64Raw(buf, slotReg, typeReg);
                        emitAddRegImm32Raw(buf, countReg, -1);
                        emitTestReg64Raw(buf, countReg);
                        mapJcc(0x84);
                        buf.emit8(0xE9);
                        int32_t backProbe = static_cast<int32_t>(probeStart - (buf.getOffset() + 4));
                        buf.emit32(static_cast<uint32_t>(backProbe));
                        size_t notFound = buf.getOffset();
                        buf.patch32(notFoundPatch, static_cast<uint32_t>(notFound - (notFoundPatch + 4)));
                        emitXorReg(buf, baseReg);
                        emitXorReg(buf, typeReg);
                        buf.emit8(0xE9);
                        mapFastDoneJumps.push_back(buf.getOffset()); buf.emit32(0);
                        size_t found = buf.getOffset();
                        buf.patch32(foundPatch, static_cast<uint32_t>(found - (foundPatch + 4)));
                        emitLoadDisp32(buf, baseReg, tmpReg, 8);
                        emitMovzxMem8Raw(buf, typeReg, tmpReg, 18);
                        buf.emit8(0xE9);
                        mapFastDoneJumps.push_back(buf.getOffset()); buf.emit32(0);
                        size_t mapSlow = buf.getOffset();
                        for (size_t patch : mapFallbackJumps) {
                            buf.patch32(patch, static_cast<uint32_t>(mapSlow - (patch + 4)));
                        }
                        freeReg(slotReg);
                        freeReg(tmpReg);
                        freeReg(countReg);
                        emitStoreDisp32(buf, X64Reg::RBP, slowArrSlot, baseReg);
                        emitStoreDisp32(buf, X64Reg::RBP, slowIdxSlot, idxReg);
                        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                        buf.emit32(static_cast<uint32_t>(slowIdxTypeSlot));
                        buf.emit32(0);
                        JITValue mapRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_map_get_key_typed),
                                                         {slowArrSlot, slowIdxSlot, slowIdxTypeSlot}, -1);
                        emitMovRegRegRaw(buf, baseReg, mapRes.valueReg);
                        emitMovRegRegRaw(buf, typeReg, mapRes.typeReg);
                        freeReg(mapRes.valueReg);
                        freeReg(mapRes.typeReg);
                        size_t mapDone = buf.getOffset();
                        for (size_t p : mapFastDoneJumps) {
                            buf.patch32(p, static_cast<uint32_t>(mapDone - (p + 4)));
                        }
                    }
                    for (int32_t slot = slotMark + 16; slot <= nextStackSlot; slot += 16) {
                        emitStoreDisp32ImmZero(buf, -slot);
                    }
                    nextStackSlot = slotMark;
                    size_t allDone = buf.getOffset();
                    buf.patch32(fastDoneJump, static_cast<uint32_t>(allDone - (fastDoneJump + 4)));
                    buf.patch32(arrayDoneJump, static_cast<uint32_t>(allDone - (arrayDoneJump + 4)));
                    freeReg(idxReg);
                    JITValue fastResult;
                    fastResult.valueReg = baseReg;
                    fastResult.typeReg = typeReg;
                    return fastResult;
                }
            }
            if (!disableOptimizations && node.left != INVALID_NODE && node.right != INVALID_NODE) {
                const ASTNode& fastLeft = ast.get(node.left);
                const ASTNode& rightNode = ast.get(node.right);
                if (fastLeft.type == NodeType::IDENTIFIER && variables.count(fastLeft.name) &&
                    !variables[fastLeft.name].isXMMRegister &&
                    knownMapVars.count(fastLeft.name) > 0 &&
                    rightNode.type == NodeType::IDENTIFIER && !isStaticInt(ast, node.right)) {
                    VarLocation mapLoc = variables[fastLeft.name];
                    JITValue keyVal = compileExpr(ast, node.right);
                    X64Reg keyReg = keyVal.valueReg;
                    X64Reg keyTypeReg = keyVal.typeReg;
                    X64Reg baseReg = allocateReg();
                    X64Reg typeReg = allocateReg();
                    if (mapLoc.isRegister) emitMovRegRegRaw(buf, baseReg, mapLoc.reg);
                    else emitLoadDisp32(buf, baseReg, X64Reg::RBP, mapLoc.stackOffset);
                    emitLoadDisp32(buf, typeReg, X64Reg::RBP, mapLoc.stackOffset + 8);
                    std::vector<size_t> slowJumps;
                    auto getJcc = [&](uint8_t opcode) {
                        buf.emit8(0x0F); buf.emit8(opcode);
                        slowJumps.push_back(buf.getOffset()); buf.emit32(0);
                    };
                    emitCmpRegImm32SignExt(buf, typeReg, 6);
                    getJcc(0x85);
                    emitTestReg64(buf, baseReg);
                    getJcc(0x84);
                    emitCmpRegImm32SignExt(buf, keyTypeReg, 4);
                    getJcc(0x85);
                    emitTestReg64(buf, keyReg);
                    getJcc(0x84);
                    const X64Reg callerSavedRegs[] = {
                        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                    };
                    std::vector<X64Reg> savedOuter;
                    for (X64Reg r : callerSavedRegs) {
                        if (!regInUse[static_cast<int>(r)]) continue;
                        if (r == baseReg || r == typeReg || r == keyReg || r == keyTypeReg) continue;
                        savedOuter.push_back(r);
                    }
                    for (X64Reg r : savedOuter) emitPushRegRaw(buf, r);
                    emitPushRegRaw(buf, keyReg);
                    emitPushRegRaw(buf, baseReg);
                    emitPopRegRaw(buf, X64Reg::RDI);
                    emitPopRegRaw(buf, X64Reg::RSI);
                    buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_map_get_string_fast));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
                    emitPushRegRaw(buf, X64Reg::RDX);
                    emitPushRegRaw(buf, X64Reg::RAX);
                    emitPopRegRaw(buf, baseReg);
                    emitPopRegRaw(buf, typeReg);
                    for (auto it = savedOuter.rbegin(); it != savedOuter.rend(); ++it) {
                        emitPopRegRaw(buf, *it);
                    }
                    buf.emit8(0xE9);
                    size_t fastDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t slowStart = buf.getOffset();
                    for (size_t patch : slowJumps) {
                        buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                    }
                    int32_t slotMark = nextStackSlot;
                    int32_t argContainer = allocateStackSlot();
                    int32_t argType = allocateStackSlot();
                    int32_t argKey = allocateStackSlot();
                    int32_t argKeyType = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argContainer, baseReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argType, typeReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKey, keyReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKeyType, keyTypeReg);
                    JITValue slowRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_index_get_typed),
                                                      {argContainer, argType, argKey, argKeyType}, -1, false);
                    emitPushRegRaw(buf, slowRes.typeReg);
                    emitPushRegRaw(buf, slowRes.valueReg);
                    emitPopRegRaw(buf, baseReg);
                    emitPopRegRaw(buf, typeReg);
                    freeReg(slowRes.valueReg);
                    if (slowRes.typeReg != X64Reg::RSP) freeReg(slowRes.typeReg);
                    for (int32_t slot = slotMark + 16; slot <= nextStackSlot; slot += 16) {
                        emitStoreDisp32ImmZero(buf, -slot);
                    }
                    nextStackSlot = slotMark;
                    size_t fastDone = buf.getOffset();
                    buf.patch32(fastDoneJump, static_cast<uint32_t>(fastDone - (fastDoneJump + 4)));
                    freeReg(keyReg);
                    if (keyTypeReg != X64Reg::RSP) freeReg(keyTypeReg);
                    JITValue fastResult;
                    fastResult.valueReg = baseReg;
                    fastResult.typeReg = typeReg;
                    return fastResult;
                }
            }
            bool fastLiteralStringKey = false;
            uint64_t fastKeyPtrValue = 0;
            uint32_t fastKeyHashValue = 0;
            if (node.right != INVALID_NODE) {
                const ASTNode& keyNode = ast.get(node.right);
                if (keyNode.type == NodeType::LITERAL_STRING) {
                    const std::string& keyText = std::get<std::string>(keyNode.literal.data);
                    fastKeyPtrValue = reinterpret_cast<uint64_t>(jit_alloc_immortal_string(keyText));
                    fastKeyHashValue = jitHashBytes32(keyText.data(), keyText.size());
                    fastLiteralStringKey = true;
                }
            }
            int32_t valOffset = allocateStackSlot();
            int32_t typeOffset = allocateStackSlot();
            int32_t arrSlot = allocateStackSlot();
            int32_t arrTypeSlot = allocateStackSlot();
            int32_t idxSlot = allocateStackSlot();
            int32_t idxTypeSlot = allocateStackSlot();

            JITValue arrVal = compileExpr(ast, node.left);
            X64Reg arrReg = arrVal.valueReg;
            X64Reg tReg = arrVal.typeReg;

            // Save arrVal.valueReg to [rbp + arrSlot]
            bool arrHigh = static_cast<uint8_t>(arrReg) >= 8;
            buf.emit8(0x48 | (arrHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(arrReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // Save arrVal.typeReg to [rbp + arrTypeSlot]
            bool tHigh = static_cast<uint8_t>(tReg) >= 8;
            buf.emit8(0x48 | (tHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(tReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));

            freeReg(arrVal.valueReg);
            freeReg(arrVal.typeReg);

            JITValue idxVal = compileExpr(ast, node.right);
            X64Reg idxReg = idxVal.valueReg;

            // Save idxVal.valueReg to [rbp + idxSlot]
            bool idxHigh = static_cast<uint8_t>(idxReg) >= 8;
            buf.emit8(0x48 | (idxHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(idxReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(idxSlot));
            bool idxTypeHigh = static_cast<uint8_t>(idxVal.typeReg) >= 8;
            buf.emit8(0x48 | (idxTypeHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(idxVal.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(idxTypeSlot));

            freeReg(idxVal.valueReg);
            freeReg(idxVal.typeReg);

            // Check if arr is MAP
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(static_cast<uint8_t>(ValueType::MAP));
            
            buf.emit8(0x0F); buf.emit8(0x84); // je is_map
            size_t isMapJump = buf.size();
            buf.emit32(0);

            // Reject non-array index targets before entering the array fast path.
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(5);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t arrayOkJump = buf.size();
            buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_raise_index_access_error));
            size_t arrayOkPos = buf.size();
            buf.patch32(arrayOkJump, static_cast<uint32_t>(arrayOkPos - (arrayOkJump + 4)));
            
            // --- ARRAY GET ---
            std::vector<size_t> arrayGetFastDoneJumps;
            {
                const X64Reg fastScratch[] = {X64Reg::RAX, X64Reg::RCX, X64Reg::RDX};
                std::vector<X64Reg> savedFast;
                for (X64Reg r : fastScratch) {
                    if (regInUse[static_cast<int>(r)]) {
                        bool hi = static_cast<uint8_t>(r) >= 8;
                        if (hi) buf.emit8(0x41);
                        buf.emit8(static_cast<uint8_t>(0x50 + (static_cast<uint8_t>(r) & 0x7)));
                        savedFast.push_back(r);
                    }
                }
                std::vector<size_t> slowJumps;
                auto jmpSlow = [&](uint8_t opcode) {
                    buf.emit8(0x0F); buf.emit8(opcode);
                    slowJumps.push_back(buf.getOffset());
                    buf.emit32(0);
                };
                emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, arrSlot);
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0); // test rax, rax
                jmpSlow(0x84); // jz slow
                emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, idxSlot);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                buf.emit32(static_cast<uint32_t>(idxTypeSlot));
                buf.emit8(0x00);
                jmpSlow(0x85); // jne slow
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
                jmpSlow(0x88); // js slow
                // magic check
                buf.emit8(0x8B); buf.emit8(0x50); buf.emit8(0xE8); // mov edx, [rax - 24]
                buf.emit8(0x81); buf.emit8(0xFA); buf.emit32(0x41525259u); // cmp edx, ARRAY_MAGIC
                jmpSlow(0x85); // jne slow
                // size
                emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RAX, -8);
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xD2); // test rdx, rdx
                jmpSlow(0x88); // js slow forwarded
                buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD1); // cmp rcx, rdx
                jmpSlow(0x8D); // jge slow
                // elemType
                buf.emit8(0x8B); buf.emit8(0x50); buf.emit8(0xEC); // mov edx, [rax - 20]
                buf.emit8(0x81); buf.emit8(0xFA); buf.emit32(254u); // cmp edx, PACKED_INT
                buf.emit8(0x0F); buf.emit8(0x84); size_t packedJump = buf.getOffset(); buf.emit32(0);
                buf.emit8(0x85); buf.emit8(0xD2); // test edx, edx
                jmpSlow(0x85); // jne slow
                // generic int64 load
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x04); buf.emit8(0xC8); // mov rax, [rax + rcx*8]
                buf.emit8(0xEB); size_t loadDoneJump1 = buf.getOffset(); buf.emit8(0);
                size_t packedTarget = buf.getOffset();
                buf.patch32(packedJump, static_cast<uint32_t>(packedTarget - (packedJump + 4)));
                buf.emit8(0x48); buf.emit8(0x63); buf.emit8(0x04); buf.emit8(0x88); // movsxd rax, dword [rax + rcx*4]
                size_t loadDone = buf.getOffset();
                buf.patch8(loadDoneJump1, static_cast<uint8_t>(loadDone - (loadDoneJump1 + 1)));
                emitStoreDisp32(buf, X64Reg::RBP, valOffset, X64Reg::RAX);
                emitXorReg(buf, X64Reg::RDX);
                emitStoreDisp32(buf, X64Reg::RBP, typeOffset, X64Reg::RDX);
                for (auto it = savedFast.rbegin(); it != savedFast.rend(); ++it) {
                    bool hi = static_cast<uint8_t>(*it) >= 8;
                    if (hi) buf.emit8(0x41);
                    buf.emit8(static_cast<uint8_t>(0x58 + (static_cast<uint8_t>(*it) & 0x7)));
                }
                buf.emit8(0xE9);
                arrayGetFastDoneJumps.push_back(buf.getOffset());
                buf.emit32(0);
                size_t slowStart = buf.getOffset();
                for (size_t patch : slowJumps) {
                    buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                }
                for (auto it = savedFast.rbegin(); it != savedFast.rend(); ++it) {
                    bool hi = static_cast<uint8_t>(*it) >= 8;
                    if (hi) buf.emit8(0x41);
                    buf.emit8(static_cast<uint8_t>(0x58 + (static_cast<uint8_t>(*it) & 0x7)));
                }
            }
            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
            
            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // RSI = [rbp + idxSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));
            
            // Call jit_array_get
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_array_get));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save RAX (value) to valOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); 
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            // Save RDX (type) to typeOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            
            buf.emit8(0xE9); // jmp loadResultTarget
            size_t doneJump = buf.size();
            buf.emit32(0);
            
            // --- MAP GET ---
            size_t isMapTarget = buf.size();
            buf.patch32(isMapJump, static_cast<int32_t>(isMapTarget - (isMapJump + 4)));

            size_t fastMapDonePatch = 0;
            if (fastLiteralStringKey) {
                int freePreferred = 0;
                const X64Reg preferredRegs[] = {X64Reg::RAX, X64Reg::RCX, X64Reg::RDX,
                                                X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11};
                for (X64Reg reg : preferredRegs) {
                    if (!regInUse[static_cast<int>(reg)]) ++freePreferred;
                }
                if (freePreferred >= 3) {
                    X64Reg mapReg = allocateReg();
                    X64Reg auxReg = allocateReg();
                    X64Reg keyReg = allocateReg();
                    auto emitTestSelf = [&](X64Reg reg) {
                        uint8_t code = static_cast<uint8_t>(reg);
                        bool high = code >= 8;
                        buf.emit8(0x48 | (high ? 0x05 : 0));
                        buf.emit8(0x85);
                        buf.emit8(0xC0 | ((code & 7) << 3) | (code & 7));
                    };
                    std::vector<size_t> slowPatches;
                    auto emitJcc32 = [&](uint8_t opcode) {
                        buf.emit8(0x0F);
                        buf.emit8(opcode);
                        slowPatches.push_back(buf.size());
                        buf.emit32(0);
                    };
                    emitLoadDisp32(buf, mapReg, X64Reg::RBP, arrSlot);
                    emitTestSelf(mapReg);
                    emitJcc32(0x84); // jz slow
                    emitLoadDisp32(buf, auxReg, mapReg, -8); // map size
                    emitTestSelf(auxReg);
                    emitJcc32(0x88); // js slow (forwarded map)
                    emitLoadDisp32(buf, auxReg, mapReg, -16); // capacity
                    {
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        buf.emit8(0x48 | (auxCode >= 8 ? 0x01 : 0));
                        buf.emit8(0xFF);
                        buf.emit8(0xC8 | (auxCode & 7)); // dec auxReg -> mask
                    }
                    emitMovImm64(buf, keyReg, fastKeyHashValue);
                    {
                        uint8_t keyCode = static_cast<uint8_t>(keyReg);
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        buf.emit8(0x48 | (auxCode >= 8 ? 0x04 : 0) | (keyCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x21); // and keyReg, auxReg
                        buf.emit8(0xC0 | ((auxCode & 7) << 3) | (keyCode & 7));
                    }
                    {
                        uint8_t keyCode = static_cast<uint8_t>(keyReg);
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        bool keyHigh = keyCode >= 8;
                        bool auxHigh = auxCode >= 8;
                        buf.emit8(0x48 | (auxHigh ? 0x04 : 0) |
                                  (keyHigh ? 0x02 : 0) | (keyHigh ? 0x01 : 0));
                        buf.emit8(0x8D); // lea auxReg, [keyReg + keyReg*2]
                        buf.emit8(0x04 | ((auxCode & 7) << 3));
                        buf.emit8(0x40 | ((keyCode & 7) << 3) | (keyCode & 7));
                        buf.emit8(0x48 | (auxHigh ? 0x01 : 0));
                        buf.emit8(0xC1);
                        buf.emit8(0xE0 | (auxCode & 7));
                        buf.emit8(3);
                        uint8_t mapCode = static_cast<uint8_t>(mapReg);
                        buf.emit8(0x48 | (auxHigh ? 0x04 : 0) | (mapCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x01); // add mapReg, auxReg
                        buf.emit8(0xC0 | ((auxCode & 7) << 3) | (mapCode & 7));
                    }
                    emitMovImm64(buf, keyReg, fastKeyPtrValue);
                    {
                        uint8_t mapCode = static_cast<uint8_t>(mapReg);
                        uint8_t keyCode = static_cast<uint8_t>(keyReg);
                        if (mapCode >= 8) buf.emit8(0x41);
                        buf.emit8(0x80);
                        buf.emit8(0x78 | (mapCode & 7));
                        buf.emit8(16);
                        buf.emit8(1);
                        if (mapCode >= 8) buf.emit8(0x41);
                        buf.emit8(0x80);
                        buf.emit8(0x78 | (mapCode & 7));
                        buf.emit8(17);
                        buf.emit8(4);
                        buf.emit8(0x48 | (keyCode >= 8 ? 0x04 : 0) | (mapCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x39); // cmp [mapReg], keyReg
                        buf.emit8((keyCode & 7) << 3 | (mapCode & 7));
                    }
                    emitJcc32(0x85); // jne slow
                    {
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        uint8_t mapCode = static_cast<uint8_t>(mapReg);
                        emitLoadDisp32(buf, auxReg, mapReg, 8);
                        emitStoreDisp32(buf, X64Reg::RBP, valOffset, auxReg);
                        buf.emit8(0x40 | (auxCode >= 8 ? 0x04 : 0) | (mapCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x0F);
                        buf.emit8(0xB6);
                        buf.emit8(0x40 | ((auxCode & 7) << 3) | (mapCode & 7));
                        buf.emit8(18);
                        emitStoreDisp32(buf, X64Reg::RBP, typeOffset, auxReg);
                    }
                    buf.emit8(0xE9);
                    fastMapDonePatch = buf.size();
                    buf.emit32(0);
                    size_t slowStart = buf.size();
                    for (size_t patch : slowPatches) {
                        buf.patch32(patch, static_cast<int32_t>(slowStart - (patch + 4)));
                    }
                    freeReg(mapReg);
                    freeReg(auxReg);
                    freeReg(keyReg);
                }
            }

            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
            
            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // RSI = [rbp + idxSlot]; RDX = [rbp + idxTypeSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(idxTypeSlot));
            
            // Call jit_map_get_key_typed (returns value in RAX and type in RDX)
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_map_get_key_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save RAX (value) to valOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); 
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            // Save RDX (type) to typeOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            
            // --- LOAD RESULTS ---
            size_t loadResultTarget = buf.size();
            buf.patch32(doneJump, static_cast<int32_t>(loadResultTarget - (doneJump + 4)));
            for (size_t fastDone : arrayGetFastDoneJumps) {
                buf.patch32(fastDone, static_cast<uint32_t>(loadResultTarget - (fastDone + 4)));
            }
            if (fastMapDonePatch != 0) {
                buf.patch32(fastMapDonePatch, static_cast<int32_t>(loadResultTarget - (fastMapDonePatch + 4)));
            }
            
            // Load final results into registers
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (resHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            bool typeHighDst = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHighDst ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            return result;
        }
        
        case NodeType::MEMBER_ACCESS: {
            CodeBuffer& buf = codegen.getCode();
            
            const ASTNode& leftNode = ast.get(node.left);
            if (leftNode.type == NodeType::IDENTIFIER) {
                auto aliasIt = stdlibAliases.find(leftNode.name);
                if (aliasIt != stdlibAliases.end() && aliasIt->second == "math") {
                    if (node.name == "PI" || node.name == "pi" || node.name == "E" || node.name == "e") {
                        double val = (node.name == "PI" || node.name == "pi") ? 3.14159265358979323846 : 2.71828182845904523536;
                        uint64_t bits;
                        std::memcpy(&bits, &val, sizeof(bits));
                        
                        JITValue result;
                        result.valueReg = allocateReg();
                        result.typeReg = allocateReg();
                        
                        bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                        buf.emit64(bits);
                        
                        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit64(1); // Float
                        return result;
                    }
                }
            }
            
            // Fast-path Object Resolution (Avoid Double-Tax)
            X64Reg objReg = X64Reg::RAX;
            bool freeObjVal = false, freeObjType = false;
            JITValue objVal;
            
            auto objIt = (leftNode.type == NodeType::IDENTIFIER) ? variables.find(leftNode.name) : variables.end();
            if (objIt != variables.end() && objIt->second.isRegister && !objIt->second.isXMMRegister) {
                objReg = objIt->second.reg;
            } else if (objIt != variables.end() && !objIt->second.isRegister) {
                objReg = allocateReg();
                freeObjVal = true;
                int32_t offset = objIt->second.stackOffset;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (objHigh ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            } else {
                objVal = compileExpr(ast, node.left);
                objReg = objVal.valueReg;
                freeObjVal = true;
                freeObjType = true;
            }
            
            std::unordered_set<int32_t> distinctIndices;
            int32_t uniqueFieldIdx = -1;
            for (const auto& [name, info] : structs) {
                for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                    if (info.fieldNames[i] == node.name) {
                        distinctIndices.insert(static_cast<int32_t>(i));
                        uniqueFieldIdx = static_cast<int32_t>(i);
                        break;
                    }
                }
            }

            // Handle .length on arrays, maps, and strings when no struct defines that field
            if (node.name == "length" && distinctIndices.empty()) {
                X64Reg dst = allocateReg();
                JITValue result;
                result.valueReg = dst;
                result.typeReg = allocateReg();
                if (objIt != variables.end()) {
                    int32_t typeOffset = objIt->second.stackOffset + 8;
                    emitLoadDisp32(buf, result.typeReg, X64Reg::RBP, typeOffset);
                    auto emitLenTypeTest = [&](uint8_t expected) {
                        bool th = static_cast<uint8_t>(result.typeReg) >= 8;
                        buf.emit8(0x48 | (th ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xF8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                        buf.emit8(expected);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t patch = buf.getOffset(); buf.emit32(0);
                        return patch;
                    };
                    std::vector<size_t> okPatches;
                    okPatches.push_back(emitLenTypeTest(4));
                    okPatches.push_back(emitLenTypeTest(5));
                    okPatches.push_back(emitLenTypeTest(6));
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitMovImm64(buf, X64Reg::RAX,
                                  reinterpret_cast<uint64_t>(jit_raise_length_access_error));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    size_t okPos = buf.getOffset();
                    for (size_t patch : okPatches) {
                        buf.patch32(patch, static_cast<uint32_t>(okPos - (patch + 4)));
                    }
                } else {
                    if (!freeObjType) {
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                        emitMovImm64(buf, X64Reg::RAX,
                                      reinterpret_cast<uint64_t>(jit_raise_length_access_error));
                        buf.emit8(0xFF); buf.emit8(0xD0);
                    } else {
                        std::vector<size_t> okPatches;
                        for (uint8_t expected : {static_cast<uint8_t>(4), static_cast<uint8_t>(5), static_cast<uint8_t>(6)}) {
                            bool th = static_cast<uint8_t>(objVal.typeReg) >= 8;
                            buf.emit8(0x48 | (th ? 0x01 : 0));
                            buf.emit8(0x83);
                            buf.emit8(0xF8 | (static_cast<uint8_t>(objVal.typeReg) & 0x7));
                            buf.emit8(expected);
                            buf.emit8(0x0F); buf.emit8(0x84);
                            size_t patch = buf.getOffset(); buf.emit32(0);
                            okPatches.push_back(patch);
                        }
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                        emitMovImm64(buf, X64Reg::RAX,
                                      reinterpret_cast<uint64_t>(jit_raise_length_access_error));
                        buf.emit8(0xFF); buf.emit8(0xD0);
                        size_t okPos = buf.getOffset();
                        for (size_t patch : okPatches) {
                            buf.patch32(patch, static_cast<uint32_t>(okPos - (patch + 4)));
                        }
                    }
                }
                emitLoadDisp32(buf, dst, objReg, -8);
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
                buf.emit8(0x79); // jns done
                size_t lenDonePatch = buf.getOffset(); buf.emit8(0);
                // resolve forwarding chain from objReg (typeReg is a scratch temp here)
                buf.emit8(0x48 | ((static_cast<uint8_t>(objReg) >= 8 ? 0x04 : 0)) | (static_cast<uint8_t>(result.typeReg) >= 8 ? 0x01 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(objReg) & 0x7) << 3) | (static_cast<uint8_t>(result.typeReg) & 0x7));
                size_t lenLoop = buf.getOffset();
                emitLoadDisp32(buf, result.typeReg, result.typeReg, 0);
                emitLoadDisp32(buf, dst, result.typeReg, -8);
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
                buf.emit8(0x79); // jns done
                size_t lenDonePatch2 = buf.getOffset(); buf.emit8(0);
                buf.emit8(0xEB);
                int8_t back = static_cast<int8_t>(lenLoop - (buf.getOffset() + 1));
                buf.emit8(static_cast<uint8_t>(back));
                // result.typeReg holds pointer only in slow path; initialize type tag on both paths to 0
                // Jump targets land before type initialization below.
                size_t donePos = buf.getOffset();
                buf.patch8(lenDonePatch, static_cast<uint8_t>(donePos - (lenDonePatch + 1)));
                buf.patch8(lenDonePatch2, static_cast<uint8_t>(donePos - (lenDonePatch2 + 1)));
                emitMovImm64(buf, result.typeReg, 0);

                if (freeObjVal) {
                    if (freeObjType) {
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                    } else {
                        freeReg(objReg);
                    }
                }
                return result;
            }

            X64Reg resVal = allocateReg();
            X64Reg resType = allocateReg();

            bool objIsLocalVar = objIt != variables.end() && !objIt->second.isXMMRegister;
            bool directStructField = distinctIndices.size() == 1 && uniqueFieldIdx >= 0;
            if (directStructField) {
                if (objIt == variables.end()) {
                    bool typeHigh = static_cast<uint8_t>(objVal.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(objVal.typeReg) & 0x7));
                    buf.emit8(7);
                    buf.emit8(0x0F); buf.emit8(0x84);
                    size_t validPatch = buf.getOffset(); buf.emit32(0);
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitMovImm64(buf, X64Reg::RAX,
                                  reinterpret_cast<uint64_t>(jit_raise_member_access_error));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    size_t validPos = buf.getOffset();
                    buf.patch32(validPatch, static_cast<uint32_t>(validPos - (validPatch + 4)));
                } else if (objIsLocalVar) {
                    int32_t typeOffset = objIt->second.stackOffset + 8;
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                    buf.emit32(static_cast<uint32_t>(typeOffset));
                    buf.emit8(7);
                    buf.emit8(0x0F); buf.emit8(0x84);
                    size_t validPatch = buf.getOffset(); buf.emit32(0);
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitMovImm64(buf, X64Reg::RAX,
                                  reinterpret_cast<uint64_t>(jit_raise_member_access_error));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    size_t validPos = buf.getOffset();
                    buf.patch32(validPatch, static_cast<uint32_t>(validPos - (validPatch + 4)));
                } else {
                    directStructField = false;
                }
            }

            if (directStructField) {
                int32_t fieldOffset = uniqueFieldIdx * 16;
                bool valHigh = static_cast<uint8_t>(resVal) >= 8;
                bool typeHigh = static_cast<uint8_t>(resType) >= 8;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;

                // Load Value: mov resVal, [objReg + fieldOffset]
                buf.emit8(0x48 | (valHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                buf.emit8(0x8B);
                if (fieldOffset < 128) {
                    buf.emit8(0x40 | ((static_cast<uint8_t>(resVal) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit8(static_cast<uint8_t>(fieldOffset));
                } else {
                    buf.emit8(0x80 | ((static_cast<uint8_t>(resVal) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit32(static_cast<uint32_t>(fieldOffset));
                }

                // Load Type: mov resType, [objReg + fieldOffset + 8]
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                buf.emit8(0x8B);
                if (fieldOffset + 8 < 128) {
                    buf.emit8(0x40 | ((static_cast<uint8_t>(resType) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                } else {
                    buf.emit8(0x80 | ((static_cast<uint8_t>(resType) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                }
            } else {
                // Runtime collision-safe field resolution via structId
                int32_t objSlot = allocateStackSlot();
                int32_t outValSlot = allocateStackSlot();
                int32_t outTypeSlot = allocateStackSlot();
                bool oh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (oh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(objSlot));

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(objSlot));
                emitMovImm64(buf, X64Reg::RSI, reinterpret_cast<uint64_t>(jit_intern_field_name(node.name)));
                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_struct_get_field_ptr));

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);

                // RAX = fieldPtr; load [rax] and [rax + 8] into RCX then slots
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x08); // mov rcx, [rax]
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(outValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x48); buf.emit8(0x08); // mov rcx, [rax + 8]
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(outTypeSlot));

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                bool vh = static_cast<uint8_t>(resVal) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0));
                buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(resVal) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(outValSlot));
                bool th = static_cast<uint8_t>(resType) >= 8;
                buf.emit8(0x48 | (th ? 0x04 : 0));
                buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(resType) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(outTypeSlot));
            }

            if (freeObjVal) {
                if (freeObjType) {
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                } else {
                    freeReg(objReg);
                }
            }
            
            JITValue result;
            result.valueReg = resVal;
            result.typeReg = resType;
            return result;
        }
        
        case NodeType::STRUCT_INIT: {
            emitGCSafepoint();
            std::vector<std::string> fields;
            std::vector<NodeIndex> initializers;
            int64_t structId = 0;
            
            auto it = structs.find(node.name);
            if (it != structs.end()) {
                fields = it->second.fieldNames;
                initializers = node.children;
                structId = it->second.structId;
            } else {
                fields = node.paramNames;
                initializers = node.children;
                if (!fields.empty()) {
                    structId = jit_register_struct_meta(fields);
                }
            }
            
            if (fields.empty()) {
                JITValue result;
                result.valueReg = allocateReg();
                result.typeReg = allocateReg();
                emitMovImm64(codegen.getCode(), result.valueReg, 0);
                emitMovImm64(codegen.getCode(), result.typeReg, 7);
                return result;
            }
            
            int64_t numFields = static_cast<int64_t>(fields.size());
            CodeBuffer& buf = codegen.getCode();
            
            // Allocate struct on heap via jit_alloc_struct_typed(numFields, structId)
            buf.emit8(0x51); buf.emit8(0x52); // push rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // mov rdi, numFields; mov rsi, structId
            emitMovImm64(buf, X64Reg::RDI, static_cast<uint64_t>(numFields));
            emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(structId));

            // call jit_alloc_struct_typed
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_struct_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);

            // Restore stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save returned struct ptr from RAX to structSlot
            int32_t structSlot = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(structSlot));

            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                                   // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59);                                   // pop rdx, rcx

            // Initialize each field
            for (size_t i = 0; i < fields.size(); ++i) {
                int32_t fieldOffset = static_cast<int32_t>(i * 16);
                
                if (i < initializers.size()) {
                    JITValue val = compileExpr(ast, initializers[i]);
                    
                    // Load struct ptr into R11: mov r11, [rbp + structSlot]
                    buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                    buf.emit32(static_cast<uint32_t>(structSlot));
                    
                    // mov [r11 + fieldOffset], val.valueReg
                    bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                    buf.emit8(0x49 | (valHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    if (fieldOffset < 128) {
                        buf.emit8(0x40 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset));
                    } else {
                        buf.emit8(0x80 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset));
                    }
                    
                    // mov [r11 + fieldOffset + 8], val.typeReg
                    bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                    buf.emit8(0x49 | (typeHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3) | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                    
                    freeReg(val.valueReg);
                    freeReg(val.typeReg);
                } else {
                    // Load struct ptr into R11: mov r11, [rbp + structSlot]
                    buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x9D);
                    buf.emit32(static_cast<uint32_t>(structSlot));

                    // mov qword ptr [r11 + fieldOffset], 0
                    buf.emit8(0x49); buf.emit8(0xC7);
                    if (fieldOffset < 128) {
                        buf.emit8(0x40 | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset));
                    } else {
                        buf.emit8(0x80 | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset));
                    }
                    buf.emit32(0);

                    // mov qword ptr [r11 + fieldOffset + 8], 0
                    buf.emit8(0x49); buf.emit8(0xC7);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | 3);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | 3);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                    buf.emit32(0);
                }
            }
            
            // Return pointer to heap struct
            JITValue result;
            result.valueReg = allocateReg();
            result.typeReg = allocateReg();
            
            // mov result.valueReg, [rbp + structSlot]
            bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x04 : 0));
            buf.emit8(0x8B);
            buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(structSlot));
            
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(7); // Struct pointer type
            
            return result;
        }
        
        case NodeType::AWAIT_EXPR: {
            emitGCSafepoint();
            JITValue val = compileExpr(ast, node.left);
            CodeBuffer& buf = codegen.getCode();

            if (!compilingStandaloneFn) {
                knownIntVars.clear();
                knownFloatVars.clear();
                knownStringVars.clear();
            }

            // Check if val.typeReg == 10 (ASYNC_HANDLE)
            bool tHigh = static_cast<uint8_t>(val.typeReg) >= 8;
            buf.emit8(0x48 | (tHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 + (static_cast<uint8_t>(val.typeReg) & 0x7));
            buf.emit8(10); // ASYNC_HANDLE

            buf.emit8(0x0F); buf.emit8(0x85); // jne skip_await
            size_t jnePatch = buf.getOffset();
            buf.emit32(0);

            int32_t handleSlot = allocateStackSlot();
            int32_t retValSlot = allocateStackSlot();
            int32_t retTypeSlot = allocateStackSlot();

            bool vHigh = static_cast<uint8_t>(val.valueReg) >= 8;
            buf.emit8(0x48 | (vHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(handleSlot));
            emitGCSafepoint();

            // Preserve caller-saved registers
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57);
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(handleSlot));

            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_await_task));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Store returned {RAX=val, RDX=type}
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(retValSlot));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(retTypeSlot));

            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

            buf.emit8(0x48 | (vHigh ? 0x04 : 0));
            buf.emit8(0x8B);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(retValSlot));

            buf.emit8(0x48 | (tHigh ? 0x04 : 0));
            buf.emit8(0x8B);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(retTypeSlot));

            buf.patch32(jnePatch, static_cast<uint32_t>(buf.getOffset() - (jnePatch + 4)));
            return val;
        }
        
        default:
            throw std::runtime_error("Unsupported expression node type in JIT compiler");
    }
}




} // namespace nevaarize
