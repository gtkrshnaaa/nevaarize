#include "jit_internal.hpp"
#include "grammar.hpp"
#include "numeric_text.hpp"
#include "stdio_io.hpp"
#include "path_util.hpp"

namespace nevaarize {

void JIT::compileAssignment(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    std::vector<size_t> jumpsToEndOfAssignment;
    
    // Peephole Optimization: Direct Arithmetic for Accumulators (Registers & Stack)
    bool peepholeOptimized = false;
    bool isPotentialGlobalAssign = !variables.count(node.name) && isVisibleGlobal(node.name);
    if (!disableOptimizations && !isReplMode && !isPotentialGlobalAssign && node.left != INVALID_NODE) {
        const ASTNode& exprNode = ast.get(node.left);
        if (exprNode.type == NodeType::BINARY_OP && 
            (exprNode.binaryOp == BinaryOp::ADD || exprNode.binaryOp == BinaryOp::SUB)) {
            
            const ASTNode& leftOperand = ast.get(exprNode.left);
            const ASTNode& rightOperand = ast.get(exprNode.right);
            
            if (leftOperand.type == NodeType::IDENTIFIER && leftOperand.name == node.name && 
                rightOperand.type == NodeType::LITERAL_INT && knownIntVars.count(node.name) > 0) {
                
                auto it = variables.find(node.name);
                if (it != variables.end()) {
                    int64_t immVal = std::get<int64_t>(rightOperand.literal.data);
                    if (immVal >= -2147483648LL && immVal <= 2147483647LL) {
                        CodeBuffer& buf = codegen.getCode();
                        if (it->second.isRegister) {
                            X64Reg targetReg = it->second.reg;
                            bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                            if (immVal == 1 && exprNode.binaryOp == BinaryOp::ADD) {
                                buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0xFF); buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                            } else if (immVal == 1 && exprNode.binaryOp == BinaryOp::SUB) {
                                buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0xFF); buf.emit8(0xC8 | (static_cast<uint8_t>(targetReg) & 0x7));
                            } else {
                                buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0x81);
                                buf.emit8((exprNode.binaryOp == BinaryOp::ADD ? 0xC0 : 0xE8) | (static_cast<uint8_t>(targetReg) & 0x7));
                                buf.emit32(static_cast<uint32_t>(immVal));
                            }
                        } else {
                            int32_t offset = it->second.stackOffset;
                            buf.emit8(0x48); buf.emit8(0x81);
                            buf.emit8(exprNode.binaryOp == BinaryOp::ADD ? 0x85 : 0xAD);
                            buf.emit32(static_cast<uint32_t>(offset));
                            buf.emit32(static_cast<uint32_t>(immVal));
                        }
                        peepholeOptimized = true;
                    }
                }
            } else if (leftOperand.type == NodeType::IDENTIFIER && leftOperand.name == node.name && 
                   rightOperand.type == NodeType::LITERAL_FLOAT && knownFloatVars.count(node.name) > 0) {
                
                auto it = variables.find(node.name);
                if (it != variables.end()) {
                    double immVal = std::get<double>(rightOperand.literal.data);
                    uint64_t bits;
                    std::memcpy(&bits, &immVal, sizeof(bits));

                    CodeBuffer& buf = codegen.getCode();

                    // Determine the SSE opcode for the binary operation
                    uint8_t sseOpcode = 0;
                    switch (exprNode.binaryOp) {
                        case BinaryOp::ADD: sseOpcode = 0x58; break; // addsd
                        case BinaryOp::SUB: sseOpcode = 0x5C; break; // subsd
                        case BinaryOp::MUL: sseOpcode = 0x59; break; // mulsd
                        case BinaryOp::DIV: sseOpcode = 0x5E; break; // divsd
                        default: break;
                    }

                    if (it->second.isXMMRegister && sseOpcode != 0) {
                        // === XMM-NATIVE FAST PATH ===
                        // Variable is pinned to an XMM register.
                        X64Reg targetXMM = it->second.reg;
                        uint8_t tIdx = static_cast<uint8_t>(targetXMM) - static_cast<uint8_t>(X64Reg::XMM0);

                        std::string constKey = nevaarize::formatDecimal(bits);
                        auto hcIt = hoistedFloatConstants.find(constKey);

                        if (hcIt != hoistedFloatConstants.end()) {
                            // Constant is hoisted to an XMM register.
                            // Emit: addsd/subsd/mulsd/divsd xmmTarget, xmmConst
                            uint8_t cIdx = static_cast<uint8_t>(hcIt->second) - static_cast<uint8_t>(X64Reg::XMM0);
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode);
                            buf.emit8(0xC0 | (tIdx << 3) | cIdx);
                        } else {
                            // Constant not hoisted - load into XMM1 scratch and operate
                            buf.emit8(0x48); buf.emit8(0xB8);
                            buf.emit64(bits);
                            // movq xmm1, rax
                            buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E); buf.emit8(0xC8);
                            // op xmmTarget, xmm1
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode);
                            buf.emit8(0xC0 | (tIdx << 3) | 1);
                        }
                    } else if (it->second.isRegister) {
                        // GPR-pinned variable (legacy path)
                        X64Reg targetReg = it->second.reg;
                        bool regHigh = static_cast<uint8_t>(targetReg) >= 8;

                        buf.emit8(0x66); buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x6E);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));

                        buf.emit8(0x48); buf.emit8(0xB8);
                        buf.emit64(bits);

                        buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                        buf.emit8(0xC8);

                        if (sseOpcode != 0) {
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode); buf.emit8(0xC1);
                        }

                        buf.emit8(0x66); buf.emit8(0x48 | (regHigh ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x7E);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                    } else {
                        // Stack variable (original path)
                        int32_t offset = it->second.stackOffset;

                        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                        buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(offset));

                        buf.emit8(0x48); buf.emit8(0xB8); buf.emit64(bits);
                        buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E); buf.emit8(0xC8);

                        if (sseOpcode != 0) {
                            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(sseOpcode); buf.emit8(0xC1);
                        }

                        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
                        buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(offset));
                    }
                    peepholeOptimized = true;
                }
            } else if (!peepholeOptimized && !disableOptimizations &&
                       leftOperand.type == NodeType::IDENTIFIER && leftOperand.name == node.name &&
                       knownFloatVars.count(node.name) > 0 &&
                       (exprNode.binaryOp == BinaryOp::ADD || exprNode.binaryOp == BinaryOp::SUB ||
                        exprNode.binaryOp == BinaryOp::MUL || exprNode.binaryOp == BinaryOp::DIV)) {
                auto lhsIt = variables.find(node.name);
                if (lhsIt != variables.end() && lhsIt->second.isXMMRegister) {
                    const AST* rhsAst = &ast;
                    NodeIndex rhsRoot = exprNode.right;
                    struct TempAliasSave {
                        std::string name;
                        bool hadVar = false;
                        VarLocation oldLoc;
                        bool hadStruct = false;
                        std::string oldStruct;
                        bool hadFloat = false;
                    };
                    std::vector<TempAliasSave> aliasSaves;
                    bool callResolved = true;
                    if (rightOperand.type == NodeType::CALL) {
                        callResolved = false;
                        if (rightOperand.left != INVALID_NODE) {
                            const ASTNode& callee = ast.get(rightOperand.left);
                            if (callee.type == NodeType::IDENTIFIER) {
                                std::string targetName = resolveUserFunctionName(callee.name);
                                if (targetName.empty()) targetName = callee.name;
                                auto fit = userFunctions.find(targetName);
                                if (fit != userFunctions.end() && fit->second.sourceAST != nullptr &&
                                    !fit->second.isAsync &&
                                    rightOperand.children.size() == fit->second.paramNames.size() &&
                                    fit->second.bodyIndex != INVALID_NODE) {
                                    const AST& fnAst = *fit->second.sourceAST;
                                    const ASTNode& body = fnAst.get(fit->second.bodyIndex);
                                    if (body.type == NodeType::BLOCK && body.children.size() == 1) {
                                        const ASTNode& retStmt = fnAst.get(body.children[0]);
                                        if (retStmt.type == NodeType::RETURN_STMT && retStmt.left != INVALID_NODE) {
                                            bool allArgsOk = true;
                                            for (size_t i = 0; i < rightOperand.children.size(); ++i) {
                                                const ASTNode& an = ast.get(rightOperand.children[i]);
                                                if (an.type != NodeType::IDENTIFIER ||
                                                    variables.count(an.name) == 0 ||
                                                    variables.at(an.name).isXMMRegister) {
                                                    allArgsOk = false;
                                                    break;
                                                }
                                            }
                                            if (allArgsOk) {
                                                for (size_t i = 0; i < fit->second.paramNames.size(); ++i) {
                                                    const std::string& pName = fit->second.paramNames[i];
                                                    TempAliasSave sv;
                                                    sv.name = pName;
                                                    auto ov = variables.find(pName);
                                                    sv.hadVar = ov != variables.end();
                                                    if (sv.hadVar) sv.oldLoc = ov->second;
                                                    auto os = knownStructVars.find(pName);
                                                    sv.hadStruct = os != knownStructVars.end();
                                                    if (sv.hadStruct) sv.oldStruct = os->second;
                                                    sv.hadFloat = knownFloatVars.count(pName) > 0;
                                                    aliasSaves.push_back(sv);
                                                }
                                                std::vector<std::pair<VarLocation, std::pair<std::string, bool>>> resolvedArgs;
                                                resolvedArgs.reserve(fit->second.paramNames.size());
                                                for (size_t i = 0; i < fit->second.paramNames.size(); ++i) {
                                                    const ASTNode& an = ast.get(rightOperand.children[i]);
                                                    std::string sName;
                                                    auto stIt = knownStructVars.find(an.name);
                                                    if (stIt != knownStructVars.end()) sName = stIt->second;
                                                    resolvedArgs.push_back({variables.at(an.name), {sName, knownFloatVars.count(an.name) > 0}});
                                                }
                                                for (size_t i = 0; i < fit->second.paramNames.size(); ++i) {
                                                    const std::string& pName = fit->second.paramNames[i];
                                                    variables[pName] = resolvedArgs[i].first;
                                                    if (!resolvedArgs[i].second.first.empty()) knownStructVars[pName] = resolvedArgs[i].second.first;
                                                    else knownStructVars.erase(pName);
                                                    if (resolvedArgs[i].second.second) knownFloatVars.insert(pName);
                                                    else knownFloatVars.erase(pName);
                                                }
                                                rhsAst = &fnAst;
                                                rhsRoot = retStmt.left;
                                                callResolved = true;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if (callResolved) {
                        auto lookupField = [&](NodeIndex eidx, VarLocation& outLoc, int32_t& outOff) -> bool {
                            if (eidx == INVALID_NODE) return false;
                            const ASTNode& en = rhsAst->get(eidx);
                            if (en.type != NodeType::MEMBER_ACCESS || en.left == INVALID_NODE) return false;
                            const ASTNode& obj = rhsAst->get(en.left);
                            if (obj.type != NodeType::IDENTIFIER) return false;
                            auto vit = variables.find(obj.name);
                            if (vit == variables.end() || vit->second.isXMMRegister) return false;
                            auto stIt = knownStructVars.find(obj.name);
                            if (stIt == knownStructVars.end()) return false;
                            auto defIt = structs.find(stIt->second);
                            if (defIt == structs.end()) return false;
                            for (size_t i = 0; i < defIt->second.fieldNames.size(); ++i) {
                                if (defIt->second.fieldNames[i] == en.name) {
                                    if (i < defIt->second.fieldTypes.size() &&
                                        !defIt->second.fieldTypes[i].nullable &&
                                        defIt->second.fieldTypes[i].kind == TypeKind::FLOAT) {
                                        outLoc = vit->second;
                                        outOff = static_cast<int32_t>(i * 16);
                                        return true;
                                    }
                                    return false;
                                }
                            }
                            return false;
                        };
                        std::function<int(NodeIndex, int)> floatDepth = [&](NodeIndex eidx, int d) -> int {
                            if (eidx == INVALID_NODE || d > 6) return -1;
                            const ASTNode& en = rhsAst->get(eidx);
                            if (en.type == NodeType::LITERAL_FLOAT) return 1;
                            if (en.type == NodeType::IDENTIFIER && knownFloatVars.count(en.name) > 0 &&
                                variables.count(en.name) > 0) return 1;
                            VarLocation dl; int32_t dof = 0;
                            if (lookupField(eidx, dl, dof)) return 1;
                            if (en.type == NodeType::BINARY_OP &&
                                (en.binaryOp == BinaryOp::ADD || en.binaryOp == BinaryOp::SUB ||
                                 en.binaryOp == BinaryOp::MUL || en.binaryOp == BinaryOp::DIV)) {
                                int ld = floatDepth(en.left, d + 1);
                                if (ld < 0) return -1;
                                if (lookupField(en.right, dl, dof)) return ld;
                                int rd = floatDepth(en.right, d + 1);
                                if (rd < 0) return -1;
                                return std::max(ld, rd + 1);
                            }
                            return -1;
                        };
                        int needXmms = floatDepth(rhsRoot, 0);
                        int baseXmm = -1;
                        if (needXmms >= 1 && needXmms <= 4) {
                            for (int k = 0; k + needXmms <= 16; ++k) {
                                bool ok = true;
                                for (int j = 0; j < needXmms; ++j) {
                                    if (xmmInUse[k + j]) { ok = false; break; }
                                }
                                if (ok) { baseXmm = k; break; }
                            }
                        }
                        if (baseXmm >= 0) {
                            CodeBuffer& buf = codegen.getCode();
                            X64Reg scratchGp = allocateReg();
                            auto emitSseMem = [&](uint8_t op, uint8_t xmm, X64Reg base, int32_t disp) {
                                buf.emit8(0xF2);
                                uint8_t rex = 0x40;
                                if (xmm >= 8) rex |= 0x04;
                                if (static_cast<uint8_t>(base) >= 8) rex |= 0x01;
                                if (rex != 0x40) buf.emit8(rex);
                                buf.emit8(0x0F); buf.emit8(op);
                                buf.emit8(static_cast<uint8_t>(0x80 | ((xmm & 7) << 3) | (static_cast<uint8_t>(base) & 7)));
                                if ((static_cast<uint8_t>(base) & 7) == 4) buf.emit8(0x24);
                                buf.emit32(static_cast<uint32_t>(disp));
                            };
                            auto emitSseReg = [&](uint8_t op, uint8_t dst, uint8_t src) {
                                buf.emit8(0xF2);
                                uint8_t rex = 0x40;
                                if (dst >= 8) rex |= 0x04;
                                if (src >= 8) rex |= 0x01;
                                if (rex != 0x40) buf.emit8(rex);
                                buf.emit8(0x0F); buf.emit8(op);
                                buf.emit8(static_cast<uint8_t>(0xC0 | ((dst & 7) << 3) | (src & 7)));
                            };
                            auto emitMovqToXmm = [&](uint8_t xmm, X64Reg gp) {
                                buf.emit8(0x66);
                                uint8_t rex = 0x48;
                                if (xmm >= 8) rex |= 0x04;
                                if (static_cast<uint8_t>(gp) >= 8) rex |= 0x01;
                                buf.emit8(rex);
                                buf.emit8(0x0F); buf.emit8(0x6E);
                                buf.emit8(static_cast<uint8_t>(0xC0 | ((xmm & 7) << 3) | (static_cast<uint8_t>(gp) & 7)));
                            };
                            auto sseOpFor = [](BinaryOp op) -> uint8_t {
                                switch (op) {
                                    case BinaryOp::ADD: return 0x58;
                                    case BinaryOp::SUB: return 0x5C;
                                    case BinaryOp::MUL: return 0x59;
                                    case BinaryOp::DIV: return 0x5E;
                                    default: return 0x58;
                                }
                            };
                            auto loadObj = [&](const VarLocation& loc) -> X64Reg {
                                if (loc.isRegister) return loc.reg;
                                emitLoadDisp32(buf, scratchGp, X64Reg::RBP, loc.stackOffset);
                                return scratchGp;
                            };
                            std::function<void(NodeIndex, uint8_t)> emitTree = [&](NodeIndex eidx, uint8_t dstXmm) {
                                const ASTNode& en = rhsAst->get(eidx);
                                if (en.type == NodeType::LITERAL_FLOAT) {
                                    double dv = std::get<double>(en.literal.data);
                                    uint64_t bits = 0;
                                    std::memcpy(&bits, &dv, sizeof(bits));
                                    emitMovImm64(buf, scratchGp, bits);
                                    emitMovqToXmm(dstXmm, scratchGp);
                                    return;
                                }
                                if (en.type == NodeType::IDENTIFIER) {
                                    const VarLocation& loc = variables.at(en.name);
                                    if (loc.isXMMRegister) {
                                        uint8_t srcXmm = static_cast<uint8_t>(loc.reg) - static_cast<uint8_t>(X64Reg::XMM0);
                                        if (srcXmm != dstXmm) emitSseReg(0x10, dstXmm, srcXmm);
                                    } else if (loc.isRegister) {
                                        emitMovqToXmm(dstXmm, loc.reg);
                                    } else {
                                        emitSseMem(0x10, dstXmm, X64Reg::RBP, loc.stackOffset);
                                    }
                                    return;
                                }
                                VarLocation fl; int32_t fo = 0;
                                if (lookupField(eidx, fl, fo)) {
                                    emitSseMem(0x10, dstXmm, loadObj(fl), fo);
                                    return;
                                }
                                emitTree(en.left, dstXmm);
                                uint8_t op = sseOpFor(en.binaryOp);
                                if (lookupField(en.right, fl, fo)) {
                                    emitSseMem(op, dstXmm, loadObj(fl), fo);
                                    return;
                                }
                                emitTree(en.right, static_cast<uint8_t>(dstXmm + 1));
                                emitSseReg(op, dstXmm, static_cast<uint8_t>(dstXmm + 1));
                            };
                            emitTree(rhsRoot, static_cast<uint8_t>(baseXmm));
                            uint8_t dstAccXmm = static_cast<uint8_t>(lhsIt->second.reg) - static_cast<uint8_t>(X64Reg::XMM0);
                            emitSseReg(sseOpFor(exprNode.binaryOp), dstAccXmm, static_cast<uint8_t>(baseXmm));
                            freeReg(scratchGp);
                            peepholeOptimized = true;
                        }
                    }
                    for (auto it = aliasSaves.rbegin(); it != aliasSaves.rend(); ++it) {
                        if (it->hadVar) variables[it->name] = it->oldLoc;
                        else variables.erase(it->name);
                        if (it->hadStruct) knownStructVars[it->name] = it->oldStruct;
                        else knownStructVars.erase(it->name);
                        if (it->hadFloat) knownFloatVars.insert(it->name);
                        else knownFloatVars.erase(it->name);
                    }
                }
            }
        }
    }
    
    if (peepholeOptimized) {
        knownArrayVars.erase(node.name);
        knownIntArrayVars.erase(node.name);
        knownPackedIntArrayVars.erase(node.name);
        knownInt64ArrayVars.erase(node.name);
        knownMapVars.erase(node.name);
        if (isStaticNonNegative(ast, node.left)) knownNonNegVars.insert(node.name);
        else knownNonNegVars.erase(node.name);
        if (isStaticPositive(ast, node.left)) knownPositiveVars.insert(node.name);
        else knownPositiveVars.erase(node.name);
        return;
    }

    auto inlineArrIt = inlineArrays.find(node.name);
    if (!disableOptimizations && inlineArrIt != inlineArrays.end() &&
        node.left != INVALID_NODE && ast.get(node.left).type == NodeType::ARRAY_LITERAL) {
        ensureInlineArraySlots(node.name);
        InlineArrayInfo& info = inlineArrays[node.name];
        const ASTNode& literal = ast.get(node.left);
        size_t elemCount = std::min(literal.children.size(), info.slots.size());
        for (size_t i = 0; i < elemCount; ++i) {
            JITValue elem = compileExpr(ast, literal.children[i]);
            emitStoreDisp32(buf, X64Reg::RBP, info.slots[i].first, elem.valueReg);
            if (!info.allInt) {
                if (elem.typeReg != X64Reg::RSP) {
                    emitStoreDisp32(buf, X64Reg::RBP, info.slots[i].second, elem.typeReg);
                } else {
                    emitStoreDisp32(buf, X64Reg::RBP, info.slots[i].second, elem.valueReg);
                }
            }
            freeReg(elem.valueReg);
            if (elem.typeReg != X64Reg::RSP && elem.typeReg != elem.valueReg) freeReg(elem.typeReg);
        }
        if (elemCount < info.slots.size()) {
            emitXorReg(buf, X64Reg::RAX);
            for (size_t i = elemCount; i < info.slots.size(); ++i) {
                emitStoreDisp32(buf, X64Reg::RBP, info.slots[i].first, X64Reg::RAX);
                if (!info.allInt) {
                    emitStoreDisp32(buf, X64Reg::RBP, info.slots[i].second, X64Reg::RAX);
                }
            }
        }
        knownArrayVars.erase(node.name);
        knownIntArrayVars.erase(node.name);
        knownInt64ArrayVars.erase(node.name);
        knownMapVars.erase(node.name);
        knownIntVars.erase(node.name);
        knownNonNegVars.erase(node.name);
        knownPositiveVars.erase(node.name);
        knownPackedIntArrayVars.erase(node.name);
        knownFloatVars.erase(node.name);
        knownStringVars.erase(node.name);
        return;
    }

    // Standard compilation path
    // Compile the value (returns pair: valueReg, typeReg)
    JITValue val = compileExpr(ast, node.left);

    // G017: Box non-struct owned pointer bindings (*T) and reassignments into GC-bypassing 16-byte freelist cells.
    const bool isPtrBoxDecl =
        (node.hasTypeAnnotations && node.declaredType.kind == TypeKind::PTR &&
         node.declaredType.args.size() == 1 && node.declaredType.args[0].kind != TypeKind::STRUCT) ||
        (!node.hasTypeAnnotations && jitOwnedPtrVars.count(node.name) > 0);
    if (isPtrBoxDecl && node.left != INVALID_NODE) {
        const ASTNode& rhsNode = ast.get(node.left);
        bool rhsIsPtrCall = false;
        if (rhsNode.type == NodeType::CALL && rhsNode.left != INVALID_NODE) {
            const ASTNode& callee = ast.get(rhsNode.left);
            auto hasPtrReturn = [](const AST& searchAst, const std::string& fnName) -> bool {
                const ASTNode& rootNode = searchAst.get(searchAst.root());
                for (NodeIndex child : rootNode.children) {
                    const ASTNode& decl = searchAst.get(child);
                    if ((decl.type == NodeType::FUNC_DECL || decl.type == NodeType::ASYNC_FUNC_DECL) &&
                        decl.name == fnName && decl.declaredType.kind == TypeKind::PTR) {
                        return true;
                    }
                }
                return false;
            };
            if (callee.type == NodeType::IDENTIFIER) {
                rhsIsPtrCall = hasPtrReturn(ast, callee.name);
            } else if (callee.type == NodeType::MEMBER_ACCESS) {
                for (const auto& [impPath, impAst] : importedASTs) {
                    (void)impPath;
                    if (hasPtrReturn(impAst, callee.name)) {
                        rhsIsPtrCall = true;
                        break;
                    }
                }
            }
        }
        bool rhsIsPtr = (rhsNode.type == NodeType::IDENTIFIER && jitOwnedPtrVars.count(rhsNode.name) > 0) ||
                        (rhsNode.type == NodeType::UNARY_OP && rhsNode.unaryOp == UnaryOp::ADDR_OF) ||
                        rhsIsPtrCall;
        if (rhsIsPtrCall) {
            jitOwnedPtrVars.insert(node.name);
        }
        if (!rhsIsPtr) {
            const bool typeIsImplicitInt = (val.typeReg == X64Reg::RSP);
            int32_t savedValSlot = allocateStackSlot();
            int32_t savedTypeSlot = allocateStackSlot();
            emitStoreDisp32(buf, X64Reg::RBP, savedValSlot, val.valueReg);
            if (!typeIsImplicitInt) {
                emitStoreDisp32(buf, X64Reg::RBP, savedTypeSlot, val.typeReg);
            } else {
                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                buf.emit32(static_cast<uint32_t>(savedTypeSlot));
                buf.emit32(0);
            }
            freeReg(val.valueReg);
            if (!typeIsImplicitInt && val.typeReg != val.valueReg) freeReg(val.typeReg);
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_ptr_alloc));
            buf.emit8(0xFF); buf.emit8(0xD0);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
            X64Reg cellReg = allocateReg();
            X64Reg tmpReg = allocateReg();
            uint8_t cc = static_cast<uint8_t>(cellReg);
            uint8_t tc = static_cast<uint8_t>(tmpReg);
            buf.emit8(0x48 | (cc >= 8 ? 0x01 : 0)); buf.emit8(0x89); buf.emit8(static_cast<uint8_t>(0xC0 | (cc & 7)));
            emitLoadDisp32(buf, tmpReg, X64Reg::RBP, savedValSlot);
            // mov [cellReg], tmpReg
            buf.emit8(0x48 | (tc >= 8 ? 0x04 : 0) | (cc >= 8 ? 0x01 : 0));
            buf.emit8(0x89);
            if ((cc & 7) == 5) { buf.emit8(static_cast<uint8_t>(0x40 | ((tc & 7) << 3) | 5)); buf.emit8(0); }
            else if ((cc & 7) == 4) { buf.emit8(static_cast<uint8_t>(((tc & 7) << 3) | 4)); buf.emit8(0x24); }
            else { buf.emit8(static_cast<uint8_t>(((tc & 7) << 3) | (cc & 7))); }
            emitLoadDisp32(buf, tmpReg, X64Reg::RBP, savedTypeSlot);
            // mov [cellReg + 8], tmpReg
            buf.emit8(0x48 | (tc >= 8 ? 0x04 : 0) | (cc >= 8 ? 0x01 : 0));
            buf.emit8(0x89);
            if ((cc & 7) == 4) { buf.emit8(static_cast<uint8_t>(0x44 | ((tc & 7) << 3))); buf.emit8(0x24); buf.emit8(8); }
            else { buf.emit8(static_cast<uint8_t>(0x40 | ((tc & 7) << 3) | (cc & 7))); buf.emit8(8); }
            emitXorReg(buf, tmpReg);
            val.valueReg = cellReg;
            val.typeReg = tmpReg;
            jitOwnedPtrVars.insert(node.name);
        }
    }

    // G005/G006 Phase 3: checked runtime boundary on typed bindings receiving dynamic/any values.
    if (node.hasTypeAnnotations && node.declaredType.isSpecified() &&
        node.declaredType.kind != TypeKind::ANY && node.declaredType.kind != TypeKind::UNKNOWN &&
        !node.declaredType.nullable && node.declaredType.kind != TypeKind::VOID &&
        node.declaredType.kind != TypeKind::RESULT && node.declaredType.kind != TypeKind::TUPLE &&
        node.declaredType.kind != TypeKind::ENUM && node.declaredType.kind != TypeKind::PTR &&
        node.declaredType.kind != TypeKind::REF) {
        bool isBoolProducer = false;
        if (node.declaredType.kind == TypeKind::BOOL && node.left != INVALID_NODE) {
            const ASTNode& rhs = ast.get(node.left);
            isBoolProducer =
                rhs.type == NodeType::LITERAL_BOOL ||
                (rhs.type == NodeType::UNARY_OP && rhs.unaryOp == UnaryOp::NOT) ||
                (rhs.type == NodeType::BINARY_OP &&
                 (rhs.binaryOp == BinaryOp::EQ || rhs.binaryOp == BinaryOp::NEQ ||
                  rhs.binaryOp == BinaryOp::LT || rhs.binaryOp == BinaryOp::LTE ||
                  rhs.binaryOp == BinaryOp::GT || rhs.binaryOp == BinaryOp::GTE ||
                  rhs.binaryOp == BinaryOp::AND || rhs.binaryOp == BinaryOp::OR));
        }
        bool provenSafe =
            (node.declaredType.isIntegerKind() && isStaticInt(ast, node.left)) ||
            (node.declaredType.isFloatKind() &&
             (isStaticFloat(ast, node.left) || isStaticInt(ast, node.left))) ||
            isBoolProducer ||
            (node.declaredType.kind == TypeKind::STRUCT && node.left != INVALID_NODE &&
             ast.get(node.left).type == NodeType::CALL &&
             ast.get(node.left).left != INVALID_NODE &&
             ast.get(ast.get(node.left).left).type == NodeType::IDENTIFIER &&
             ast.get(ast.get(node.left).left).name == node.declaredType.name);
        if (!provenSafe && val.typeReg != X64Reg::RSP) {
            int32_t savedValSlot = allocateStackSlot();
            int32_t savedTypeSlot = allocateStackSlot();
            int32_t kindSlot = allocateStackSlot();
            emitStoreDisp32(buf, X64Reg::RBP, savedValSlot, val.valueReg);
            emitStoreDisp32(buf, X64Reg::RBP, savedTypeSlot, val.typeReg);
            freeReg(val.valueReg);
            if (val.typeReg != val.valueReg) freeReg(val.typeReg);
            emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(node.declaredType.kind));
            emitStoreDisp32(buf, X64Reg::RBP, kindSlot, X64Reg::RAX);
            JITValue ignored = emitNativeCall(reinterpret_cast<uint64_t>(jit_check_typed_boundary),
                                              {kindSlot, savedTypeSlot}, 0, false);
            freeReg(ignored.valueReg);
            if (ignored.typeReg != X64Reg::RSP && ignored.typeReg != ignored.valueReg) {
                freeReg(ignored.typeReg);
            }
            val.valueReg = allocateReg();
            val.typeReg = allocateReg();
            emitLoadDisp32(buf, val.valueReg, X64Reg::RBP, savedValSlot);
            emitLoadDisp32(buf, val.typeReg, X64Reg::RBP, savedTypeSlot);
        }
    }

    // Lexical shadowing rule: inside a standalone function, the first assignment
    // creates a local slot unless the same name was already read as a visible
    // top-level global in this function (for example counter = counter + 1).
    bool isGlobalAssign = false;
    auto it = variables.find(node.name);
    if (it == variables.end()) {
        if (isVisibleGlobal(node.name) && visibleGlobalReads.count(node.name) > 0) {
            isGlobalAssign = true;
        } else {
            VarLocation loc;
            loc.stackOffset = allocateStackSlot();
            loc.isRegister = false;
            variables[node.name] = loc;
            it = variables.find(node.name);
        }
    }

    // Track variable type for compile-time optimization (skip globals inside standalone functions)
    bool wasKnownInt = knownIntVars.count(node.name) > 0;
    bool wasKnownFloat = knownFloatVars.count(node.name) > 0;
    bool rhsStaticInt = isStaticInt(ast, node.left);
    bool rhsStaticFloat = isStaticFloat(ast, node.left);
    // G005/G006 Phase 4: propagate proven static/boundary-checked types into JIT fast-path sets.
    if (node.hasTypeAnnotations && node.declaredType.isSpecified() && !node.declaredType.nullable) {
        if (node.declaredType.isIntegerKind()) {
            rhsStaticInt = true;
            rhsStaticFloat = false;
        }
    }
    bool skipTypeStore = !isGlobalAssign && ((rhsStaticInt && wasKnownInt) || (rhsStaticFloat && wasKnownFloat));
    if (!isGlobalAssign) {
        if (rhsStaticInt) {
            knownIntVars.insert(node.name);
            knownFloatVars.erase(node.name);
        } else if (rhsStaticFloat) {
            knownFloatVars.insert(node.name);
            knownIntVars.erase(node.name);
        } else {
            knownIntVars.erase(node.name);
            knownFloatVars.erase(node.name);
        }
        const ASTNode& rhsNodeForArray = ast.get(node.left);
        if (rhsNodeForArray.type == NodeType::ARRAY_LITERAL ||
            (node.hasTypeAnnotations && node.declaredType.kind == TypeKind::ARRAY) ||
            (rhsNodeForArray.type == NodeType::IDENTIFIER &&
             knownArrayVars.count(rhsNodeForArray.name) > 0)) {
            knownArrayVars.insert(node.name);
        } else {
            knownArrayVars.erase(node.name);
        }
        bool rhsIntArray = false;
        if (node.hasTypeAnnotations && node.declaredType.kind == TypeKind::ARRAY &&
            node.declaredType.args.size() == 1 && node.declaredType.args[0].kind == TypeKind::INT &&
            rhsNodeForArray.type == NodeType::ARRAY_LITERAL) {
            rhsIntArray = true;
        } else if (rhsNodeForArray.type == NodeType::ARRAY_LITERAL) {
            rhsIntArray = true;
            for (NodeIndex ch : rhsNodeForArray.children) {
                if (!isStaticInt(ast, ch)) { rhsIntArray = false; break; }
            }
        } else if (rhsNodeForArray.type == NodeType::IDENTIFIER &&
                   knownIntArrayVars.count(rhsNodeForArray.name) > 0) {
            rhsIntArray = true;
        } else if (rhsNodeForArray.type == NodeType::CALL && rhsNodeForArray.left != INVALID_NODE) {
            const ASTNode& calleeNode = ast.get(rhsNodeForArray.left);
            if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.left != INVALID_NODE &&
                (calleeNode.name == "sort" || calleeNode.name == "Sort" ||
                 calleeNode.name == "mulAdd" || calleeNode.name == "MulAdd" ||
                 calleeNode.name == "addScalar" || calleeNode.name == "AddScalar")) {
                const ASTNode& recvNode = ast.get(calleeNode.left);
                if (recvNode.type == NodeType::IDENTIFIER && knownIntArrayVars.count(recvNode.name) > 0) {
                    rhsIntArray = true;
                }
            }
        }
        if (rhsIntArray) knownIntArrayVars.insert(node.name);
        else knownIntArrayVars.erase(node.name);
        bool rhsInt64Array = false;
        if (rhsIntArray) {
            if (rhsNodeForArray.type == NodeType::ARRAY_LITERAL) {
                rhsInt64Array = !rhsNodeForArray.children.empty();
            } else if (rhsNodeForArray.type == NodeType::IDENTIFIER) {
                rhsInt64Array = knownInt64ArrayVars.count(rhsNodeForArray.name) > 0;
            } else if (rhsNodeForArray.type == NodeType::CALL && rhsNodeForArray.left != INVALID_NODE) {
                const ASTNode& calleeNode = ast.get(rhsNodeForArray.left);
                if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.left != INVALID_NODE &&
                    (calleeNode.name == "sort" || calleeNode.name == "Sort")) {
                    const ASTNode& recvNode = ast.get(calleeNode.left);
                    rhsInt64Array = recvNode.type == NodeType::IDENTIFIER &&
                        knownInt64ArrayVars.count(recvNode.name) > 0;
                }
            }
        }
        if (rhsInt64Array) knownInt64ArrayVars.insert(node.name);
        else knownInt64ArrayVars.erase(node.name);
        bool rhsPacked = false;
        if (rhsNodeForArray.type == NodeType::ARRAY_LITERAL) {
            rhsPacked = rhsNodeForArray.children.empty();
        } else if (rhsNodeForArray.type == NodeType::IDENTIFIER) {
            rhsPacked = knownPackedIntArrayVars.count(rhsNodeForArray.name) > 0;
        } else if (rhsNodeForArray.type == NodeType::CALL && rhsNodeForArray.left != INVALID_NODE) {
            const ASTNode& calleeNode = ast.get(rhsNodeForArray.left);
            if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.left != INVALID_NODE &&
                (calleeNode.name == "sort" || calleeNode.name == "Sort")) {
                const ASTNode& recvNode = ast.get(calleeNode.left);
                rhsPacked = recvNode.type == NodeType::IDENTIFIER &&
                    knownPackedIntArrayVars.count(recvNode.name) > 0;
            }
        }
        if (rhsPacked && rhsIntArray) knownPackedIntArrayVars.insert(node.name);
        else knownPackedIntArrayVars.erase(node.name);
        if (isStaticNonNegative(ast, node.left)) knownNonNegVars.insert(node.name);
        else knownNonNegVars.erase(node.name);
        if (isStaticPositive(ast, node.left)) knownPositiveVars.insert(node.name);
        else knownPositiveVars.erase(node.name);
        bool rhsMap = false;
        if (rhsNodeForArray.type == NodeType::MAP_LITERAL) rhsMap = true;
        else if (rhsNodeForArray.type == NodeType::IDENTIFIER &&
                 knownMapVars.count(rhsNodeForArray.name) > 0) rhsMap = true;
        else if (rhsNodeForArray.type == NodeType::CALL && rhsNodeForArray.left != INVALID_NODE) {
            const ASTNode& calleeNode = ast.get(rhsNodeForArray.left);
            if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.left != INVALID_NODE &&
                (calleeNode.name == "reserve" || calleeNode.name == "Reserve")) {
                const ASTNode& recvNode = ast.get(calleeNode.left);
                rhsMap = recvNode.type == NodeType::IDENTIFIER && knownMapVars.count(recvNode.name) > 0;
            }
        }
        if (rhsMap) knownMapVars.insert(node.name);
        else knownMapVars.erase(node.name);
        std::string rhsStructName;
        if (rhsNodeForArray.type == NodeType::STRUCT_INIT && structs.count(rhsNodeForArray.name)) {
            rhsStructName = rhsNodeForArray.name;
        } else if (rhsNodeForArray.type == NodeType::CALL && rhsNodeForArray.left != INVALID_NODE) {
            const ASTNode& calleeNode = ast.get(rhsNodeForArray.left);
            if (calleeNode.type == NodeType::IDENTIFIER && structs.count(calleeNode.name)) {
                rhsStructName = calleeNode.name;
            }
        } else if (rhsNodeForArray.type == NodeType::IDENTIFIER) {
            auto stIt = knownStructVars.find(rhsNodeForArray.name);
            if (stIt != knownStructVars.end()) rhsStructName = stIt->second;
        } else if (node.hasTypeAnnotations && node.declaredType.kind == TypeKind::STRUCT &&
                   !node.declaredType.nullable && structs.count(node.declaredType.name)) {
            rhsStructName = node.declaredType.name;
        }
        if (!rhsStructName.empty()) knownStructVars[node.name] = rhsStructName;
        else knownStructVars.erase(node.name);
    }

    if (isGlobalAssign) {
        emitStoreGlobalVar(node.name, val.valueReg, val.typeReg);
        freeReg(val.valueReg);
        if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
        size_t endTarget = buf.getOffset();
        for (size_t patchOffset : jumpsToEndOfAssignment) {
            int32_t jmpDist = static_cast<int32_t>(endTarget - (patchOffset + 4));
            buf.patch32(patchOffset, static_cast<uint32_t>(jmpDist));
        }
        return;
    }

    if (it->second.isXMMRegister) {
        // Store into XMM-pinned register: movq xmmN, val.valueReg
        X64Reg targetXMM = it->second.reg;
        uint8_t xmmIdx = static_cast<uint8_t>(targetXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
        buf.emit8(0x66);
        buf.emit8(0x48 | (valHigh ? 0x01 : 0));
        buf.emit8(0x0F); buf.emit8(0x6E);
        buf.emit8(0xC0 | (xmmIdx << 3) | (static_cast<uint8_t>(val.valueReg) & 0x7));
    } else if (it->second.isRegister) {
        // Store into the assigned register
        bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
        bool dstHigh = static_cast<uint8_t>(it->second.reg) >= 8;
        buf.emit8(0x48 | (dstHigh ? 0x01 : 0) | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3) | 
                  (static_cast<uint8_t>(it->second.reg) & 0x7));
        
        // Sync dynamic type to stack to properly preserve Strings/Objects
        if (!skipTypeStore) {
            int32_t offset = it->second.stackOffset;
            bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(offset + 8));
        }
    } else {
        int32_t offset = it->second.stackOffset;
        
        // Store Value at [rbp + offset]
        bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
        buf.emit8(0x48 | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(offset));
        
        // Ensure typeReg is valid before saving it
        if (!skipTypeStore && val.typeReg != X64Reg::RSP) { // Simple sanity check, ignore if invalid
            // Store Type Tag at [rbp + offset + 8]
            bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(offset + 8));
        }
    }
    
    if (isReplMode && !inFunctionCall && !compilingStandaloneFn) {
        if (!replVariables.count(node.name)) {
            replVariables[node.name] = std::make_shared<REPLVariable>();
        }
    }

    freeReg(val.valueReg);
