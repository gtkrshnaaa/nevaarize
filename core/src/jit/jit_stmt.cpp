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
    bool rhsStaticInt = isStaticInt(ast, node.left);
    bool rhsStaticFloat = isStaticFloat(ast, node.left);
    bool skipTypeStore = !isGlobalAssign && rhsStaticInt && wasKnownInt;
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
            (rhsNodeForArray.type == NodeType::IDENTIFIER &&
             knownArrayVars.count(rhsNodeForArray.name) > 0)) {
            knownArrayVars.insert(node.name);
        } else {
            knownArrayVars.erase(node.name);
        }
        bool rhsIntArray = false;
        if (rhsNodeForArray.type == NodeType::ARRAY_LITERAL) {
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
    if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
    
    size_t endTarget = buf.getOffset();
    for (size_t patchOffset : jumpsToEndOfAssignment) {
        int32_t jmpDist = static_cast<int32_t>(endTarget - (patchOffset + 4));
        buf.patch32(patchOffset, static_cast<uint32_t>(jmpDist));
    }
}

void JIT::compileBlock(const AST& ast, NodeIndex idx) {
    const ASTNode& block = ast.get(idx);
    
    for (NodeIndex stmtIdx : block.children) {
        compileStatement(ast, stmtIdx);
    }
}


void JIT::compileStatement(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE) return;
    
    const ASTNode& node = ast.get(idx);
    DiagnosticSpanGuard diagnosticSpan(*this, ast, node);
    const int32_t slotsBefore = nextStackSlot;
    
    switch (node.type) {
        case NodeType::VAR_ASSIGN:
            compileAssignment(ast, idx);
            break;
            
        case NodeType::TRY_STMT:
            compileTryCatch(ast, idx);
            break;
            
        case NodeType::THROW_STMT:
            compileThrow(ast, idx);
            break;
            
        case NodeType::INDEX_ASSIGN: {
            // map/array[idx] = value
            CodeBuffer& buf = codegen.getCode();
            bool packedTrustedAssign = false;
            bool packedValueGuaranteedI32 = false;
            if (node.left != INVALID_NODE && node.extra != INVALID_NODE) {
                const ASTNode& arrRecv = ast.get(node.left);
                if (arrRecv.type == NodeType::IDENTIFIER &&
                    knownPackedIntArrayVars.count(arrRecv.name) > 0 &&
                    isStaticInt(ast, node.extra)) {
                    packedTrustedAssign = true;
                }
                if (node.extra != INVALID_NODE && ast.get(node.extra).type == NodeType::LITERAL_INT) {
                    int64_t v = std::get<int64_t>(ast.get(node.extra).literal.data);
                    packedValueGuaranteedI32 = v >= INT32_MIN && v <= INT32_MAX;
                }
                if (arrRecv.type == NodeType::IDENTIFIER &&
                    knownIntArrayVars.count(arrRecv.name) > 0 &&
                    !isStaticInt(ast, node.extra)) {
                    knownIntArrayVars.erase(arrRecv.name);
                    knownPackedIntArrayVars.erase(arrRecv.name);
                    knownInt64ArrayVars.erase(arrRecv.name);
                }
                if (arrRecv.type == NodeType::IDENTIFIER &&
                    knownPackedIntArrayVars.count(arrRecv.name) > 0) {
                    if (!packedValueGuaranteedI32) knownPackedIntArrayVars.erase(arrRecv.name);
                }
            }
            if (!disableOptimizations && node.left != INVALID_NODE &&
                node.right != INVALID_NODE && node.extra != INVALID_NODE &&
                isStaticInt(ast, node.right)) {
                const ASTNode& recvNode = ast.get(node.left);
                if (recvNode.type == NodeType::IDENTIFIER && variables.count(recvNode.name) &&
                    !variables[recvNode.name].isXMMRegister) {
                    VarLocation recvLoc = variables[recvNode.name];
                    bool trustedIntArrayAssign = knownIntArrayVars.count(recvNode.name) > 0 &&
                        isStaticInt(ast, node.extra);
                    bool trustedPackedArrayAssign = packedTrustedAssign &&
                        isStaticInt(ast, node.extra);
                    bool trustedInt64ArrayAssign = knownInt64ArrayVars.count(recvNode.name) > 0 &&
                        isStaticInt(ast, node.extra);
                    bool trustedMapAssign = knownMapVars.count(recvNode.name) > 0 &&
                        isStaticInt(ast, node.right) && isStaticInt(ast, node.extra);
                    JITValue valVal = compileExpr(ast, node.extra);
                    X64Reg valReg = valVal.valueReg;
                    X64Reg valTypeReg = valVal.typeReg;
                    JITValue idxVal = compileExpr(ast, node.right);
                    X64Reg idxReg = idxVal.valueReg;
                    if (idxVal.typeReg != X64Reg::RSP) freeReg(idxVal.typeReg);
                    X64Reg baseReg = allocateReg();
                    X64Reg tmpReg = allocateReg();
                    X64Reg mapSlot = allocateReg();
                    X64Reg mapMask = allocateReg();
                    X64Reg mapCount = allocateReg();
                    if (recvLoc.isRegister) emitMovRegReg(baseReg, recvLoc.reg);
                    else emitLoadDisp32(buf, baseReg, X64Reg::RBP, recvLoc.stackOffset);
                    std::vector<size_t> slowJumps;
                    std::vector<size_t> slowDirectJumps;
                    auto jccSlow = [&](uint8_t opcode) {
                        buf.emit8(0x0F); buf.emit8(opcode);
                        slowJumps.push_back(buf.getOffset());
                        buf.emit32(0);
                    };
                    size_t notArrayJump = 0;
                    size_t mapDirectJump = 0;
                    if (trustedMapAssign) {
                        buf.emit8(0xE9);
                        mapDirectJump = buf.getOffset(); buf.emit32(0);
                    } else if (!trustedIntArrayAssign) {
                        emitLoadDisp32(buf, tmpReg, X64Reg::RBP, recvLoc.stackOffset + 8);
                        emitCmpRegImm32Raw(buf, tmpReg, 5);
                        buf.emit8(0x0F); buf.emit8(0x85);
                        notArrayJump = buf.getOffset(); buf.emit32(0);
                        emitTestReg64Raw(buf, baseReg);
                        jccSlow(0x84);
                        emitTestReg64Raw(buf, idxReg);
                        jccSlow(0x88);
                        emitCmpRegImm32Raw(buf, valTypeReg, 0);
                        jccSlow(0x85);
                        emitLoadDisp8_32Raw(buf, tmpReg, baseReg, -24);
                        emitCmpRegImm32Raw(buf, tmpReg, static_cast<int32_t>(0x41525259u));
                        jccSlow(0x85);
                    } else {
                        if (!trustedPackedArrayAssign) {
                            emitTestReg64Raw(buf, baseReg);
                            jccSlow(0x84);
                            emitTestReg64Raw(buf, idxReg);
                            jccSlow(0x88);
                        }
                    }
                    if (trustedPackedArrayAssign || trustedInt64ArrayAssign) {
                        if (trustedPackedArrayAssign && !packedValueGuaranteedI32) {
                            emitMovsxdReg32Raw(buf, tmpReg, valReg);
                            emitCmpRegReg64Raw(buf, tmpReg, valReg);
                            jccSlow(0x85);
                        }
                        emitLoadDisp32(buf, tmpReg, baseReg, -8);
                        emitCmpRegReg64Raw(buf, idxReg, tmpReg);
                        buf.emit8(0x0F); buf.emit8(0x82); // jb in-bounds-existing
                        size_t inExistingPatch = buf.getOffset(); buf.emit32(0);
                        emitLoadDisp32(buf, tmpReg, baseReg, -16);
                        emitCmpRegReg64Raw(buf, idxReg, tmpReg);
                        jccSlow(0x83); // jae slow (negative or beyond capacity)
                        if (trustedPackedArrayAssign) emitStoreIndexed32Raw(buf, baseReg, idxReg, valReg);
                        else emitStoreIndexed64Raw(buf, baseReg, idxReg, valReg);
                        emitMovRegReg(tmpReg, idxReg);
                        emitAddRegImm32Raw(buf, tmpReg, 1);
                        emitStoreDisp32Raw(buf, baseReg, -8, tmpReg);
                        buf.emit8(0xE9);
                        size_t sizeUpdatedJump = buf.getOffset(); buf.emit32(0);
                        size_t inExisting = buf.getOffset();
                        buf.patch32(inExistingPatch, static_cast<uint32_t>(inExisting - (inExistingPatch + 4)));
                        if (trustedPackedArrayAssign) emitStoreIndexed32Raw(buf, baseReg, idxReg, valReg);
                        else emitStoreIndexed64Raw(buf, baseReg, idxReg, valReg);
                        size_t packedDone = buf.getOffset();
                        buf.patch32(sizeUpdatedJump, static_cast<uint32_t>(packedDone - (sizeUpdatedJump + 4)));
                        buf.emit8(0xE9);
                        size_t fastDoneJump = buf.getOffset(); buf.emit32(0);
                        size_t mapPathStart = buf.getOffset();
                        if (notArrayJump != 0) {
                            buf.patch32(notArrayJump, static_cast<uint32_t>(mapPathStart - (notArrayJump + 4)));
                        }
                        if (mapDirectJump != 0) {
                            buf.patch32(mapDirectJump, static_cast<uint32_t>(mapPathStart - (mapDirectJump + 4)));
                        }
                        size_t slowStart = buf.getOffset();
                        for (size_t patch : slowJumps) {
                            buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                        }
                        for (size_t patch : slowDirectJumps) {
                            buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                        }
                        int32_t slotMark = nextStackSlot;
                        int32_t argContainer = allocateStackSlot();
                        int32_t argContainerType = allocateStackSlot();
                        int32_t argKey = allocateStackSlot();
                        int32_t argKeyType = allocateStackSlot();
                        int32_t argValue = allocateStackSlot();
                        int32_t argValueType = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, argContainer, baseReg);
                        emitLoadDisp32(buf, tmpReg, X64Reg::RBP, recvLoc.stackOffset + 8);
                        emitStoreDisp32(buf, X64Reg::RBP, argContainerType, tmpReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argKey, idxReg);
                        emitXorReg(buf, tmpReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argKeyType, tmpReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argValue, valReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argValueType, valTypeReg);
                        emitGCSafepoint();
                        JITValue callRes = emitNativeCall(
                            reinterpret_cast<uint64_t>(jit_index_assign_typed),
                            {argContainer, argContainerType, argKey, argKeyType, argValue, argValueType}, 0);
                        if (recvLoc.isRegister) emitMovRegReg(recvLoc.reg, callRes.valueReg);
                        else emitStoreDisp32(buf, X64Reg::RBP, recvLoc.stackOffset, callRes.valueReg);
                        freeReg(callRes.valueReg);
                        if (callRes.typeReg != X64Reg::RSP) freeReg(callRes.typeReg);
                        for (int32_t slot = slotMark + 16; slot <= nextStackSlot; slot += 16) {
                            emitStoreDisp32ImmZero(buf, -slot);
                        }
                        nextStackSlot = slotMark;
                        size_t doneTarget = buf.getOffset();
                        buf.patch32(fastDoneJump, static_cast<uint32_t>(doneTarget - (fastDoneJump + 4)));
                        freeReg(baseReg);
                        freeReg(tmpReg);
                        freeReg(mapSlot);
                        freeReg(mapMask);
                        freeReg(mapCount);
                        freeReg(idxReg);
                        freeReg(valReg);
                        if (valTypeReg != X64Reg::RSP) freeReg(valTypeReg);
                        break;
                    }
                    emitLoadDisp32(buf, tmpReg, baseReg, -8);
                    emitTestReg64Raw(buf, tmpReg);
                    jccSlow(0x88);
                    emitLoadDisp32(buf, tmpReg, baseReg, -16);
                    emitCmpRegReg64Raw(buf, idxReg, tmpReg);
                    jccSlow(0x8D);
                    {
                        emitLoadDisp8_32Raw(buf, tmpReg, baseReg, -20);
                        emitCmpRegImm32Raw(buf, tmpReg, 254);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t packedJump = buf.getOffset(); buf.emit32(0);
                        emitTestReg64Raw(buf, tmpReg);
                        jccSlow(0x85);
                        emitStoreIndexed64Raw(buf, baseReg, idxReg, valReg);
                        buf.emit8(0xE9);
                        size_t genericDoneJump = buf.getOffset(); buf.emit32(0);
                        size_t packedTarget = buf.getOffset();
                        buf.patch32(packedJump, static_cast<uint32_t>(packedTarget - (packedJump + 4)));
                        emitMovsxdReg32Raw(buf, tmpReg, valReg);
                        emitCmpRegReg64Raw(buf, tmpReg, valReg);
                        jccSlow(0x85);
                        emitStoreIndexed32Raw(buf, baseReg, idxReg, valReg);
                        size_t storeDone = buf.getOffset();
                        buf.patch32(genericDoneJump, static_cast<uint32_t>(storeDone - (genericDoneJump + 4)));
                    }
                    emitLoadDisp32(buf, tmpReg, baseReg, -8);
                    emitCmpRegReg64Raw(buf, idxReg, tmpReg);
                    buf.emit8(0x0F); buf.emit8(0x8C);
                    size_t skipUpdatePatch = buf.getOffset(); buf.emit32(0);
                    emitMovRegReg(tmpReg, idxReg);
                    emitAddRegImm32Raw(buf, tmpReg, 1);
                    emitStoreDisp32Raw(buf, baseReg, -8, tmpReg);
                    size_t updateDone = buf.getOffset();
                    buf.patch32(skipUpdatePatch, static_cast<uint32_t>(updateDone - (skipUpdatePatch + 4)));
                    buf.emit8(0xE9);
                    size_t fastDoneJump = buf.getOffset(); buf.emit32(0);

                    size_t mapPathStart = buf.getOffset();
                    if (notArrayJump != 0) {
                        buf.patch32(notArrayJump, static_cast<uint32_t>(mapPathStart - (notArrayJump + 4)));
                    }
                    if (mapDirectJump != 0) {
                        buf.patch32(mapDirectJump, static_cast<uint32_t>(mapPathStart - (mapDirectJump + 4)));
                    }
                    if (!trustedMapAssign) {
                        emitCmpRegImm32Raw(buf, tmpReg, 6);
                        jccSlow(0x85);
                        emitTestReg64Raw(buf, baseReg);
                        jccSlow(0x84);
                        emitCmpRegImm32Raw(buf, valTypeReg, 0);
                        jccSlow(0x85);
                    }
                    emitLoadDisp32(buf, tmpReg, baseReg, -8);
                    if (!trustedMapAssign) {
                        emitTestReg64Raw(buf, tmpReg);
                        jccSlow(0x88);
                    }
                    emitLoadDisp32(buf, mapMask, baseReg, -16);
                    if (!trustedMapAssign) {
                        emitCmpRegImm32Raw(buf, mapMask, 0);
                        jccSlow(0x8E);
                    }
                    emitMovRegReg(mapCount, tmpReg);
                    buf.emit8(0x48 | ((static_cast<uint8_t>(mapCount) >= 8) ? 0x01 : 0));
                    buf.emit8(0xC1);
                    buf.emit8(0xE0 | (static_cast<uint8_t>(mapCount) & 0x7)); buf.emit8(2); // shl mapCount,2
                    emitAddRegReg64Raw(buf, mapCount, tmpReg); // size * 5
                    emitMovRegReg(mapSlot, mapMask);
                    buf.emit8(0x48 | ((static_cast<uint8_t>(mapSlot) >= 8) ? 0x01 : 0));
                    buf.emit8(0xC1);
                    buf.emit8(0xE0 | (static_cast<uint8_t>(mapSlot) & 0x7)); buf.emit8(2); // capacity * 4
                    emitCmpRegReg64Raw(buf, mapCount, mapSlot);
                    jccSlow(0x8D);
                    emitAddRegImm32Raw(buf, mapMask, -1);
                    emitMovRegReg(mapCount, mapMask);
                    emitAddRegImm32Raw(buf, mapCount, 1);
                    emitMovRegReg(mapSlot, idxReg);
                    emitAndRegReg64Raw(buf, mapSlot, mapMask);
                    size_t mapProbeStart = buf.getOffset();
                    emitImulRegRegImm8Raw(buf, tmpReg, mapSlot, 24);
                    emitAddRegReg64Raw(buf, tmpReg, baseReg);
                    emitCmpMemImm32Raw(buf, tmpReg, 16, 0);
                    buf.emit8(0x0F); buf.emit8(0x84);
                    size_t mapInsertPatch = buf.getOffset(); buf.emit32(0);
                    emitCmpMemImm32Raw(buf, tmpReg, 16, 1);
                    jccSlow(0x85);
                    emitCmpMemReg64Raw(buf, tmpReg, 0, idxReg);
                    buf.emit8(0x0F); buf.emit8(0x84);
                    size_t mapUpdatePatch = buf.getOffset(); buf.emit32(0);
                    size_t mapNext = buf.getOffset();
                    emitAddRegImm32Raw(buf, mapSlot, 1);
                    emitAndRegReg64Raw(buf, mapSlot, mapMask);
                    emitAddRegImm32Raw(buf, mapCount, -1);
                    emitTestReg64Raw(buf, mapCount);
                    buf.emit8(0x0F); buf.emit8(0x85);
                    int32_t mapBack = static_cast<int32_t>(mapProbeStart - (buf.getOffset() + 4));
                    buf.emit32(static_cast<uint32_t>(mapBack));
                    buf.emit8(0xE9);
                    slowDirectJumps.push_back(buf.getOffset()); buf.emit32(0);
                    size_t mapInsert = buf.getOffset();
                    buf.patch32(mapInsertPatch, static_cast<uint32_t>(mapInsert - (mapInsertPatch + 4)));
                    emitStoreDisp32Raw(buf, tmpReg, 0, idxReg);
                    emitStoreDisp32Raw(buf, tmpReg, 8, valReg);
                    emitStoreMemImm32Raw(buf, tmpReg, 16, 1);
                    emitAddMemImm32Raw(buf, baseReg, -8, 1);
                    buf.emit8(0xE9);
                    size_t mapInsertDone = buf.getOffset(); buf.emit32(0);
                    size_t mapUpdate = buf.getOffset();
                    buf.patch32(mapUpdatePatch, static_cast<uint32_t>(mapUpdate - (mapUpdatePatch + 4)));
                    emitStoreDisp32Raw(buf, tmpReg, 8, valReg);
                    emitStoreMemImm8Raw(buf, tmpReg, 18, 0);
                    size_t mapUpdateDone = buf.getOffset();
                    buf.patch32(mapInsertDone, static_cast<uint32_t>(mapUpdateDone - (mapInsertDone + 4)));
                    buf.emit8(0xE9);
                    size_t mapDoneJump = buf.getOffset(); buf.emit32(0);

                    size_t slowStart = buf.getOffset();
                    for (size_t patch : slowJumps) {
                        buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                    }
                    for (size_t patch : slowDirectJumps) {
                        buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                    }
                    int32_t slotMark = nextStackSlot;
                    int32_t argContainer = allocateStackSlot();
                    int32_t argContainerType = allocateStackSlot();
                    int32_t argKey = allocateStackSlot();
                    int32_t argKeyType = allocateStackSlot();
                    int32_t argValue = allocateStackSlot();
                    int32_t argValueType = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argContainer, baseReg);
                    emitLoadDisp32(buf, tmpReg, X64Reg::RBP, recvLoc.stackOffset + 8);
                    emitStoreDisp32(buf, X64Reg::RBP, argContainerType, tmpReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKey, idxReg);
                    emitXorReg(buf, tmpReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKeyType, tmpReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argValue, valReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argValueType, valTypeReg);
                    emitGCSafepoint();
                    JITValue callRes = emitNativeCall(
                        reinterpret_cast<uint64_t>(jit_index_assign_typed),
                        {argContainer, argContainerType, argKey, argKeyType, argValue, argValueType}, 0);
                    if (recvLoc.isRegister) emitMovRegReg(recvLoc.reg, callRes.valueReg);
                    else emitStoreDisp32(buf, X64Reg::RBP, recvLoc.stackOffset, callRes.valueReg);
                    freeReg(callRes.valueReg);
                    if (callRes.typeReg != X64Reg::RSP) freeReg(callRes.typeReg);
                    for (int32_t slot = slotMark + 16; slot <= nextStackSlot; slot += 16) {
                        emitStoreDisp32ImmZero(buf, -slot);
                    }
                    nextStackSlot = slotMark;
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(fastDoneJump, static_cast<uint32_t>(doneTarget - (fastDoneJump + 4)));
                    buf.patch32(mapDoneJump, static_cast<uint32_t>(doneTarget - (mapDoneJump + 4)));
                    freeReg(baseReg);
                    freeReg(tmpReg);
                    freeReg(mapSlot);
                    freeReg(mapMask);
                    freeReg(mapCount);
                    freeReg(idxReg);
                    freeReg(valReg);
                    if (valTypeReg != X64Reg::RSP) freeReg(valTypeReg);
                    break;
                }
            }
            if (!disableOptimizations && node.left != INVALID_NODE &&
                node.right != INVALID_NODE && node.extra != INVALID_NODE &&
                ast.get(node.right).type == NodeType::IDENTIFIER &&
                isStaticInt(ast, node.extra)) {
                const ASTNode& recvNode = ast.get(node.left);
                if (recvNode.type == NodeType::IDENTIFIER && variables.count(recvNode.name) &&
                    !variables[recvNode.name].isXMMRegister &&
                    knownMapVars.count(recvNode.name) > 0) {
                    VarLocation recvLoc = variables[recvNode.name];
                    JITValue valVal = compileExpr(ast, node.extra);
                    X64Reg valReg = valVal.valueReg;
                    X64Reg valTypeReg = valVal.typeReg;
                    JITValue keyVal = compileExpr(ast, node.right);
                    X64Reg keyReg = keyVal.valueReg;
                    X64Reg keyTypeReg = keyVal.typeReg;
                    X64Reg baseReg = allocateReg();
                    X64Reg tmpReg = allocateReg();
                    std::vector<size_t> slowJumps;
                    auto setJcc = [&](uint8_t opcode) {
                        buf.emit8(0x0F); buf.emit8(opcode);
                        slowJumps.push_back(buf.getOffset()); buf.emit32(0);
                    };
                    if (recvLoc.isRegister) emitMovRegReg(baseReg, recvLoc.reg);
                    else emitLoadDisp32(buf, baseReg, X64Reg::RBP, recvLoc.stackOffset);
                    emitLoadDisp32(buf, tmpReg, X64Reg::RBP, recvLoc.stackOffset + 8);
                    emitCmpRegImm32Raw(buf, tmpReg, 6);
                    setJcc(0x85);
                    emitTestReg64Raw(buf, baseReg);
                    setJcc(0x84);
                    emitCmpRegImm32Raw(buf, keyTypeReg, 4);
                    setJcc(0x85);
                    emitTestReg64Raw(buf, keyReg);
                    setJcc(0x84);
                    emitCmpRegImm32Raw(buf, valTypeReg, 0);
                    setJcc(0x85);
                    auto emitPushGpr = [&](X64Reg r) {
                        bool hi = static_cast<uint8_t>(r) >= 8;
                        if (hi) buf.emit8(0x41);
                        buf.emit8(static_cast<uint8_t>(0x50 + (static_cast<uint8_t>(r) & 7)));
                    };
                    auto emitPopGpr = [&](X64Reg r) {
                        bool hi = static_cast<uint8_t>(r) >= 8;
                        if (hi) buf.emit8(0x41);
                        buf.emit8(static_cast<uint8_t>(0x58 + (static_cast<uint8_t>(r) & 7)));
                    };
                    emitPushGpr(valReg);
                    emitPushGpr(keyReg);
                    emitPushGpr(baseReg);
                    emitPopGpr(X64Reg::RDI);
                    emitPopGpr(X64Reg::RSI);
                    emitPopGpr(X64Reg::RDX);
                    buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_map_set_string_fast));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
                    if (recvLoc.isRegister) emitMovRegReg(recvLoc.reg, X64Reg::RAX);
                    else emitStoreDisp32(buf, X64Reg::RBP, recvLoc.stackOffset, X64Reg::RAX);
                    buf.emit8(0xE9);
                    size_t fastDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t slowStart = buf.getOffset();
                    for (size_t patch : slowJumps) {
                        buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                    }
                    int32_t slotMark = nextStackSlot;
                    int32_t argContainer = allocateStackSlot();
                    int32_t argContainerType = allocateStackSlot();
                    int32_t argKey = allocateStackSlot();
                    int32_t argKeyType = allocateStackSlot();
                    int32_t argValue = allocateStackSlot();
                    int32_t argValueType = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argContainer, baseReg);
                    emitLoadDisp32(buf, tmpReg, X64Reg::RBP, recvLoc.stackOffset + 8);
                    emitStoreDisp32(buf, X64Reg::RBP, argContainerType, tmpReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKey, keyReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKeyType, keyTypeReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argValue, valReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argValueType, valTypeReg);
                    emitGCSafepoint();
                    JITValue callRes = emitNativeCall(
                        reinterpret_cast<uint64_t>(jit_index_assign_typed),
                        {argContainer, argContainerType, argKey, argKeyType, argValue, argValueType}, 0);
                    if (recvLoc.isRegister) emitMovRegReg(recvLoc.reg, callRes.valueReg);
                    else emitStoreDisp32(buf, X64Reg::RBP, recvLoc.stackOffset, callRes.valueReg);
                    freeReg(callRes.valueReg);
                    if (callRes.typeReg != X64Reg::RSP) freeReg(callRes.typeReg);
                    for (int32_t slot = slotMark + 16; slot <= nextStackSlot; slot += 16) {
                        emitStoreDisp32ImmZero(buf, -slot);
                    }
                    nextStackSlot = slotMark;
                    size_t doneTarget = buf.getOffset();
                    buf.patch32(fastDoneJump, static_cast<uint32_t>(doneTarget - (fastDoneJump + 4)));
                    freeReg(baseReg);
                    freeReg(tmpReg);
                    freeReg(keyReg);
                    if (keyTypeReg != X64Reg::RSP) freeReg(keyTypeReg);
                    freeReg(valReg);
                    if (valTypeReg != X64Reg::RSP) freeReg(valTypeReg);
                    break;
                }
            }

            int32_t valSlot = allocateStackSlot();
            int32_t valTypeSlot = allocateStackSlot();
            int32_t arrSlot = allocateStackSlot();
            int32_t arrTypeSlot = allocateStackSlot();
            int32_t idxSlot = allocateStackSlot();
            int32_t idxTypeSlot = allocateStackSlot();

            JITValue value = compileExpr(ast, node.extra);
            bool valHigh = static_cast<uint8_t>(value.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(valSlot));

            bool valTypeHigh = static_cast<uint8_t>(value.typeReg) >= 8;
            buf.emit8(0x48 | (valTypeHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(valTypeSlot));

            freeReg(value.valueReg);
            freeReg(value.typeReg);

            JITValue arr = compileExpr(ast, node.left);
            bool arrHigh = static_cast<uint8_t>(arr.valueReg) >= 8;
            buf.emit8(0x48 | (arrHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(arr.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrSlot));

            bool arrTypeHigh = static_cast<uint8_t>(arr.typeReg) >= 8;
            buf.emit8(0x48 | (arrTypeHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(arr.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));

            freeReg(arr.valueReg);
            freeReg(arr.typeReg);

            JITValue idxVal = compileExpr(ast, node.right);
            bool idxHigh = static_cast<uint8_t>(idxVal.valueReg) >= 8;
            buf.emit8(0x48 | (idxHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(idxVal.valueReg) & 0x7) << 3));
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

            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(5);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t arrayOkJump = buf.size();
            buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_raise_index_assign_error));
            size_t arrayOkPos = buf.size();
            buf.patch32(arrayOkJump, static_cast<uint32_t>(arrayOkPos - (arrayOkJump + 4)));

            std::vector<size_t> arraySetFastDoneJumps;
            {
                const X64Reg fastScratch[] = {X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::R8};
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
                jmpSlow(0x85);
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
                jmpSlow(0x88); // js slow
                emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RBP, valSlot);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                buf.emit32(static_cast<uint32_t>(valTypeSlot));
                buf.emit8(0x00);
                jmpSlow(0x85);
                // magic
                buf.emit8(0x44); buf.emit8(0x8B); buf.emit8(0x40); buf.emit8(0xE8); // mov r8d, [rax - 24]
                buf.emit8(0x41); buf.emit8(0x81); buf.emit8(0xF8); buf.emit32(0x41525259u); // cmp r8d, ARRAY_MAGIC
                jmpSlow(0x85);
                // size nonnegative
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RAX, -8);
                buf.emit8(0x4D); buf.emit8(0x85); buf.emit8(0xC0); // test r8, r8
                jmpSlow(0x88); // js slow forwarded
                // capacity > idx
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RAX, -16);
                buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xC1); // cmp rcx, r8? 49? let's encode cmp rcx, r8: 4C 39 C1 (rm=rcx, reg=r8 R=1) computes rcx-r8; jge if rcx>=r8
                jmpSlow(0x8D);
                // elemType
                buf.emit8(0x44); buf.emit8(0x8B); buf.emit8(0x40); buf.emit8(0xEC); // mov r8d, [rax - 20]
                buf.emit8(0x41); buf.emit8(0x81); buf.emit8(0xF8); buf.emit32(254u);
                buf.emit8(0x0F); buf.emit8(0x84); size_t packedJump = buf.getOffset(); buf.emit32(0);
                buf.emit8(0x45); buf.emit8(0x85); buf.emit8(0xC0); // test r8d, r8d
                jmpSlow(0x85);
                // generic int64 store
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x14); buf.emit8(0xC8); // mov [rax+rcx*8], rdx
                buf.emit8(0xEB); size_t storeDoneJump = buf.getOffset(); buf.emit8(0);
                size_t packedTarget = buf.getOffset();
                buf.patch32(packedJump, static_cast<uint32_t>(packedTarget - (packedJump + 4)));
                // packed int32 fits check
                buf.emit8(0x4C); buf.emit8(0x63); buf.emit8(0xC2); // movsxd r8, edx
                buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xC2); // cmp rdx, r8
                jmpSlow(0x85); // jne slow
                buf.emit8(0x89); buf.emit8(0x14); buf.emit8(0x88); // mov [rax+rcx*4], edx
                size_t storeDone = buf.getOffset();
                buf.patch8(storeDoneJump, static_cast<uint8_t>(storeDone - (storeDoneJump + 1)));
                // update size if index >= size
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RAX, -8);
                buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xC1); // cmp rcx, r8
                buf.emit8(0x0F); buf.emit8(0x8C); size_t skipUpdate = buf.getOffset(); buf.emit32(0); // jl skip
                buf.emit8(0x4C); buf.emit8(0x8D); buf.emit8(0x41); buf.emit8(0x01); // lea r8, [rcx+1]
                buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0x40); buf.emit8(0xF8); // mov [rax-8], r8
                size_t updateDone = buf.getOffset();
                buf.patch32(skipUpdate, static_cast<uint32_t>(updateDone - (skipUpdate + 4)));
                for (auto it = savedFast.rbegin(); it != savedFast.rend(); ++it) {
                    bool hi = static_cast<uint8_t>(*it) >= 8;
                    if (hi) buf.emit8(0x41);
                    buf.emit8(static_cast<uint8_t>(0x58 + (static_cast<uint8_t>(*it) & 0x7)));
                }
                buf.emit8(0xE9);
                arraySetFastDoneJumps.push_back(buf.getOffset());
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
                emitGCSafepoint();
            }

            // --- ARRAY SET ---
            // Save Scratch Registers
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // Set Args (RDI = [rbp + arrSlot], RSI = [rbp + idxSlot], RDX = [rbp + valSlot], RCX = [rbp + valTypeSlot])
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(valSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
            buf.emit32(static_cast<uint32_t>(valTypeSlot));

            // Call jit_array_set_typed
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_array_set_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);

            // Save returned array ptr RAX to [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Update variable with new array pointer if source is identifier
            if (node.left != INVALID_NODE) {
                const ASTNode& srcNode = ast.get(node.left);
                if (srcNode.type == NodeType::IDENTIFIER && variables.count(srcNode.name)) {
                    int32_t offset = variables[srcNode.name].stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset));
                    if (variables[srcNode.name].isRegister) {
                        X64Reg targetReg = variables[srcNode.name].reg;
                        bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                        buf.emit8(0x48 | (regHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                    }
                } else if (srcNode.type == NodeType::IDENTIFIER && isVisibleGlobal(srcNode.name)) {
                    int32_t gOff = topLevelVars.at(srcNode.name).stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    emitMovImm64(buf, X64Reg::RCX, reinterpret_cast<uint64_t>(&g_jitMainFrameRbp));
                    emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RCX, 0);
                    emitStoreDisp32(buf, X64Reg::RCX, gOff, X64Reg::RAX);
                }
            }

            // Restore Scratch Registers
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

            buf.emit8(0xE9); // jmp done
            size_t doneJump = buf.size();
            buf.emit32(0);

            // --- MAP SET ---
            size_t isMapTarget = buf.size();
            buf.patch32(isMapJump, static_cast<int32_t>(isMapTarget - (isMapJump + 4)));
            std::vector<size_t> mapFastSetDoneJumps;
            if (isStaticInt(ast, node.right) && isStaticInt(ast, node.extra)) {
                std::vector<size_t> mapSetFallbackJumps;
                auto setJcc = [&](uint8_t opcode) {
                    buf.emit8(0x0F); buf.emit8(opcode);
                    mapSetFallbackJumps.push_back(buf.getOffset());
                    buf.emit32(0);
                };
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, arrSlot);
                emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, idxSlot);
                emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RBP, valSlot);
                emitTestReg64Raw(buf, X64Reg::RDI);
                setJcc(0x84);
                emitLoadDisp32Raw(buf, X64Reg::RAX, X64Reg::RDI, -8);
                emitTestReg64Raw(buf, X64Reg::RAX);
                setJcc(0x88);
                emitMovRegReg(X64Reg::R10, X64Reg::RAX);
                emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::R10);
                emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::R10);
                emitLoadDisp32Raw(buf, X64Reg::RCX, X64Reg::RDI, -16);
                emitCmpRegImm32Raw(buf, X64Reg::RCX, 0);
                setJcc(0x8E);
                emitMovRegReg(X64Reg::R11, X64Reg::RCX);
                emitAddRegReg64Raw(buf, X64Reg::R11, X64Reg::R11);
                emitAddRegReg64Raw(buf, X64Reg::R11, X64Reg::RCX);
                emitCmpRegReg64Raw(buf, X64Reg::R10, X64Reg::R11);
                setJcc(0x8D);
                emitAddRegImm32Raw(buf, X64Reg::RCX, -1);
                emitMovRegReg(X64Reg::R9, X64Reg::RCX);
                emitAddRegImm32Raw(buf, X64Reg::R9, 1);
                emitMovRegReg(X64Reg::RAX, X64Reg::RSI);
                emitAndRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
                size_t mapProbeStart = buf.getOffset();
                emitImulRegRegImm8Raw(buf, X64Reg::R8, X64Reg::RAX, 24);
                emitAddRegReg64Raw(buf, X64Reg::R8, X64Reg::RDI);
                emitCmpMemImm8Raw(buf, X64Reg::R8, 16, 0);
                buf.emit8(0x0F); buf.emit8(0x84);
                size_t mapInsertJump = buf.getOffset(); buf.emit32(0);
                emitCmpMemImm8Raw(buf, X64Reg::R8, 16, 1);
                buf.emit8(0x0F); buf.emit8(0x85);
                size_t mapNextJump1 = buf.getOffset(); buf.emit32(0);
                emitCmpMemImm8Raw(buf, X64Reg::R8, 17, 0);
                setJcc(0x85);
                emitCmpMemReg64Raw(buf, X64Reg::R8, 0, X64Reg::RSI);
                buf.emit8(0x0F); buf.emit8(0x84);
                size_t mapUpdateJump = buf.getOffset(); buf.emit32(0);
                size_t mapNext = buf.getOffset();
                buf.patch32(mapNextJump1, static_cast<uint32_t>(mapNext - (mapNextJump1 + 4)));
                emitAddRegImm32Raw(buf, X64Reg::RAX, 1);
                emitAndRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
                emitAddRegImm32Raw(buf, X64Reg::R9, -1);
                emitTestReg64Raw(buf, X64Reg::R9);
                setJcc(0x84);
                buf.emit8(0xE9);
                int32_t back = static_cast<int32_t>(mapProbeStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(back));
                size_t insertTarget = buf.getOffset();
                buf.patch32(mapInsertJump, static_cast<uint32_t>(insertTarget - (mapInsertJump + 4)));
                emitStoreDisp32Raw(buf, X64Reg::R8, 0, X64Reg::RSI);
                emitStoreDisp32Raw(buf, X64Reg::R8, 8, X64Reg::RDX);
                emitStoreMemImm8Raw(buf, X64Reg::R8, 16, 1);
                emitStoreMemImm8Raw(buf, X64Reg::R8, 17, 0);
                emitStoreMemImm8Raw(buf, X64Reg::R8, 18, 0);
                emitAddMemImm32Raw(buf, X64Reg::RDI, -8, 1);
                buf.emit8(0xE9);
                mapFastSetDoneJumps.push_back(buf.getOffset()); buf.emit32(0);
                size_t updateTarget = buf.getOffset();
                buf.patch32(mapUpdateJump, static_cast<uint32_t>(updateTarget - (mapUpdateJump + 4)));
                emitStoreDisp32Raw(buf, X64Reg::R8, 8, X64Reg::RDX);
                emitStoreMemImm8Raw(buf, X64Reg::R8, 18, 0);
                buf.emit8(0xE9);
                mapFastSetDoneJumps.push_back(buf.getOffset()); buf.emit32(0);
                size_t mapSlowStart = buf.getOffset();
                for (size_t patch : mapSetFallbackJumps) {
                    buf.patch32(patch, static_cast<uint32_t>(mapSlowStart - (patch + 4)));
                }
            }
            emitGCSafepoint();

            // Save Scratch Registers
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // Set Args (RDI = [rbp + arrSlot], RSI = [rbp + idxSlot], RDX = [rbp + valSlot],
            //           RCX = [rbp + idxTypeSlot], R8 = [rbp + valTypeSlot])
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(valSlot));

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
            buf.emit32(static_cast<uint32_t>(idxTypeSlot));

            buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(valTypeSlot));

            // Call jit_map_set_typed (returns new map ptr in RAX)
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_map_set_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);

            // Save returned map ptr RAX to [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Update variable with new map pointer if source is identifier
            if (node.left != INVALID_NODE) {
                const ASTNode& srcNode = ast.get(node.left);
                if (srcNode.type == NodeType::IDENTIFIER && variables.count(srcNode.name)) {
                    int32_t offset = variables[srcNode.name].stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset));
                    if (variables[srcNode.name].isRegister) {
                        X64Reg targetReg = variables[srcNode.name].reg;
                        bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                        buf.emit8(0x48 | (regHigh ? 0x01 : 0));
                        buf.emit8(0x89);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(targetReg) & 0x7));
                    }
                } else if (srcNode.type == NodeType::IDENTIFIER && isVisibleGlobal(srcNode.name)) {
                    int32_t gOff = topLevelVars.at(srcNode.name).stackOffset;
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(arrSlot));
                    emitMovImm64(buf, X64Reg::RCX, reinterpret_cast<uint64_t>(&g_jitMainFrameRbp));
                    emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RCX, 0);
                    emitStoreDisp32(buf, X64Reg::RCX, gOff, X64Reg::RAX);
                }
            }

            // Restore Scratch Registers
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

            // --- DONE ---
            size_t doneTarget = buf.size();
            buf.patch32(doneJump, static_cast<int32_t>(doneTarget - (doneJump + 4)));
            for (size_t fastDone : arraySetFastDoneJumps) {
                buf.patch32(fastDone, static_cast<uint32_t>(doneTarget - (fastDone + 4)));
            }
            for (size_t fastDone : mapFastSetDoneJumps) {
                buf.patch32(fastDone, static_cast<uint32_t>(doneTarget - (fastDone + 4)));
            }
            break;
        }
        
        case NodeType::MEMBER_ASSIGN: {
            // obj.field = value
            CodeBuffer& buf = codegen.getCode();
            
            // Fast-path Object Resolution (Avoid Double-Tax and protect across RHS evaluation)
            X64Reg objReg = X64Reg::RAX;
            bool freeObjVal = false;
            int32_t spilledObjSlot = 0;
            bool hasSpilledObjSlot = false;
            
            const ASTNode& leftNode = ast.get(node.left);
            auto objIt = (leftNode.type == NodeType::IDENTIFIER) ? variables.find(leftNode.name) : variables.end();
            if (objIt != variables.end() && objIt->second.isRegister && !objIt->second.isXMMRegister) {
                objReg = objIt->second.reg;
            } else if (objIt != variables.end() && !objIt->second.isRegister) {
                spilledObjSlot = objIt->second.stackOffset;
                hasSpilledObjSlot = true;
                freeObjVal = true;
            } else {
                JITValue targetVal = compileExpr(ast, node.left);
                spilledObjSlot = allocateStackSlot();
                emitStoreDisp32(buf, X64Reg::RBP, spilledObjSlot, targetVal.valueReg);
                freeReg(targetVal.valueReg);
                freeReg(targetVal.typeReg);
                hasSpilledObjSlot = true;
                freeObjVal = true;
            }
            
            JITValue value = compileExpr(ast, node.right);
            if (hasSpilledObjSlot) {
                objReg = allocateReg();
                emitLoadDisp32(buf, objReg, X64Reg::RBP, spilledObjSlot);
            }
            
            // Resolve field access (fast static offset if unique across structs, else dynamic structId lookup)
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

            bool objIsLocalVar = objIt != variables.end() && !objIt->second.isXMMRegister;
            bool directStructStore = distinctIndices.size() == 1 && uniqueFieldIdx >= 0 && objIsLocalVar;
            if (directStructStore) {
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
            }
            if (directStructStore) {
                int32_t fieldOffset = uniqueFieldIdx * 16;
                bool valHigh = static_cast<uint8_t>(value.valueReg) >= 8;
                bool objHigh = static_cast<uint8_t>(objReg) >= 8;

                // Store Value: mov [objReg + fieldOffset], valueReg
                buf.emit8(0x48 | (valHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                buf.emit8(0x89);
                if (fieldOffset < 128) {
                    buf.emit8(0x40 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit8(static_cast<uint8_t>(fieldOffset));
                } else {
                    buf.emit8(0x80 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                    if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                    buf.emit32(static_cast<uint32_t>(fieldOffset));
                }

                // Store Type
                uint64_t staticType = 0xFF;
                const ASTNode& rightNode = ast.get(node.right);
                if (rightNode.type == NodeType::LITERAL_INT) staticType = 0;
                else if (rightNode.type == NodeType::LITERAL_FLOAT) staticType = 1;
                else if (rightNode.type == NodeType::LITERAL_BOOL) staticType = 2;
                else if (rightNode.type == NodeType::IDENTIFIER) {
                    if (knownIntVars.count(rightNode.name)) staticType = 0;
                    else if (knownFloatVars.count(rightNode.name)) staticType = 1;
                }

                if (staticType != 0xFF) {
                    buf.emit8(0x48 | (objHigh ? 0x01 : 0));
                    buf.emit8(0xC7);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                    buf.emit32(static_cast<uint32_t>(staticType));
                } else {
                    bool typeHigh = static_cast<uint8_t>(value.typeReg) >= 8;
                    buf.emit8(0x48 | (typeHigh ? 0x04 : 0) | (objHigh ? 0x01 : 0));
                    buf.emit8(0x89);
                    if (fieldOffset + 8 < 128) {
                        buf.emit8(0x40 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit8(static_cast<uint8_t>(fieldOffset + 8));
                    } else {
                        buf.emit8(0x80 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3) | (static_cast<uint8_t>(objReg) & 0x7));
                        if ((static_cast<uint8_t>(objReg) & 0x7) == 4) buf.emit8(0x24);
                        buf.emit32(static_cast<uint32_t>(fieldOffset + 8));
                    }
                }
            } else {
                // Dynamic struct field pointer resolution using runtime structId
                int32_t objSlot = allocateStackSlot();
                int32_t valSlot = allocateStackSlot();
                int32_t valTypeSlot = allocateStackSlot();
                bool oh = static_cast<uint8_t>(objReg) >= 8;
                buf.emit8(0x48 | (oh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(objSlot));
                bool vh = static_cast<uint8_t>(value.valueReg) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));
                bool th = static_cast<uint8_t>(value.typeReg) >= 8;
                buf.emit8(0x48 | (th ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(value.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valTypeSlot));

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(objSlot));
                emitMovImm64(buf, X64Reg::RSI, reinterpret_cast<uint64_t>(jit_intern_field_name(node.name)));
                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_struct_get_field_ptr));

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);

                // RAX = fieldPtr; store valSlot -> [rax], valTypeSlot -> [rax + 8]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x08); // mov [rax], rcx
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(valTypeSlot));
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x48); buf.emit8(0x08); // mov [rax + 8], rcx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            freeReg(value.valueReg);
            freeReg(value.typeReg);
            
            if (freeObjVal) {
                freeReg(objReg);
            }
            break;
        }
        
        case NodeType::EXPR_STMT: {
            const ASTNode& exprNode = ast.get(node.left);
            bool isPrintCall = false;
            if (exprNode.type == NodeType::CALL && exprNode.left != INVALID_NODE) {
                const ASTNode& callee = ast.get(exprNode.left);
                if (callee.type == NodeType::IDENTIFIER &&
                    (callee.name == "print" || callee.name == "write")) {
                    isPrintCall = true;
                    compileCall(ast, node.left);
                } else if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE) {
                    const ASTNode& modObj = ast.get(callee.left);
                    if (modObj.type == NodeType::IDENTIFIER) {
                        auto aliasIt = stdlibAliases.find(modObj.name);
                        if (aliasIt != stdlibAliases.end() && aliasIt->second == "io" &&
                            (callee.name == "Println" || callee.name == "print" ||
                             callee.name == "Write" || callee.name == "write")) {
                            isPrintCall = true;
                            compileCall(ast, node.left);
                        }
                    }
                }
            }
            if (!isPrintCall) {
                JITValue val = compileExpr(ast, node.left);
                if (isReplMode && !inFunctionCall && !compilingStandaloneFn) {
                    emitReplPrint(val);
                }
                freeReg(val.valueReg);
                freeReg(val.typeReg);
            }
            break;
        }
            
        case NodeType::BLOCK:
            compileBlock(ast, idx);
            break;
            
        case NodeType::IF_STMT:
            compileIf(ast, idx);
            break;
            
        case NodeType::WHILE_STMT:
            compileWhile(ast, idx);
            break;
            
        case NodeType::FOR_STMT:
            compileFor(ast, idx);
            break;

        case NodeType::BREAK_STMT:
            compileBreakOrContinue(ast, true);
            break;

        case NodeType::CONTINUE_STMT:
            compileBreakOrContinue(ast, false);
            break;
            
        case NodeType::RETURN_STMT:
            compileReturn(ast, idx);
            break;
            
        case NodeType::FUNC_DECL:
            compileFuncDecl(ast, idx);
            break;
            
        case NodeType::IMPORT_STDLIB: {
            // Register the stdlib module alias
            const std::string& moduleName = node.name;
            if (!nevaarize::isKnownStdlibModuleName(moduleName)) {
                throw std::runtime_error("Unknown stdlib module '" + moduleName + "'");
            }
            stdlibAliases[moduleName] = moduleName;
            if (!node.paramNames.empty()) {
                const std::string& alias = node.paramNames[0];
                stdlibAliases[alias] = moduleName;
            }
            break;
        }
        
        case NodeType::STRUCT_DECL: {
            StructInfo info;
            info.fieldNames = node.paramNames;
            info.size = node.paramNames.size();
            info.structId = jit_register_struct_meta(info.fieldNames);
            structs[node.name] = info;
            break;
        }
        
        case NodeType::IMPORT_FILE: {
            // Full file import implementation
            if (node.paramNames.empty()) break;
            
            const std::string& filePath = node.name;
            const std::string& alias = node.paramNames[0];
            
            // Circular import detection
            if (importedFiles.count(filePath)) {
                break; // Already imported
            }
            
            // Resolve path relative to the source file's directory
            std::string fullPath = filePath;
            if (!nevaarize::path_util::isAbsolute(fullPath)) {
                if (!sourceDir.empty()) {
                    fullPath = nevaarize::path_util::joinPath(sourceDir, filePath);
                } else {
                    fullPath = nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), filePath);
                }
            }
            
            // Check if file exists and fail loudly when missing
            if (!nevaarize::path_util::exists(fullPath)) {
                throw std::runtime_error("Imported file not found: " + filePath);
            }
            
            // Read file content
            std::string source;
            if (!nevaarize::stdio_io::readFile(fullPath, source)) {
                throw std::runtime_error("Failed to open imported file: " + filePath);
            }
            
            // Mark as imported before parsing (prevent circular)
            importedFiles.insert(filePath);
            
            // Parse imported file
            Lexer lexer(source);
            auto tokens = lexer.tokenize();
            if (!lexer.errors().empty()) {
                throw std::runtime_error("Lexical error in imported file: " + filePath);
            }
            
            Parser parser(tokens, source);
            parser.parse();
            if (parser.hasErrors()) {
                throw std::runtime_error("Parse error in imported file: " + filePath);
            }
            AST importedAST = std::move(parser.getAST());  // Move ownership
            
            // Store AST to keep it alive
            importedASTs[alias] = std::move(importedAST);
            const AST& storedAST = importedASTs[alias];
            noteAstSource(&storedAST, fullPath, 0);
            
            // Store module info
            ModuleInfo modInfo;
            modInfo.filePath = fullPath;
            
            
            // Compile top-level functions, structs, and imports from imported file
            std::string prevSourceDir = sourceDir;
            sourceDir = nevaarize::path_util::parentPath(fullPath);

            const ASTNode& root = storedAST.get(storedAST.root());
            for (NodeIndex childIdx : root.children) {
                const ASTNode& child = storedAST.get(childIdx);
                
                if (child.type == NodeType::FUNC_DECL || child.type == NodeType::ASYNC_FUNC_DECL) {
                    // Register function with namespace prefix
                    std::string namespacedName = alias + "_" + child.name;
                    
                    // Store function info with source AST pointer
                    FuncInfo info;
                    info.bodyIndex = child.left;
                    info.paramNames = child.paramNames;
                    info.isCompiled = false;
                    info.isAsync = (child.type == NodeType::ASYNC_FUNC_DECL);
                    info.queued = false;
                    info.compiledOffset = 0;
                    info.sourceAST = &storedAST;  // Point to stored AST
                    info.modulePrefix = alias + "_";
                    
                    userFunctions[namespacedName] = info;
                    if (userFunctions.find(child.name) == userFunctions.end()) {
                        userFunctions[child.name] = info;
                    }
                    modInfo.exportedFunctions[child.name] = childIdx;
                } else if (child.type == NodeType::STRUCT_DECL) {
                    StructInfo sInfo;
                    sInfo.fieldNames = child.paramNames;
                    sInfo.size = child.paramNames.size();
                    sInfo.structId = jit_register_struct_meta(sInfo.fieldNames);
                    structs[child.name] = sInfo;
                    structs[alias + "_" + child.name] = sInfo;
                } else if (child.type == NodeType::IMPORT_STDLIB) {
                    if (!nevaarize::isKnownStdlibModuleName(child.name)) {
                        throw std::runtime_error("Unknown stdlib module '" + child.name + "'");
                    }
                    if (!child.paramNames.empty()) {
                        std::string moduleName = child.name;
                        std::string subAlias = child.paramNames[0];
                        stdlibAliases[subAlias] = moduleName;
                    }
                } else if (child.type == NodeType::IMPORT_FILE) {
                    compileStatement(storedAST, childIdx);
                }
            }
            
            sourceDir = prevSourceDir;
            modules[alias] = modInfo;
            break;
        }
        
        case NodeType::ASYNC_FUNC_DECL: {
            compileFuncDecl(ast, idx, true);
            break;
        }
        
        default:
            throw std::runtime_error("Unsupported statement node type in JIT compiler");
    }

    // Clear temporary slot values that are dead at this statement boundary so
    // future safepoint frame scans cannot retain unreachable objects in stale slots.
    // Reclaim temporary slots for reuse by subsequent statements after cleanup.
    const int32_t slotsAfter = nextStackSlot;
    if (slotsAfter > slotsBefore) {
        std::unordered_set<int32_t> persistentSlots;
        int32_t persistentEnd = slotsBefore;
        auto recordPersistentOffset = [&](int32_t offset) {
            persistentSlots.insert(offset);
            int32_t absSlot = ((-offset) + 15) & ~15;
            if (absSlot > persistentEnd) persistentEnd = absSlot;
        };
        for (const auto& entry : variables) {
            recordPersistentOffset(entry.second.stackOffset);
            recordPersistentOffset(entry.second.stackOffset + 8);
        }
        for (const auto& entry : inlineArrays) {
            if (!entry.second.slotsAllocated) continue;
            for (const auto& slotPair : entry.second.slots) {
                recordPersistentOffset(slotPair.first);
                recordPersistentOffset(slotPair.second);
            }
        }
        for (const auto& spill : spilledRegStack) {
            int32_t absSlot = ((-spill.stackSlot) + 15) & ~15;
            if (absSlot > persistentEnd) persistentEnd = absSlot;
        }
        bool hasDeadSlot = false;
        for (int32_t slot = slotsBefore + 16; slot <= slotsAfter; slot += 16) {
            int32_t offset = -slot;
            if (!persistentSlots.count(offset) || !persistentSlots.count(offset + 8)) {
                hasDeadSlot = true;
                break;
            }
        }
        if (hasDeadSlot) {
            CodeBuffer& buf = codegen.getCode();
            emitXorReg(buf, X64Reg::RAX);
            for (int32_t slot = slotsBefore + 16; slot <= slotsAfter; slot += 16) {
                int32_t offset = -slot;
                if (persistentSlots.count(offset) && persistentSlots.count(offset + 8)) continue;
                emitStoreDisp32(buf, X64Reg::RBP, offset, X64Reg::RAX);
            }
        }
        nextStackSlot = persistentEnd > slotsBefore ? persistentEnd : slotsBefore;
    }
}

// Compile if/else statement
void JIT::compileIf(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();

    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };
    
    // Compile condition. Static integer comparisons branch directly.
    size_t jzPatch = 0;
    bool directCmp = false;
    if (!disableOptimizations && node.left != INVALID_NODE) {
        const ASTNode& condNode = ast.get(node.left);
        if (condNode.type == NodeType::BINARY_OP && condNode.left != INVALID_NODE && condNode.right != INVALID_NODE &&
            isStaticInt(ast, condNode.left) && isStaticInt(ast, condNode.right)) {
            uint8_t falseJcc = 0;
            switch (condNode.binaryOp) {
                case BinaryOp::EQ: falseJcc = 0x85; break;
                case BinaryOp::NEQ: falseJcc = 0x84; break;
                case BinaryOp::LT: falseJcc = 0x8D; break;
                case BinaryOp::GT: falseJcc = 0x8E; break;
                case BinaryOp::LTE: falseJcc = 0x8F; break;
                case BinaryOp::GTE: falseJcc = 0x8C; break;
                default: break;
            }
            if (falseJcc != 0) {
                JITValue lv = compileExpr(ast, condNode.left);
                const ASTNode& rightNode = ast.get(condNode.right);
                JITValue rv{};
                bool rightImm = false;
                int64_t imm = 0;
                if (rightNode.type == NodeType::LITERAL_INT) {
                    imm = std::get<int64_t>(rightNode.literal.data);
                    if (imm >= INT32_MIN && imm <= INT32_MAX) rightImm = true;
                }
                if (!rightImm) rv = compileExpr(ast, condNode.right);
                if (rightImm) {
                    emitCmpRegImm32Raw(buf, lv.valueReg, static_cast<int32_t>(imm));
                } else {
                    emitCmpRegReg64Raw(buf, lv.valueReg, rv.valueReg);
                }
                buf.emit8(0x0F); buf.emit8(falseJcc);
                jzPatch = buf.getOffset(); buf.emit32(0);
                freeReg(lv.valueReg);
                if (lv.typeReg != X64Reg::RSP) freeReg(lv.typeReg);
                if (!rightImm) {
                    if (rv.valueReg != lv.valueReg) freeReg(rv.valueReg);
                    if (rv.typeReg != X64Reg::RSP) freeReg(rv.typeReg);
                }
                directCmp = true;
            }
        }
    }
    if (!directCmp) {
        JITValue cond = compileExpr(ast, node.left);
        X64Reg condReg = cond.valueReg;

        // Normalize float -0.0 to falsy before testing truthiness when the
        // condition is not statically integer-typed.
        bool condHigh = static_cast<uint8_t>(condReg) >= 8;
        if (!isStaticInt(ast, node.left)) {
            bool condTypeHigh = static_cast<uint8_t>(cond.typeReg) >= 8;
            buf.emit8(0x48 | (condTypeHigh ? 0x01 : 0));
            buf.emit8(0x83); buf.emit8(0xF8 | (static_cast<uint8_t>(cond.typeReg) & 0x7)); buf.emit8(1);
            buf.emit8(0x75); size_t notFloatCond = buf.getOffset(); buf.emit8(0);
            buf.emit8(0x48 | (condHigh ? 0x01 : 0));
            buf.emit8(0xD1); buf.emit8(0xE0 | (static_cast<uint8_t>(condReg) & 0x7));
            buf.patch8(notFloatCond, static_cast<uint8_t>(buf.getOffset() - (notFloatCond + 1)));
        }
        
        // test condReg, condReg
        buf.emit8(0x48 | (condHigh ? 0x05 : 0));
        buf.emit8(0x85);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(condReg) & 0x7) << 3) | 
                  (static_cast<uint8_t>(condReg) & 0x7));
        
        freeReg(cond.valueReg);
        freeReg(cond.typeReg);
        
        // jz else_or_end (jump if zero/false)
        buf.emit8(0x0F);
        buf.emit8(0x84);
        jzPatch = buf.getOffset();
        buf.emit32(0); // Placeholder for jump offset
    }

    auto preInt = knownIntVars;
    auto preNonNeg = knownNonNegVars;
    auto prePositive = knownPositiveVars;
    auto preFloat = knownFloatVars;
    auto preStr = knownStringVars;
    auto preIntArr = knownIntArrayVars;
    auto prePackedArr = knownPackedIntArrayVars;

    auto refineNonNegFromCondition = [&](bool whenTrue, std::unordered_set<std::string>& nonNeg,
                                         std::unordered_set<std::string>& positive) {
        if (node.left == INVALID_NODE) return;
        const ASTNode& condNode = ast.get(node.left);
        if (condNode.type != NodeType::BINARY_OP || condNode.left == INVALID_NODE ||
            condNode.right == INVALID_NODE) return;
        const ASTNode& lhs = ast.get(condNode.left);
        const ASTNode& rhs = ast.get(condNode.right);
        const std::string* varName = nullptr;
        BinaryOp op = condNode.binaryOp;
        if (lhs.type == NodeType::IDENTIFIER && rhs.type == NodeType::LITERAL_INT &&
            std::get<int64_t>(rhs.literal.data) == 0) {
            varName = &lhs.name;
        } else if (rhs.type == NodeType::IDENTIFIER && lhs.type == NodeType::LITERAL_INT &&
                   std::get<int64_t>(lhs.literal.data) == 0) {
            varName = &rhs.name;
            switch (op) {
                case BinaryOp::LT: op = BinaryOp::GT; break;
                case BinaryOp::GT: op = BinaryOp::LT; break;
                case BinaryOp::LTE: op = BinaryOp::GTE; break;
                case BinaryOp::GTE: op = BinaryOp::LTE; break;
                default: break;
            }
        }
        if (!varName) return;
        bool nonNegative = false;
        bool strictlyPositive = false;
        if (whenTrue) {
            if (op == BinaryOp::GTE || op == BinaryOp::EQ) nonNegative = true;
            else if (op == BinaryOp::GT) { nonNegative = true; strictlyPositive = true; }
        } else {
            if (op == BinaryOp::LT) nonNegative = true;
            else if (op == BinaryOp::LTE) { nonNegative = true; strictlyPositive = true; }
        }
        if (nonNegative) nonNeg.insert(*varName);
        if (strictlyPositive) positive.insert(*varName);
    };

    auto thenNonNegEntry = preNonNeg;
    auto thenPositiveEntry = prePositive;
    refineNonNegFromCondition(true, thenNonNegEntry, thenPositiveEntry);
    knownNonNegVars = thenNonNegEntry;
    knownPositiveVars = thenPositiveEntry;

    // Compile then block
    if (node.right != INVALID_NODE) {
        compileStatement(ast, node.right);
    }
    
    // Check if there's an else block
    if (node.extra != INVALID_NODE) {
        auto thenInt = std::move(knownIntVars);
        auto thenNonNeg = std::move(knownNonNegVars);
        auto thenPositive = std::move(knownPositiveVars);
        auto thenFloat = std::move(knownFloatVars);
        auto thenStr = std::move(knownStringVars);
        auto thenIntArr = std::move(knownIntArrayVars);
        auto thenPackedArr = std::move(knownPackedIntArrayVars);
        auto elseNonNegEntry = preNonNeg;
        auto elsePositiveEntry = prePositive;
        refineNonNegFromCondition(false, elseNonNegEntry, elsePositiveEntry);
        knownIntVars = preInt;
        knownNonNegVars = elseNonNegEntry;
        knownPositiveVars = elsePositiveEntry;
        knownFloatVars = preFloat;
        knownStringVars = preStr;
        knownIntArrayVars = preIntArr;
        knownPackedIntArrayVars = prePackedArr;

        // jmp end (skip else block)
        buf.emit8(0xE9);
        size_t jmpPatch = buf.getOffset();
        buf.emit32(0); // Placeholder
        
        // Patch the jz to jump here (else block)
        size_t elseStart = buf.getOffset();
        int32_t jzOffset = static_cast<int32_t>(elseStart - (jzPatch + 4));
        buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));
        
        // Compile else block
        compileStatement(ast, node.extra);

        intersectSet(knownIntVars, thenInt);
        intersectSet(knownNonNegVars, thenNonNeg);
        intersectSet(knownPositiveVars, thenPositive);
        intersectSet(knownFloatVars, thenFloat);
        intersectSet(knownStringVars, thenStr);
        intersectSet(knownIntArrayVars, thenIntArr);
        intersectSet(knownPackedIntArrayVars, thenPackedArr);
        
        // Patch the jmp to jump here (end)
        size_t endPos = buf.getOffset();
        int32_t jmpOffset = static_cast<int32_t>(endPos - (jmpPatch + 4));
        buf.patch32(jmpPatch, static_cast<uint32_t>(jmpOffset));
    } else {
        auto postNonNeg = preNonNeg;
        auto postPositive = prePositive;
        refineNonNegFromCondition(false, postNonNeg, postPositive);
        intersectSet(knownIntVars, preInt);
        intersectSet(knownNonNegVars, postNonNeg);
        intersectSet(knownPositiveVars, postPositive);
        intersectSet(knownFloatVars, preFloat);
        intersectSet(knownStringVars, preStr);
        intersectSet(knownIntArrayVars, preIntArr);
        intersectSet(knownPackedIntArrayVars, prePackedArr);

        // No else block - patch jz to jump to end
        size_t endPos = buf.getOffset();
        int32_t jzOffset = static_cast<int32_t>(endPos - (jzPatch + 4));
        buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));
    }
}

// Compile while loop
static bool astNodeReferencesName(const AST& ast, NodeIndex idx, const std::string& name) {
    if (idx == INVALID_NODE || idx >= ast.size()) return false;
    const ASTNode& node = ast.get(idx);
    if (node.type == NodeType::IDENTIFIER && node.name == name) return true;
    if (astNodeReferencesName(ast, node.left, name)) return true;
    if (astNodeReferencesName(ast, node.right, name)) return true;
    if (astNodeReferencesName(ast, node.extra, name)) return true;
    for (NodeIndex child : node.children) {
        if (astNodeReferencesName(ast, child, name)) return true;
    }
    return false;
}

void JIT::compileWhile(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();

    // Invalidate static type assumptions for variables mutated to non-matching types inside the loop
    invalidateLoopStaticTypes(ast, node.right);
    auto loopEntryInt = knownIntVars;
    auto loopEntryNonNeg = knownNonNegVars;
    auto loopEntryPositive = knownPositiveVars;
    auto loopEntryFloat = knownFloatVars;
    auto loopEntryStr = knownStringVars;
    auto loopEntryIntArr = knownIntArrayVars;
    auto loopEntryPackedArr = knownPackedIntArrayVars;
    
    // Scan AST to detect function calls, throws, nested loops, and variable frequency
    std::unordered_map<std::string, int> varFreq;
    bool loopHasCalls = false;
    bool loopHasNestedLoops = false;
    bool loopHasInlinePushCall = false;

    auto isStaticallyInlineMemberAccess = [&](const ASTNode& memberNode) -> bool {
        if (memberNode.left != INVALID_NODE) {
            const ASTNode& objNode = ast.get(memberNode.left);
            if (objNode.type == NodeType::IDENTIFIER) {
                auto aliasIt = stdlibAliases.find(objNode.name);
                if (aliasIt != stdlibAliases.end() && aliasIt->second == "math" &&
                    (memberNode.name == "PI" || memberNode.name == "pi" ||
                     memberNode.name == "E" || memberNode.name == "e")) {
                    return true;
                }
            }
        }
        std::unordered_set<int32_t> distinctIndices;
        for (const auto& [name, info] : structs) {
            for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                if (info.fieldNames[i] == memberNode.name) {
                    distinctIndices.insert(static_cast<int32_t>(i));
                    break;
                }
            }
        }
        if (memberNode.name == "length" && distinctIndices.empty()) return true;
        return distinctIndices.size() == 1;
    };

    auto isStaticallyInlineMemberAssign = [&](const ASTNode& memberNode) -> bool {
        std::unordered_set<int32_t> distinctIndices;
        for (const auto& [name, info] : structs) {
            for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                if (info.fieldNames[i] == memberNode.name) {
                    distinctIndices.insert(static_cast<int32_t>(i));
                    break;
                }
            }
        }
        return distinctIndices.size() == 1;
    };

    auto isConstantSafeDivMod = [&](const ASTNode& candidate) -> bool {
        if (candidate.type != NodeType::BINARY_OP ||
            (candidate.binaryOp != BinaryOp::DIV && candidate.binaryOp != BinaryOp::MOD)) {
            return false;
        }
        if (candidate.right == INVALID_NODE) return false;
        const ASTNode& rhs = ast.get(candidate.right);
        if (rhs.type != NodeType::LITERAL_INT) return false;
        int64_t value = std::get<int64_t>(rhs.literal.data);
        if (value <= 0 || value > 2147483647LL) return false;
        return candidate.left != INVALID_NODE;
    };

    std::function<void(NodeIndex)> scanAST = [&](NodeIndex currIdx) {
        if (currIdx == INVALID_NODE) return;
        const ASTNode& currNode = ast.get(currIdx);
        if (currNode.type == NodeType::CALL) {
            bool inlinePush = false;
            bool inlineStringMethod = false;
            if (currNode.left != INVALID_NODE) {
                const ASTNode& calleeNode = ast.get(currNode.left);
                if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.name == "push" &&
                    !disableOptimizations) {
                    inlinePush = true;
                    loopHasInlinePushCall = true;
                    if (calleeNode.left != INVALID_NODE) scanAST(calleeNode.left);
                } else if (calleeNode.type == NodeType::MEMBER_ACCESS &&
                           (calleeNode.name == "charCodeAt" || calleeNode.name == "CharCodeAt") &&
                           calleeNode.left != INVALID_NODE && !disableOptimizations) {
                    const ASTNode& aliasNode = ast.get(calleeNode.left);
                    auto aliasIt = aliasNode.type == NodeType::IDENTIFIER
                        ? stdlibAliases.find(aliasNode.name) : stdlibAliases.end();
                    if (aliasIt != stdlibAliases.end() && aliasIt->second == "string") {
                        inlineStringMethod = true;
                        scanAST(calleeNode.left);
                    } else {
                        loopHasCalls = true;
                        scanAST(currNode.left);
                    }
                } else if (currNode.left != INVALID_NODE && ast.get(currNode.left).type == NodeType::IDENTIFIER &&
                           !disableOptimizations) {
                    std::string resolvedName = resolveUserFunctionName(ast.get(currNode.left).name);
                    if (resolvedName.empty()) resolvedName = ast.get(currNode.left).name;
                    std::unordered_set<std::string> inlineVisiting;
                    if (isPureInlineFunction(resolvedName, inlineVisiting)) {
                        inlineStringMethod = true;
                    } else {
                        loopHasCalls = true;
                        scanAST(currNode.left);
                    }
                } else {
                    loopHasCalls = true;
                    scanAST(currNode.left);
                }
            }
            if (!inlinePush && !inlineStringMethod) {
                scanAST(currNode.right);
                scanAST(currNode.extra);
            }
            for (NodeIndex child : currNode.children) {
                scanAST(child);
            }
            return;
        }
        if (currNode.type == NodeType::MEMBER_ACCESS) {
            if (!isStaticallyInlineMemberAccess(currNode)) loopHasCalls = true;
        } else if (currNode.type == NodeType::MEMBER_ASSIGN) {
            if (!isStaticallyInlineMemberAssign(currNode)) loopHasCalls = true;
        } else if (currNode.type == NodeType::THROW_STMT ||
                   currNode.type == NodeType::TRY_STMT ||
                   currNode.type == NodeType::RETURN_STMT ||
                   currNode.type == NodeType::AWAIT_EXPR ||
                   (currNode.type == NodeType::BINARY_OP &&
                    (currNode.binaryOp == BinaryOp::DIV || currNode.binaryOp == BinaryOp::MOD) &&
                    !isConstantSafeDivMod(currNode))) {
            loopHasCalls = true;
        }
        if (currNode.type == NodeType::WHILE_STMT || currNode.type == NodeType::FOR_STMT ||
            currNode.type == NodeType::BREAK_STMT || currNode.type == NodeType::CONTINUE_STMT) {
            loopHasNestedLoops = true;
        }
        if (currNode.type == NodeType::IDENTIFIER || currNode.type == NodeType::VAR_ASSIGN) {
            varFreq[currNode.name]++;
        }
        scanAST(currNode.left);
        scanAST(currNode.right);
        scanAST(currNode.extra);
        for (NodeIndex child : currNode.children) {
            scanAST(child);
        }
    };
    scanAST(node.right);
    scanAST(node.left);
    if (disableOptimizations) {
        loopHasCalls = true;
    }

    // Simple Loop Variable Pinning (e.g. while (i < limit)) - only if loop has no function calls and both are static ints
    const ASTNode& cond = ast.get(node.left);
    std::string pinnedCounter, pinnedLimit;
    VarLocation oldCounterLoc, oldLimitLoc;
    bool counterPinned = false, limitPinned = false;
    bool counterNewPin = false, limitNewPin = false;
    X64Reg counterPinReg = X64Reg::R12;
    X64Reg limitPinReg = X64Reg::R13;
    const X64Reg pinPool[] = {X64Reg::R12, X64Reg::R13, X64Reg::R14,
                              X64Reg::R15, X64Reg::RBX};
    auto findFreePinRegister = [&]() -> X64Reg {
        for (X64Reg reg : pinPool) {
            if (!regInUse[static_cast<int>(reg)] && !regPinned[static_cast<int>(reg)]) {
                return reg;
            }
        }
        return X64Reg::RSP;
    };

    if (!loopHasCalls) {
        // Detect i < limit or i > limit pattern for statically known integer operands
        if (cond.type == NodeType::BINARY_OP && (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT)) {
            const ASTNode& leftNode = ast.get(cond.left);
            const ASTNode& rightNode = ast.get(cond.right);

            if (leftNode.type == NodeType::IDENTIFIER && variables.count(leftNode.name) && knownIntVars.count(leftNode.name) > 0) {
                pinnedCounter = leftNode.name;
                VarLocation loc = variables[pinnedCounter];
                if (loc.isRegister && !loc.isXMMRegister && regPinned[static_cast<int>(loc.reg)]) {
                    oldCounterLoc = loc;
                    counterPinReg = loc.reg;
                    counterPinned = true;
                    counterNewPin = false;
                } else if (!loc.isRegister && !loc.isXMMRegister) {
                    X64Reg chosen = findFreePinRegister();
                    if (chosen != X64Reg::RSP) {
                        oldCounterLoc = loc;
                        VarLocation pinnedLoc = loc;
                        pinnedLoc.isRegister = true;
                        pinnedLoc.reg = chosen;
                        variables[pinnedCounter] = pinnedLoc;
                        counterPinned = true;
                        counterNewPin = true;
                        counterPinReg = chosen;
                        emitLoadDisp32(buf, chosen, X64Reg::RBP, oldCounterLoc.stackOffset);
                        regInUse[static_cast<int>(chosen)] = true;
                        regPinned[static_cast<int>(chosen)] = true;
                    }
                }
            }

            if (rightNode.type == NodeType::IDENTIFIER && variables.count(rightNode.name) && knownIntVars.count(rightNode.name) > 0 &&
                rightNode.name != pinnedCounter) {
                pinnedLimit = rightNode.name;
                VarLocation loc = variables[pinnedLimit];
                if (loc.isRegister && !loc.isXMMRegister && regPinned[static_cast<int>(loc.reg)]) {
                    oldLimitLoc = loc;
                    limitPinReg = loc.reg;
                    limitPinned = true;
                    limitNewPin = false;
                } else if (!loc.isRegister && !loc.isXMMRegister) {
                    X64Reg chosen = findFreePinRegister();
                    if (chosen != X64Reg::RSP) {
                        oldLimitLoc = loc;
                        VarLocation pinnedLoc = loc;
                        pinnedLoc.isRegister = true;
                        pinnedLoc.reg = chosen;
                        variables[pinnedLimit] = pinnedLoc;
                        limitPinned = true;
                        limitNewPin = true;
                        limitPinReg = chosen;
                        emitLoadDisp32(buf, chosen, X64Reg::RBP, oldLimitLoc.stackOffset);
                        regInUse[static_cast<int>(chosen)] = true;
                        regPinned[static_cast<int>(chosen)] = true;
                    }
                }
            }
        }
    }

    varFreq.erase(pinnedCounter);
    varFreq.erase(pinnedLimit);
    
    auto pinScore = [&](const std::string& name, int freq) {
        bool container = knownArrayVars.count(name) || knownIntArrayVars.count(name) ||
                         knownMapVars.count(name) || knownStringVars.count(name);
        return freq * (container ? 4 : 1);
    };
    std::vector<std::pair<std::string, int>> sortedVars(varFreq.begin(), varFreq.end());
    std::sort(sortedVars.begin(), sortedVars.end(), [&](const auto& a, const auto& b) {
        int sa = pinScore(a.first, a.second);
        int sb = pinScore(b.first, b.second);
        if (sa != sb) return sa > sb;
        return a.first < b.first;
    });
    
    X64Reg pinRegs[] = {X64Reg::R14, X64Reg::R15, X64Reg::RBX};
    struct PinnedVar { std::string name; VarLocation oldLoc; X64Reg reg; };
    std::vector<PinnedVar> dynamicPins;
    
    if (!loopHasCalls) {
        const size_t maxDynamicPins = loopHasNestedLoops ? 1u : 5u;
        for (const auto& pair : sortedVars) {
            if (dynamicPins.size() >= maxDynamicPins) break;
            const std::string& varName = pair.first;
            if (!variables.count(varName) || variables[varName].isRegister ||
                variables[varName].isXMMRegister || knownFloatVars.count(varName)) {
                continue;
            }
            X64Reg targetReg = findFreePinRegister();
            if (targetReg == X64Reg::RSP) break;
            PinnedVar pv = {varName, variables[varName], targetReg};
            dynamicPins.push_back(pv);

            VarLocation newLoc = pv.oldLoc;
            newLoc.isRegister = true;
            newLoc.reg = targetReg;
            variables[varName] = newLoc;
            regInUse[static_cast<int>(targetReg)] = true;
            regPinned[static_cast<int>(targetReg)] = true;
            emitLoadDisp32(buf, targetReg, X64Reg::RBP, pv.oldLoc.stackOffset);
        }
    }

    // XMM Register Pinning for float variables (only if loop contains no function calls)
    struct XMMPinnedVar { std::string name; VarLocation oldLoc; X64Reg xmmReg; };
    std::vector<XMMPinnedVar> xmmPins;

    if (!loopHasCalls && !loopHasInlinePushCall) {
        for (const auto& pair : sortedVars) {
            const std::string& varName = pair.first;
            if (variables.count(varName) && !variables[varName].isRegister &&
                !variables[varName].isXMMRegister && knownFloatVars.count(varName) > 0) {
                
                X64Reg xmmTarget = X64Reg::XMM0;
                if (!allocateXMMReg(xmmTarget)) break;

                XMMPinnedVar xpv = {varName, variables[varName], xmmTarget};
                xmmPins.push_back(xpv);

                VarLocation newLoc = xpv.oldLoc;
                newLoc.isXMMRegister = true;
                newLoc.isRegister = false;
                newLoc.reg = xmmTarget;
                variables[varName] = newLoc;

                int32_t offset = xpv.oldLoc.stackOffset;
                uint8_t xmmIdx = static_cast<uint8_t>(xmmTarget) - static_cast<uint8_t>(X64Reg::XMM0);

                // movsd xmmN, [rbp + offset]
                buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                buf.emit8(0x85 | (xmmIdx << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            }
        }
    }

    bool packedFloatCandidate = false;
    std::string packedFloatVarName;
    uint64_t packedFloatConstBits = 0;
    if (counterPinned && limitPinned && !loopHasCalls && !loopHasNestedLoops &&
        !loopHasInlinePushCall && !disableOptimizations && allowFloatReassociation &&
        xmmPins.size() == 1 &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& lc = ast.get(cond.left);
        const ASTNode& rc = ast.get(cond.right);
        const ASTNode& bodyNode = ast.get(node.right);
        bool condShape = lc.type == NodeType::IDENTIFIER && rc.type == NodeType::IDENTIFIER &&
            knownIntVars.count(lc.name) > 0 && knownIntVars.count(rc.name) > 0 &&
            variables.count(lc.name) && variables[lc.name].isRegister &&
            variables.count(rc.name) && variables[rc.name].isRegister;
        if (condShape && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            std::string floatVar;
            bool foundCounter = false;
            bool foundFloat = false;
            uint64_t floatBits = 0;
            for (NodeIndex ch : bodyNode.children) {
                const ASTNode& stmt = ast.get(ch);
                if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) continue;
                const ASTNode& rhs = ast.get(stmt.left);
                if (rhs.type != NodeType::BINARY_OP || rhs.binaryOp != BinaryOp::ADD) continue;
                if (stmt.name == pinnedCounter) {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    auto isOne = [&](const ASTNode& n) {
                        return n.type == NodeType::LITERAL_INT &&
                               std::get<int64_t>(n.literal.data) == 1;
                    };
                    if ((a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                        (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a))) {
                        foundCounter = true;
                    }
                } else {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    if (a.type == NodeType::IDENTIFIER && a.name == stmt.name &&
                        b.type == NodeType::LITERAL_FLOAT && knownFloatVars.count(stmt.name) > 0) {
                        floatVar = stmt.name;
                        double cv = std::get<double>(b.literal.data);
                        std::memcpy(&floatBits, &cv, sizeof(floatBits));
                        foundFloat = true;
                    }
                }
            }
            if (foundCounter && foundFloat && !floatVar.empty() &&
                xmmPins.front().name == floatVar) {
                packedFloatCandidate = true;
                packedFloatVarName = floatVar;
                packedFloatConstBits = floatBits;
            }
        }
    }

    // Float Constant Hoisting - scan loop body for accumulator patterns
    // Detects `var = var + <float_literal>` and hoists the constant to an XMM register
    auto prevHoistedConstants = hoistedFloatConstants;
    hoistedFloatConstants.clear();
    if (!loopHasCalls && !loopHasInlinePushCall && node.right != INVALID_NODE) {
        std::function<void(NodeIndex)> scanConstants = [&](NodeIndex scanIdx) {
            if (scanIdx == INVALID_NODE) return;
            const ASTNode& scanNode = ast.get(scanIdx);
            
            if (scanNode.type == NodeType::VAR_ASSIGN && scanNode.left != INVALID_NODE) {
                const ASTNode& expr = ast.get(scanNode.left);
                if (expr.type == NodeType::BINARY_OP &&
                    (expr.binaryOp == BinaryOp::ADD || expr.binaryOp == BinaryOp::SUB ||
                     expr.binaryOp == BinaryOp::MUL || expr.binaryOp == BinaryOp::DIV)) {
                    const ASTNode& lOp = ast.get(expr.left);
                    const ASTNode& rOp = ast.get(expr.right);
                    if (lOp.type == NodeType::IDENTIFIER && lOp.name == scanNode.name &&
                        rOp.type == NodeType::LITERAL_FLOAT) {
                        double constVal = std::get<double>(rOp.literal.data);
                        uint64_t bits;
                        std::memcpy(&bits, &constVal, sizeof(bits));
                        std::string key = nevaarize::formatDecimal(bits);
                        
                        if (hoistedFloatConstants.find(key) == hoistedFloatConstants.end()) {
                            X64Reg constXMM = X64Reg::XMM0;
                            if (allocateXMMReg(constXMM)) {
                                hoistedFloatConstants[key] = constXMM;
                                uint8_t xmmIdx = static_cast<uint8_t>(constXMM) - static_cast<uint8_t>(X64Reg::XMM0);

                                // Load constant bits into RAX, then movq xmmN, rax
                                buf.emit8(0x48); buf.emit8(0xB8);
                                buf.emit64(bits);
                                // movq xmmN, rax
                                buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                                buf.emit8(0xC0 | (xmmIdx << 3));
                            }
                        }
                    }
                }
            }
            
            // Recurse into block children
            for (NodeIndex child : scanNode.children) {
                scanConstants(child);
            }
            scanConstants(scanNode.left);
            scanConstants(scanNode.right);
        };
        scanConstants(node.right);
    }

    struct PackedFloatState {
        bool active = false;
        std::string varName;
        X64Reg primaryXMM = X64Reg::XMM0;
        X64Reg constXMM = X64Reg::XMM0;
        std::vector<X64Reg> pairs;
    };
    PackedFloatState packedFloat;
    if (packedFloatCandidate) {
        std::string key = nevaarize::formatDecimal(packedFloatConstBits);
        auto hcIt = hoistedFloatConstants.find(key);
        if (hcIt != hoistedFloatConstants.end() && hcIt->second != X64Reg::XMM0) {
            packedFloat.active = true;
            packedFloat.varName = packedFloatVarName;
            packedFloat.primaryXMM = xmmPins.front().xmmReg;
            packedFloat.constXMM = hcIt->second;
            uint8_t cIdx = static_cast<uint8_t>(packedFloat.constXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            // Broadcast scalar constant into both packed lanes.
            buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x6C);
            buf.emit8(0xC0 | (cIdx << 3) | cIdx);
            for (int s = 0; s < 4; ++s) {
                X64Reg pairXMM = X64Reg::XMM0;
                if (!allocateXMMReg(pairXMM)) break;
                packedFloat.pairs.push_back(pairXMM);
                uint8_t pIdx = static_cast<uint8_t>(pairXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0xEF);
                buf.emit8(0xC0 | (pIdx << 3) | pIdx);
            }
            if (packedFloat.pairs.empty()) packedFloat.active = false;
        }
    }

    // Multi-accumulator state for breaking float dependency chains.
    // Must be initialized once before the loop entry; re-zeroing inside the loop loses prior sums.
    struct ShadowAccum { std::string varName; X64Reg primaryXMM; std::vector<X64Reg> shadows; };
    std::vector<ShadowAccum> shadowAccums;
    bool pinnedCondShape = false;
    if (cond.type == NodeType::BINARY_OP &&
        (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT ||
         cond.binaryOp == BinaryOp::LTE || cond.binaryOp == BinaryOp::GTE)) {
        const ASTNode& lc = ast.get(cond.left);
        const ASTNode& rc = ast.get(cond.right);
        pinnedCondShape =
            lc.type == NodeType::IDENTIFIER && rc.type == NodeType::IDENTIFIER &&
            knownIntVars.count(lc.name) > 0 && knownIntVars.count(rc.name) > 0 &&
            variables.count(lc.name) && variables[lc.name].isRegister &&
            variables.count(rc.name) && variables[rc.name].isRegister;
    }
    if (pinnedCondShape && counterPinned && limitPinned && !loopHasNestedLoops &&
        allowFloatReassociation && !packedFloat.active) {
        for (const auto& xpv : xmmPins) {
            if (!isPureAdditiveFloatAccum(ast, node.right, xpv.name)) continue;
            ShadowAccum sa;
            sa.varName = xpv.name;
            sa.primaryXMM = xpv.xmmReg;
            for (int s = 0; s < 4; ++s) {
                X64Reg shadowXMM = X64Reg::XMM0;
                if (!allocateXMMReg(shadowXMM)) break;
                sa.shadows.push_back(shadowXMM);
                uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x57);
                buf.emit8(0xC0 | (sIdx << 3) | sIdx);
            }
            shadowAccums.push_back(std::move(sa));
        }
    }

    auto selectAccumulatorRegs = [&](int iterationIndex) {
        for (const auto& sa : shadowAccums) {
            auto it = variables.find(sa.varName);
            if (it == variables.end() || !it->second.isXMMRegister) continue;
            size_t chainCount = 1 + sa.shadows.size();
            size_t chain = static_cast<size_t>(iterationIndex) % chainCount;
            it->second.reg = (chain == 0) ? sa.primaryXMM : sa.shadows[chain - 1];
        }
    };

    auto emitSyncPinnedVars = [&]() {
        if (counterPinned) {
            emitStoreDisp32(buf, X64Reg::RBP, oldCounterLoc.stackOffset, counterPinReg);
        }
        if (limitPinned) {
            emitStoreDisp32(buf, X64Reg::RBP, oldLimitLoc.stackOffset, limitPinReg);
        }
        for (const auto& pv : dynamicPins) {
            emitStoreDisp32(buf, X64Reg::RBP, pv.oldLoc.stackOffset, pv.reg);
        }
        for (const auto& xpv : xmmPins) {
            uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
            buf.emit8(0x85 | (xmmIdx << 3));
            buf.emit32(static_cast<uint32_t>(xpv.oldLoc.stackOffset));
        }
    };

    std::function<void()> previousPinnedSync = activePinnedSync;
    activePinnedSync = emitSyncPinnedVars;

    bool fastArrayPushLoop = false;
    bool fastArrayPushExprLoop = false;
    bool fastArrayPushLiteral = false;
    int64_t fastArrayPushLiteralValue = 0;
    bool fastArrayPushFitsI32 = false;
    NodeIndex fastArrayPushArg = INVALID_NODE;
    VarLocation fastPushRecvLoc{};
    std::function<bool(NodeIndex)> exprGuaranteedI32 = [&](NodeIndex rootIdx) -> bool {
        if (rootIdx == INVALID_NODE) return false;
        const ASTNode& en = ast.get(rootIdx);
        if (en.type == NodeType::LITERAL_INT) {
            int64_t v = std::get<int64_t>(en.literal.data);
            return v >= INT32_MIN && v <= INT32_MAX;
        }
        if (en.type == NodeType::BINARY_OP && en.binaryOp == BinaryOp::MOD &&
            en.right != INVALID_NODE) {
            const ASTNode& rhs = ast.get(en.right);
            if (rhs.type == NodeType::LITERAL_INT) {
                int64_t d = std::get<int64_t>(rhs.literal.data);
                return d > 0 && d <= INT32_MAX && isStaticInt(ast, en.left);
            }
        }
        return false;
    };
    auto astContainsCall = [&](NodeIndex rootIdx) {
        if (rootIdx == INVALID_NODE) return false;
        std::vector<NodeIndex> stack{rootIdx};
        while (!stack.empty()) {
            NodeIndex cur = stack.back();
            stack.pop_back();
            if (cur == INVALID_NODE) continue;
            const ASTNode& cn = ast.get(cur);
            if (cn.type == NodeType::CALL) return true;
            if (cn.left != INVALID_NODE) stack.push_back(cn.left);
            if (cn.right != INVALID_NODE) stack.push_back(cn.right);
            if (cn.extra != INVALID_NODE) stack.push_back(cn.extra);
            for (NodeIndex child : cn.children) stack.push_back(child);
        }
        return false;
    };
    if (counterPinned && limitPinned && !loopHasNestedLoops && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        if (condPinnedInts) {
            const ASTNode& bodyNode = ast.get(node.right);
            if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                NodeIndex pushIdx = INVALID_NODE;
                NodeIndex incIdx = INVALID_NODE;
                size_t pushPos = 0;
                size_t incPos = 0;
                for (size_t childPos = 0; childPos < bodyNode.children.size(); ++childPos) {
                    NodeIndex ch = bodyNode.children[childPos];
                    const ASTNode& cn = ast.get(ch);
                    if (cn.type == NodeType::VAR_ASSIGN && cn.name == pinnedCounter) {
                        incIdx = ch;
                        incPos = childPos;
                    } else if (cn.type == NodeType::EXPR_STMT && cn.left != INVALID_NODE) {
                        const ASTNode& maybeCall = ast.get(cn.left);
                        if (maybeCall.type == NodeType::CALL) {
                            pushIdx = ch;
                            pushPos = childPos;
                        }
                    }
                }
                bool incOk = false;
                if (incIdx != INVALID_NODE) {
                    const ASTNode& incNode = ast.get(incIdx);
                    if (incNode.left != INVALID_NODE) {
                        const ASTNode& rhs = ast.get(incNode.left);
                        if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                            const ASTNode& a = ast.get(rhs.left);
                            const ASTNode& b = ast.get(rhs.right);
                            auto isOne = [&](const ASTNode& n) {
                                return n.type == NodeType::LITERAL_INT &&
                                       std::get<int64_t>(n.literal.data) == 1;
                            };
                            incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                    (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                        }
                    }
                }
                if (incOk && pushIdx != INVALID_NODE && pushIdx != incIdx && pushPos < incPos) {
                    const ASTNode& stmtNode = ast.get(pushIdx);
                    const ASTNode& callNode = ast.get(stmtNode.left);
                    if (callNode.left != INVALID_NODE && callNode.children.size() == 1) {
                        const ASTNode& calleeNode = ast.get(callNode.left);
                        if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.name == "push" &&
                            calleeNode.left != INVALID_NODE) {
                            const ASTNode& recvNode = ast.get(calleeNode.left);
                            const ASTNode& argNode = ast.get(callNode.children[0]);
                            if (recvNode.type == NodeType::IDENTIFIER && variables.count(recvNode.name) &&
                                !variables[recvNode.name].isXMMRegister &&
                                recvNode.name != pinnedCounter) {
                                const X64Reg scratchCheck[] = {
                                    X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RDI,
                                    X64Reg::R8, X64Reg::R9, X64Reg::R10
                                };
                                bool scratchFree = true;
                                for (X64Reg r : scratchCheck) {
                                    if (regInUse[static_cast<int>(r)]) {
                                        scratchFree = false;
                                        break;
                                    }
                                }
                                bool canonicalArg = argNode.type == NodeType::IDENTIFIER &&
                                                    argNode.name == pinnedCounter;
                                if (scratchFree && canonicalArg) {
                                    fastArrayPushLoop = true;
                                    fastPushRecvLoc = variables[recvNode.name];
                                } else if (scratchFree && !canonicalArg &&
                                           isStaticInt(ast, callNode.children[0]) &&
                                           !astContainsCall(callNode.children[0])) {
                                    fastArrayPushExprLoop = true;
                                    fastPushRecvLoc = variables[recvNode.name];
                                    fastArrayPushArg = callNode.children[0];
                                    fastArrayPushFitsI32 = exprGuaranteedI32(callNode.children[0]);
                                    if (argNode.type == NodeType::LITERAL_INT) {
                                        int64_t lv = std::get<int64_t>(argNode.literal.data);
                                        if (lv >= INT32_MIN && lv <= INT32_MAX) {
                                            fastArrayPushLiteral = true;
                                            fastArrayPushLiteralValue = lv;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastArraySumLoop = false;
    std::string fastArraySumAccName;
    std::string fastArraySumArrName;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        if (condPinnedInts) {
            const ASTNode& bodyNode = ast.get(node.right);
            if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                const ASTNode& incNode = ast.get(bodyNode.children[1]);
                bool incOk = false;
                if (incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                    incNode.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(incNode.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT &&
                                   std::get<int64_t>(n.literal.data) == 1;
                        };
                        incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                const ASTNode& stmt = ast.get(bodyNode.children[0]);
                if (incOk && stmt.type == NodeType::VAR_ASSIGN && stmt.left != INVALID_NODE &&
                    stmt.name != pinnedCounter &&
                    variables.count(stmt.name) && !variables[stmt.name].isXMMRegister) {
                    const ASTNode& rhs = ast.get(stmt.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        NodeIndex other = INVALID_NODE;
                        const ASTNode& l = ast.get(rhs.left);
                        const ASTNode& r = ast.get(rhs.right);
                        if (l.type == NodeType::IDENTIFIER && l.name == stmt.name) other = rhs.right;
                        else if (r.type == NodeType::IDENTIFIER && r.name == stmt.name) other = rhs.left;
                        if (other != INVALID_NODE && ast.get(other).type == NodeType::INDEX_ACCESS &&
                            ast.get(other).left != INVALID_NODE && ast.get(other).right != INVALID_NODE) {
                            const ASTNode& idxTarget = ast.get(other);
                            const ASTNode& arrNode = ast.get(idxTarget.left);
                            const ASTNode& keyNode = ast.get(idxTarget.right);
                            if (arrNode.type == NodeType::IDENTIFIER && variables.count(arrNode.name) &&
                                !variables[arrNode.name].isXMMRegister &&
                                keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter &&
                                arrNode.name != stmt.name && arrNode.name != pinnedCounter &&
                                arrNode.name != pinnedLimit) {
                                fastArraySumLoop = true;
                                fastArraySumAccName = stmt.name;
                                fastArraySumArrName = arrNode.name;
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastStringSumLoop = false;
    std::string fastStringSumAccName;
    std::string fastStringSumArgName;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        if (condPinnedInts) {
            const ASTNode& bodyNode = ast.get(node.right);
            if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                const ASTNode& incNode = ast.get(bodyNode.children[1]);
                bool incOk = false;
                if (incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                    incNode.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(incNode.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT &&
                                   std::get<int64_t>(n.literal.data) == 1;
                        };
                        incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                const ASTNode& stmt = ast.get(bodyNode.children[0]);
                if (incOk && stmt.type == NodeType::VAR_ASSIGN && stmt.left != INVALID_NODE &&
                    stmt.name != pinnedCounter && variables.count(stmt.name) &&
                    !variables[stmt.name].isXMMRegister) {
                    const ASTNode& rhs = ast.get(stmt.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        NodeIndex other = INVALID_NODE;
                        const ASTNode& l = ast.get(rhs.left);
                        const ASTNode& r = ast.get(rhs.right);
                        if (l.type == NodeType::IDENTIFIER && l.name == stmt.name) other = rhs.right;
                        else if (r.type == NodeType::IDENTIFIER && r.name == stmt.name) other = rhs.left;
                        if (other != INVALID_NODE && ast.get(other).type == NodeType::CALL &&
                            ast.get(other).left != INVALID_NODE) {
                            const ASTNode& callNode = ast.get(other);
                            const ASTNode& calleeNode = ast.get(callNode.left);
                            if (calleeNode.type == NodeType::MEMBER_ACCESS &&
                                (calleeNode.name == "charCodeAt" || calleeNode.name == "CharCodeAt") &&
                                calleeNode.left != INVALID_NODE && callNode.children.size() >= 2) {
                                const ASTNode& aliasNode = ast.get(calleeNode.left);
                                const ASTNode& argNameNode = ast.get(callNode.children[0]);
                                const ASTNode& idxNode = ast.get(callNode.children[1]);
                                auto aliasIt = aliasNode.type == NodeType::IDENTIFIER ? stdlibAliases.find(aliasNode.name) : stdlibAliases.end();
                                if (aliasIt != stdlibAliases.end() && aliasIt->second == "string" &&
                                    argNameNode.type == NodeType::IDENTIFIER && variables.count(argNameNode.name) &&
                                    !variables[argNameNode.name].isXMMRegister &&
                                    idxNode.type == NodeType::IDENTIFIER && idxNode.name == pinnedCounter &&
                                    argNameNode.name != stmt.name) {
                                    fastStringSumLoop = true;
                                    fastStringSumAccName = stmt.name;
                                    fastStringSumArgName = argNameNode.name;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastKnapsackLoop = false;
    std::string fastKnapsackArrName;
    std::string fastKnapsackWeightName;
    std::string fastKnapsackValueName;
    std::string fastKnapsackCandName;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !loopHasCalls && !disableOptimizations) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::GT &&
            cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit;
        const ASTNode& bodyNode = node.right != INVALID_NODE ? ast.get(node.right) : ASTNode();
        if (condPinnedInts && node.right != INVALID_NODE &&
            bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 3) {
            const ASTNode& candStmt = ast.get(bodyNode.children[0]);
            const ASTNode& ifStmt = ast.get(bodyNode.children[1]);
            const ASTNode& decStmt = ast.get(bodyNode.children[2]);
            bool candOk = false;
            std::string dpName, weightName, valueName, candName;
            if (candStmt.type == NodeType::VAR_ASSIGN && candStmt.left != INVALID_NODE && !candStmt.name.empty()) {
                candName = candStmt.name;
                const ASTNode& rhs = ast.get(candStmt.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD &&
                    rhs.left != INVALID_NODE && rhs.right != INVALID_NODE) {
                    NodeIndex idxExpr = INVALID_NODE;
                    std::string valName;
                    const ASTNode& l = ast.get(rhs.left);
                    const ASTNode& r = ast.get(rhs.right);
                    if (l.type == NodeType::INDEX_ACCESS && r.type == NodeType::IDENTIFIER) {
                        idxExpr = rhs.left; valName = r.name;
                    } else if (r.type == NodeType::INDEX_ACCESS && l.type == NodeType::IDENTIFIER) {
                        idxExpr = rhs.right; valName = l.name;
                    }
                    if (idxExpr != INVALID_NODE) {
                        const ASTNode& idxNode = ast.get(idxExpr);
                        if (idxNode.left != INVALID_NODE && idxNode.right != INVALID_NODE) {
                            const ASTNode& arrNode = ast.get(idxNode.left);
                            const ASTNode& subNode = ast.get(idxNode.right);
                            if (arrNode.type == NodeType::IDENTIFIER &&
                                subNode.type == NodeType::BINARY_OP && subNode.binaryOp == BinaryOp::SUB &&
                                subNode.left != INVALID_NODE && subNode.right != INVALID_NODE) {
                                const ASTNode& sl = ast.get(subNode.left);
                                const ASTNode& sr = ast.get(subNode.right);
                                if (sl.type == NodeType::IDENTIFIER && sl.name == pinnedCounter &&
                                    sr.type == NodeType::IDENTIFIER && variables.count(sr.name) &&
                                    variables.count(valName) && variables.count(arrNode.name) &&
                                    knownIntArrayVars.count(arrNode.name) > 0 &&
                                    candName != arrNode.name && candName != pinnedCounter &&
                                    candName != pinnedLimit) {
                                    dpName = arrNode.name;
                                    weightName = sr.name;
                                    valueName = valName;
                                    candOk = true;
                                }
                            }
                        }
                    }
                }
            }
            bool ifOk = false;
            if (candOk && ifStmt.type == NodeType::IF_STMT && ifStmt.left != INVALID_NODE &&
                ifStmt.right != INVALID_NODE && ifStmt.extra == INVALID_NODE) {
                const ASTNode& condNode = ast.get(ifStmt.left);
                if (condNode.type == NodeType::BINARY_OP && condNode.binaryOp == BinaryOp::GT &&
                    condNode.left != INVALID_NODE && condNode.right != INVALID_NODE) {
                    const ASTNode& gl = ast.get(condNode.left);
                    const ASTNode& gr = ast.get(condNode.right);
                    bool condShape = false;
                    if (gl.type == NodeType::IDENTIFIER && gl.name == candName &&
                        gr.type == NodeType::INDEX_ACCESS && gr.left != INVALID_NODE && gr.right != INVALID_NODE) {
                        const ASTNode& arrNode = ast.get(gr.left);
                        const ASTNode& keyNode = ast.get(gr.right);
                        condShape = arrNode.type == NodeType::IDENTIFIER && arrNode.name == dpName &&
                            keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter;
                    } else if (gr.type == NodeType::IDENTIFIER && gr.name == candName &&
                               gl.type == NodeType::INDEX_ACCESS && gl.left != INVALID_NODE && gl.right != INVALID_NODE) {
                        const ASTNode& arrNode = ast.get(gl.left);
                        const ASTNode& keyNode = ast.get(gl.right);
                        condShape = arrNode.type == NodeType::IDENTIFIER && arrNode.name == dpName &&
                            keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter;
                    }
                    if (condShape) {
                        NodeIndex thenIdx = ifStmt.right;
                        const ASTNode* thenPtr = &ast.get(thenIdx);
                        if (thenPtr->type == NodeType::BLOCK) {
                            if (thenPtr->children.size() != 1) thenPtr = nullptr;
                            else thenPtr = &ast.get(thenPtr->children[0]);
                        }
                        if (thenPtr && thenPtr->type == NodeType::INDEX_ASSIGN && thenPtr->left != INVALID_NODE &&
                            thenPtr->right != INVALID_NODE && thenPtr->extra != INVALID_NODE) {
                            const ASTNode& tarr = ast.get(thenPtr->left);
                            const ASTNode& tkey = ast.get(thenPtr->right);
                            const ASTNode& tval = ast.get(thenPtr->extra);
                            ifOk = tarr.type == NodeType::IDENTIFIER && tarr.name == dpName &&
                                tkey.type == NodeType::IDENTIFIER && tkey.name == pinnedCounter &&
                                tval.type == NodeType::IDENTIFIER && tval.name == candName;
                        }
                    }
                }
            }
            bool decOk = false;
            if (ifOk && decStmt.type == NodeType::VAR_ASSIGN && decStmt.name == pinnedCounter &&
                decStmt.left != INVALID_NODE) {
                const ASTNode& rhs = ast.get(decStmt.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::SUB &&
                    rhs.left != INVALID_NODE && rhs.right != INVALID_NODE) {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    if (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter &&
                        b.type == NodeType::LITERAL_INT && std::get<int64_t>(b.literal.data) == 1) {
                        decOk = true;
                    }
                }
            }
            if (decOk) {
                fastKnapsackLoop = true;
                fastKnapsackArrName = dpName;
                fastKnapsackWeightName = weightName;
                fastKnapsackValueName = valueName;
                fastKnapsackCandName = candName;
            }
        }
    }

    bool fastStencil3Loop = false;
    std::string fastStencilSrcName;
    std::string fastStencilDstName;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            const ASTNode& storeNode = ast.get(bodyNode.children[0]);
            const ASTNode& incNode = ast.get(bodyNode.children[1]);
            bool incOk = false;
            if (incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                incNode.left != INVALID_NODE) {
                const ASTNode& rhs = ast.get(incNode.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD &&
                    rhs.left != INVALID_NODE && rhs.right != INVALID_NODE) {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    auto isOne = [&](const ASTNode& n) {
                        return n.type == NodeType::LITERAL_INT &&
                               std::get<int64_t>(n.literal.data) == 1;
                    };
                    incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                            (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                }
            }
            if (incOk && storeNode.type == NodeType::INDEX_ASSIGN &&
                storeNode.left != INVALID_NODE && storeNode.right != INVALID_NODE &&
                storeNode.extra != INVALID_NODE) {
                const ASTNode& dstNode = ast.get(storeNode.left);
                const ASTNode& keyNode = ast.get(storeNode.right);
                if (dstNode.type == NodeType::IDENTIFIER && variables.count(dstNode.name) &&
                    !variables[dstNode.name].isXMMRegister &&
                    knownIntArrayVars.count(dstNode.name) > 0 &&
                    keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter) {
                    struct StencilTerm { std::string arr; int offset; };
                    std::vector<StencilTerm> terms;
                    bool parseOk = true;
                    std::function<void(NodeIndex)> collectTerms = [&](NodeIndex idx) {
                        if (!parseOk || idx == INVALID_NODE) { parseOk = false; return; }
                        const ASTNode& n = ast.get(idx);
                        if (n.type == NodeType::BINARY_OP && n.binaryOp == BinaryOp::ADD) {
                            collectTerms(n.left);
                            collectTerms(n.right);
                            return;
                        }
                        if (n.type != NodeType::INDEX_ACCESS || n.left == INVALID_NODE || n.right == INVALID_NODE) {
                            parseOk = false;
                            return;
                        }
                        const ASTNode& arrNode = ast.get(n.left);
                        if (arrNode.type != NodeType::IDENTIFIER) { parseOk = false; return; }
                        const ASTNode& offNode = ast.get(n.right);
                        int off = 99;
                        if (offNode.type == NodeType::IDENTIFIER && offNode.name == pinnedCounter) {
                            off = 0;
                        } else if (offNode.type == NodeType::BINARY_OP &&
                                   (offNode.binaryOp == BinaryOp::ADD || offNode.binaryOp == BinaryOp::SUB) &&
                                   offNode.left != INVALID_NODE && offNode.right != INVALID_NODE) {
                            const ASTNode& l = ast.get(offNode.left);
                            const ASTNode& r = ast.get(offNode.right);
                            if (l.type == NodeType::IDENTIFIER && l.name == pinnedCounter &&
                                r.type == NodeType::LITERAL_INT) {
                                int64_t v = std::get<int64_t>(r.literal.data);
                                off = offNode.binaryOp == BinaryOp::ADD ? static_cast<int>(v) : -static_cast<int>(v);
                            } else if (offNode.binaryOp == BinaryOp::ADD &&
                                       r.type == NodeType::IDENTIFIER && r.name == pinnedCounter &&
                                       l.type == NodeType::LITERAL_INT) {
                                off = static_cast<int>(std::get<int64_t>(l.literal.data));
                            }
                        }
                        if (off != -1 && off != 0 && off != 1) { parseOk = false; return; }
                        terms.push_back({arrNode.name, off});
                    };
                    collectTerms(storeNode.extra);
                    if (parseOk && terms.size() == 3 && terms[0].arr == terms[1].arr &&
                        terms[1].arr == terms[2].arr && terms[0].arr != dstNode.name) {
                        const std::string& srcName = terms[0].arr;
                        if (variables.count(srcName) && !variables[srcName].isXMMRegister &&
                            knownIntArrayVars.count(srcName) > 0) {
                            int mask = 0;
                            bool offsOk = true;
                            for (const auto& t : terms) {
                                int bit = t.offset + 1;
                                if (mask & (1 << bit)) { offsOk = false; break; }
                                mask |= (1 << bit);
                            }
                            if (offsOk && mask == 7) {
                                fastStencil3Loop = true;
                                fastStencilSrcName = srcName;
                                fastStencilDstName = dstNode.name;
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastStrideArrayFillLoop = false;
    std::string fastStrideArrName;
    std::string fastStrideStepName;
    bool fastStrideStepIsLiteral = false;
    bool fastStrideFillCounter = false;
    bool fastStrideLinearFill = false;
    std::string fastStrideLinearBase;
    int64_t fastStrideLinearAdd = 0;
    int64_t fastStrideStepValue = 0;
    int64_t fastStrideFillValue = 0;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            const ASTNode& storeNode = ast.get(bodyNode.children[0]);
            const ASTNode& incNode = ast.get(bodyNode.children[1]);
            if (storeNode.type == NodeType::INDEX_ASSIGN && storeNode.left != INVALID_NODE &&
                storeNode.right != INVALID_NODE && storeNode.extra != INVALID_NODE &&
                incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                incNode.left != INVALID_NODE) {
                const ASTNode& arrNode = ast.get(storeNode.left);
                const ASTNode& keyNode = ast.get(storeNode.right);
                const ASTNode& valNode = ast.get(storeNode.extra);
                const ASTNode& incRhs = ast.get(incNode.left);
                if (arrNode.type == NodeType::IDENTIFIER && variables.count(arrNode.name) &&
                    !variables[arrNode.name].isXMMRegister &&
                    knownArrayVars.count(arrNode.name) > 0 &&
                    keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter &&
                    incRhs.type == NodeType::BINARY_OP && incRhs.binaryOp == BinaryOp::ADD &&
                    incRhs.left != INVALID_NODE && incRhs.right != INVALID_NODE) {
                    bool counterMode = valNode.type == NodeType::IDENTIFIER && valNode.name == pinnedCounter &&
                        knownIntArrayVars.count(arrNode.name) > 0;
                    bool linearMode = false;
                    std::string linearBase;
                    int64_t linearAdd = 0;
                    if (valNode.type == NodeType::BINARY_OP && valNode.binaryOp == BinaryOp::ADD &&
                        valNode.left != INVALID_NODE && valNode.right != INVALID_NODE &&
                        ast.get(valNode.left).type == NodeType::BINARY_OP &&
                        ast.get(valNode.left).binaryOp == BinaryOp::MUL &&
                        ast.get(valNode.right).type == NodeType::LITERAL_INT) {
                        const ASTNode& mulNode = ast.get(valNode.left);
                        if (mulNode.left != INVALID_NODE && mulNode.right != INVALID_NODE) {
                            const ASTNode& ml = ast.get(mulNode.left);
                            const ASTNode& mr = ast.get(mulNode.right);
                            const ASTNode* baseNode = nullptr;
                            bool jLeft = ml.type == NodeType::IDENTIFIER && ml.name == pinnedCounter;
                            bool jRight = mr.type == NodeType::IDENTIFIER && mr.name == pinnedCounter;
                            if (jLeft && mr.type == NodeType::IDENTIFIER && knownIntVars.count(mr.name) > 0)
                                baseNode = &mr;
                            else if (jRight && ml.type == NodeType::IDENTIFIER && knownIntVars.count(ml.name) > 0)
                                baseNode = &ml;
                            if (baseNode) {
                                linearMode = true;
                                linearBase = baseNode->name;
                                linearAdd = std::get<int64_t>(ast.get(valNode.right).literal.data);
                            }
                        }
                    }
                    bool fillLiteral = valNode.type == NodeType::LITERAL_INT;
                    int64_t fillVal = fillLiteral ? std::get<int64_t>(valNode.literal.data) : 1;
                    if (linearMode || counterMode || (fillLiteral && fillVal >= INT32_MIN && fillVal <= INT32_MAX)) {
                        const ASTNode& a = ast.get(incRhs.left);
                        const ASTNode& b = ast.get(incRhs.right);
                        NodeIndex stepIdx = INVALID_NODE;
                        if (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter) stepIdx = incRhs.right;
                        else if (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter) stepIdx = incRhs.left;
                        if (stepIdx != INVALID_NODE) {
                            const ASTNode& stepNode = ast.get(stepIdx);
                            bool ok = false;
                            if (stepNode.type == NodeType::LITERAL_INT) {
                                fastStrideStepIsLiteral = true;
                                fastStrideStepValue = std::get<int64_t>(stepNode.literal.data);
                                ok = fastStrideStepValue > 0;
                            } else if (stepNode.type == NodeType::IDENTIFIER &&
                                       variables.count(stepNode.name) &&
                                       knownIntVars.count(stepNode.name) > 0 &&
                                       !variables[stepNode.name].isXMMRegister &&
                                       stepNode.name != pinnedCounter &&
                                       stepNode.name != pinnedLimit) {
                                fastStrideStepName = stepNode.name;
                                ok = true;
                            }
                            if (ok) {
                                fastStrideArrayFillLoop = true;
                                fastStrideArrName = arrNode.name;
                                fastStrideFillValue = fillVal;
                                fastStrideFillCounter = counterMode;
                                fastStrideLinearFill = linearMode;
                                fastStrideLinearBase = linearBase;
                                fastStrideLinearAdd = linearAdd;
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastStringHashLoop = false;
    std::string fastStringHashAccName;
    std::string fastStringHashStrName;
    int64_t fastStringHashBase = 0;
    int64_t fastStringHashMod = 0;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        if (condPinnedInts) {
            const ASTNode& bodyNode = ast.get(node.right);
            if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                const ASTNode& incNode = ast.get(bodyNode.children[1]);
                bool incOk = false;
                if (incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                    incNode.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(incNode.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT &&
                                   std::get<int64_t>(n.literal.data) == 1;
                        };
                        incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                const ASTNode& stmt = ast.get(bodyNode.children[0]);
                if (incOk && stmt.type == NodeType::VAR_ASSIGN && stmt.left != INVALID_NODE &&
                    stmt.name != pinnedCounter && stmt.name != pinnedLimit &&
                    variables.count(stmt.name) && !variables[stmt.name].isXMMRegister) {
                    const ASTNode& modNode = ast.get(stmt.left);
                    if (modNode.type == NodeType::BINARY_OP && modNode.binaryOp == BinaryOp::MOD &&
                        modNode.right != INVALID_NODE && modNode.left != INVALID_NODE) {
                        const ASTNode& modLit = ast.get(modNode.right);
                        const ASTNode& addNode = ast.get(modNode.left);
                        if (modLit.type == NodeType::LITERAL_INT &&
                            addNode.type == NodeType::BINARY_OP && addNode.binaryOp == BinaryOp::ADD &&
                            addNode.left != INVALID_NODE && addNode.right != INVALID_NODE) {
                            int64_t modVal = std::get<int64_t>(modLit.literal.data);
                            int64_t baseVal = 0;
                            NodeIndex callIdx = INVALID_NODE;
                            const ASTNode& al = ast.get(addNode.left);
                            const ASTNode& ar = ast.get(addNode.right);
                            if (al.type == NodeType::BINARY_OP && al.binaryOp == BinaryOp::MUL &&
                                al.left != INVALID_NODE && al.right != INVALID_NODE &&
                                ar.type == NodeType::CALL) {
                                const ASTNode& ml = ast.get(al.left);
                                const ASTNode& mr = ast.get(al.right);
                                if (ml.type == NodeType::IDENTIFIER && ml.name == stmt.name &&
                                    mr.type == NodeType::LITERAL_INT) {
                                    baseVal = std::get<int64_t>(mr.literal.data);
                                    callIdx = addNode.right;
                                }
                            }
                            if (callIdx != INVALID_NODE && baseVal >= 0 && baseVal <= 2147483647LL &&
                                modVal > 0 && modVal <= 2147483647LL) {
                                const ASTNode& callNode = ast.get(callIdx);
                                if (callNode.left != INVALID_NODE && callNode.children.size() >= 2) {
                                    const ASTNode& calleeNode = ast.get(callNode.left);
                                    if (calleeNode.type == NodeType::MEMBER_ACCESS &&
                                        (calleeNode.name == "charCodeAt" || calleeNode.name == "CharCodeAt") &&
                                        calleeNode.left != INVALID_NODE) {
                                        const ASTNode& aliasNode = ast.get(calleeNode.left);
                                        const ASTNode& argNameNode = ast.get(callNode.children[0]);
                                        const ASTNode& idxNode = ast.get(callNode.children[1]);
                                        auto aliasIt = aliasNode.type == NodeType::IDENTIFIER
                                            ? stdlibAliases.find(aliasNode.name) : stdlibAliases.end();
                                        if (aliasIt != stdlibAliases.end() && aliasIt->second == "string" &&
                                            argNameNode.type == NodeType::IDENTIFIER && variables.count(argNameNode.name) &&
                                            !variables[argNameNode.name].isXMMRegister &&
                                            idxNode.type == NodeType::IDENTIFIER && idxNode.name == pinnedCounter &&
                                            argNameNode.name != stmt.name &&
                                            argNameNode.name != pinnedCounter &&
                                            argNameNode.name != pinnedLimit) {
                                            fastStringHashLoop = true;
                                            fastStringHashAccName = stmt.name;
                                            fastStringHashStrName = argNameNode.name;
                                            fastStringHashBase = baseVal;
                                            fastStringHashMod = modVal;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastStructLoop = false;
    std::string fastStructObjName;
    std::string fastStructXName;
    VarLocation fastStructObjLoc{};
    VarLocation fastStructXLoc{};
    int32_t fastStructFieldOffset = 0;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 3) {
            const ASTNode& n0 = ast.get(bodyNode.children[0]);
            const ASTNode& n1 = ast.get(bodyNode.children[1]);
            const ASTNode& n2 = ast.get(bodyNode.children[2]);
            bool shapeOk = n0.type == NodeType::MEMBER_ASSIGN && n0.left != INVALID_NODE &&
                n0.right != INVALID_NODE && n1.type == NodeType::VAR_ASSIGN && n1.left != INVALID_NODE &&
                n2.type == NodeType::VAR_ASSIGN && n2.name == pinnedCounter && n2.left != INVALID_NODE;
            if (shapeOk) {
                const ASTNode& objNode = ast.get(n0.left);
                const ASTNode& rhsNode = ast.get(n0.right);
                const ASTNode& readNode = ast.get(n1.left);
                bool rhsIsCounter = rhsNode.type == NodeType::IDENTIFIER && rhsNode.name == pinnedCounter;
                bool readShape = readNode.type == NodeType::MEMBER_ACCESS && readNode.left != INVALID_NODE &&
                    readNode.name == n0.name;
                bool readObjOk = false;
                if (readShape) {
                    const ASTNode& readObj = ast.get(readNode.left);
                    readObjOk = readObj.type == NodeType::IDENTIFIER && objNode.type == NodeType::IDENTIFIER &&
                        readObj.name == objNode.name;
                }
                bool incOk = false;
                if (n2.left != INVALID_NODE) {
                    const ASTNode& incRhs = ast.get(n2.left);
                    if (incRhs.type == NodeType::BINARY_OP && incRhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(incRhs.left);
                        const ASTNode& b = ast.get(incRhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT &&
                                   std::get<int64_t>(n.literal.data) == 1;
                        };
                        incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                if (objNode.type == NodeType::IDENTIFIER && rhsIsCounter && readObjOk && incOk &&
                    n1.name != pinnedCounter && n1.name != n0.name && n1.name != objNode.name &&
                    variables.count(objNode.name) && !variables[objNode.name].isXMMRegister) {
                    std::unordered_set<int32_t> distinctIndices;
                    int32_t uniqueFieldIdx = -1;
                    for (const auto& [name, info] : structs) {
                        for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                            if (info.fieldNames[i] == n0.name) {
                                distinctIndices.insert(static_cast<int32_t>(i));
                                uniqueFieldIdx = static_cast<int32_t>(i);
                                break;
                            }
                        }
                    }
                    bool xKnown = variables.count(n1.name) > 0;
                    bool xVisibleGlobal = isVisibleGlobal(n1.name);
            bool scratchFree = !regInUse[static_cast<int>(X64Reg::RAX)] &&
                                       !regInUse[static_cast<int>(X64Reg::RCX)] &&
                                       !regInUse[static_cast<int>(X64Reg::RDX)] &&
                                       !regInUse[static_cast<int>(X64Reg::RDI)];
                    if (distinctIndices.size() == 1 && uniqueFieldIdx >= 0 && scratchFree &&
                        (xKnown || !xVisibleGlobal)) {
                        if (!xKnown) {
                            VarLocation loc;
                            loc.stackOffset = allocateStackSlot();
                            loc.isRegister = false;
                            variables[n1.name] = loc;
                        }
                        fastStructLoop = true;
                        fastStructObjName = objNode.name;
                        fastStructXName = n1.name;
                        fastStructObjLoc = variables[objNode.name];
                        fastStructXLoc = variables[n1.name];
                        fastStructFieldOffset = uniqueFieldIdx * 16;
                    }
                }
            }
        }
    }

    bool fastIntAccumLoop = false;
    std::string fastIntAccumName;
    bool fastIntAccumMasked = false;
    uint64_t fastIntAccumMask = 0;
    bool fastStructAccumLoop = false;
    std::string fastStructAccumObjName;
    std::string fastStructAccumTotalName;
    VarLocation fastStructAccumObjLoc{};
    VarLocation fastStructAccumTotalLoc{};
    int32_t fastStructAccumFieldOffset = 0;
    int64_t fastStructAccumMul = 1;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !loopHasCalls &&
        !disableOptimizations && cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        auto counterIncrement = [&](NodeIndex idx) -> bool {
            const ASTNode& inc = ast.get(idx);
            if (inc.type != NodeType::VAR_ASSIGN || inc.name != pinnedCounter || inc.left == INVALID_NODE) {
                return false;
            }
            const ASTNode& rhs = ast.get(inc.left);
            if (rhs.type != NodeType::BINARY_OP || rhs.binaryOp != BinaryOp::ADD) return false;
            const ASTNode& a = ast.get(rhs.left);
            const ASTNode& b = ast.get(rhs.right);
            auto isOne = [&](const ASTNode& n) {
                return n.type == NodeType::LITERAL_INT && std::get<int64_t>(n.literal.data) == 1;
            };
            return (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                   (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
        };
        const ASTNode& bodyNode = ast.get(node.right);
        if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2 &&
            counterIncrement(bodyNode.children[1])) {
            const ASTNode& assignNode = ast.get(bodyNode.children[0]);
            if (assignNode.type == NodeType::VAR_ASSIGN && assignNode.left != INVALID_NODE &&
                assignNode.name != pinnedCounter && assignNode.name != pinnedLimit &&
                variables.count(assignNode.name) && variables[assignNode.name].isRegister &&
                !variables[assignNode.name].isXMMRegister && knownIntVars.count(assignNode.name) > 0) {
                const ASTNode& rhs = ast.get(assignNode.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                    const ASTNode& l = ast.get(rhs.left);
                    const ASTNode& r = ast.get(rhs.right);
                    NodeIndex other = INVALID_NODE;
                    if (l.type == NodeType::IDENTIFIER && l.name == assignNode.name) other = rhs.right;
                    else if (r.type == NodeType::IDENTIFIER && r.name == assignNode.name) other = rhs.left;
                    if (other != INVALID_NODE) {
                        const ASTNode& otherNode = ast.get(other);
                        if (otherNode.type == NodeType::IDENTIFIER && otherNode.name == pinnedCounter) {
                            fastIntAccumLoop = true;
                            fastIntAccumName = assignNode.name;
                            fastIntAccumMasked = false;
                        } else if (otherNode.type == NodeType::BINARY_OP &&
                                   otherNode.binaryOp == BinaryOp::BIT_AND &&
                                   otherNode.left != INVALID_NODE && otherNode.right != INVALID_NODE) {
                            const ASTNode& al = ast.get(otherNode.left);
                            const ASTNode& ar = ast.get(otherNode.right);
                            bool leftCounter = al.type == NodeType::IDENTIFIER && al.name == pinnedCounter &&
                                               ar.type == NodeType::LITERAL_INT;
                            bool rightCounter = ar.type == NodeType::IDENTIFIER && ar.name == pinnedCounter &&
                                                al.type == NodeType::LITERAL_INT;
                            if (leftCounter || rightCounter) {
                                int64_t mask = std::get<int64_t>(
                                    (leftCounter ? ar : al).literal.data);
                                if (mask >= 0 && mask <= 0x7fffffffLL) {
                                    fastIntAccumLoop = true;
                                    fastIntAccumName = assignNode.name;
                                    fastIntAccumMasked = true;
                                    fastIntAccumMask = static_cast<uint64_t>(mask);
                                }
                            }
                        }
                    }
                }
            }
        } else if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 3 &&
                   counterIncrement(bodyNode.children[2])) {
            const ASTNode& memberWrite = ast.get(bodyNode.children[0]);
            const ASTNode& totalAssign = ast.get(bodyNode.children[1]);
            if (memberWrite.type == NodeType::MEMBER_ASSIGN && memberWrite.left != INVALID_NODE &&
                memberWrite.right != INVALID_NODE && totalAssign.type == NodeType::VAR_ASSIGN &&
                totalAssign.left != INVALID_NODE && totalAssign.name != pinnedCounter &&
                totalAssign.name != pinnedLimit &&
                variables.count(totalAssign.name) && variables[totalAssign.name].isRegister &&
                !variables[totalAssign.name].isXMMRegister) {
                const ASTNode& objNode = ast.get(memberWrite.left);
                const ASTNode& valueNode = ast.get(memberWrite.right);
                bool valueOk = false;
                int64_t mul = 1;
                if (valueNode.type == NodeType::IDENTIFIER && valueNode.name == pinnedCounter) {
                    valueOk = true;
                } else if (valueNode.type == NodeType::BINARY_OP &&
                           valueNode.binaryOp == BinaryOp::MUL &&
                           valueNode.left != INVALID_NODE && valueNode.right != INVALID_NODE) {
                    const ASTNode& ml = ast.get(valueNode.left);
                    const ASTNode& mr = ast.get(valueNode.right);
                    bool leftCounter = ml.type == NodeType::IDENTIFIER && ml.name == pinnedCounter &&
                                       mr.type == NodeType::LITERAL_INT;
                    bool rightCounter = mr.type == NodeType::IDENTIFIER && mr.name == pinnedCounter &&
                                        ml.type == NodeType::LITERAL_INT;
                    if (leftCounter || rightCounter) {
                        int64_t m = std::get<int64_t>((leftCounter ? mr : ml).literal.data);
                        if (m >= -2147483648LL && m <= 2147483647LL) {
                            valueOk = true;
                            mul = m;
                        }
                    }
                }
                const ASTNode& totalRhs = ast.get(totalAssign.left);
                bool totalOk = false;
                if (totalRhs.type == NodeType::BINARY_OP && totalRhs.binaryOp == BinaryOp::ADD &&
                    totalRhs.left != INVALID_NODE && totalRhs.right != INVALID_NODE) {
                    const ASTNode& tl = ast.get(totalRhs.left);
                    const ASTNode& tr = ast.get(totalRhs.right);
                    auto isRead = [&](const ASTNode& n) -> bool {
                        if (n.type != NodeType::MEMBER_ACCESS || n.left == INVALID_NODE ||
                            n.name != memberWrite.name) return false;
                        const ASTNode& ro = ast.get(n.left);
                        return ro.type == NodeType::IDENTIFIER && objNode.type == NodeType::IDENTIFIER &&
                               ro.name == objNode.name;
                    };
                    totalOk = (tl.type == NodeType::IDENTIFIER && tl.name == totalAssign.name && isRead(tr)) ||
                              (tr.type == NodeType::IDENTIFIER && tr.name == totalAssign.name && isRead(tl));
                }
                if (valueOk && totalOk && objNode.type == NodeType::IDENTIFIER &&
                    objNode.name != pinnedCounter && objNode.name != pinnedLimit &&
                    objNode.name != totalAssign.name && variables.count(objNode.name) &&
                    variables[objNode.name].isRegister && !variables[objNode.name].isXMMRegister) {
                    std::unordered_set<int32_t> distinctIndices;
                    int32_t uniqueFieldIdx = -1;
                    for (const auto& [name, info] : structs) {
                        for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                            if (info.fieldNames[i] == memberWrite.name) {
                                distinctIndices.insert(static_cast<int32_t>(i));
                                uniqueFieldIdx = static_cast<int32_t>(i);
                                break;
                            }
                        }
                    }
                    if (distinctIndices.size() == 1 && uniqueFieldIdx >= 0) {
                        fastStructAccumLoop = true;
                        fastStructAccumObjName = objNode.name;
                        fastStructAccumTotalName = totalAssign.name;
                        fastStructAccumObjLoc = variables[objNode.name];
                        fastStructAccumTotalLoc = variables[totalAssign.name];
                        fastStructAccumFieldOffset = uniqueFieldIdx * 16;
                        fastStructAccumMul = mul;
                    }
                }
            }
        }
    }

    bool fastStringAppendLoop = false;
    std::string fastStringVarName;
    VarLocation fastStringLoc{};
    uint8_t fastStringChar = 0;
    int32_t fastStringFlagSlot = 0;
    int32_t fastStringPatternSlot = 0;
    bool fastGenericAppendLoop = false;
    std::string fastGenericVarName;
    VarLocation fastGenericLoc{};
    NodeIndex fastGenericRhs = INVALID_NODE;
    int32_t fastGenericFlagSlot = 0;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !loopHasCalls &&
        !disableOptimizations && cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            bool foundCounter = false;
            bool foundSingle = false;
            bool foundGeneric = false;
            bool genericReadsCounter = false;
            size_t counterPos = 0;
            size_t genericPos = 0;
            std::string strVar;
            uint8_t strChar = 0;
            std::string genericVar;
            NodeIndex genericRhsIdx = INVALID_NODE;
            for (size_t childPos = 0; childPos < bodyNode.children.size(); ++childPos) {
                NodeIndex ch = bodyNode.children[childPos];
                const ASTNode& stmt = ast.get(ch);
                if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) continue;
                const ASTNode& rhs = ast.get(stmt.left);
                if (rhs.type != NodeType::BINARY_OP || rhs.binaryOp != BinaryOp::ADD) continue;
                if (stmt.name == pinnedCounter) {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    auto isOne = [&](const ASTNode& n) {
                        return n.type == NodeType::LITERAL_INT &&
                               std::get<int64_t>(n.literal.data) == 1;
                    };
                    if ((a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                        (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a))) {
                        foundCounter = true;
                        counterPos = childPos;
                    }
                } else {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    if (a.type == NodeType::IDENTIFIER && a.name == stmt.name) {
                        if (b.type == NodeType::LITERAL_STRING) {
                            const std::string& lit = std::get<std::string>(b.literal.data);
                            if (lit.size() == 1) {
                                strVar = stmt.name;
                                strChar = static_cast<uint8_t>(lit[0]);
                                foundSingle = true;
                            } else {
                                genericVar = stmt.name;
                                genericRhsIdx = rhs.right;
                                genericReadsCounter = astNodeReferencesName(ast, rhs.right, pinnedCounter);
                                genericPos = childPos;
                                foundGeneric = true;
                            }
                        } else if (!astNodeReferencesName(ast, rhs.right, stmt.name)) {
                            genericVar = stmt.name;
                            genericRhsIdx = rhs.right;
                            genericReadsCounter = astNodeReferencesName(ast, rhs.right, pinnedCounter);
                            genericPos = childPos;
                            foundGeneric = true;
                        }
                    }
                }
            }
            bool scratchFree = !regInUse[static_cast<int>(X64Reg::RAX)] &&
                               !regInUse[static_cast<int>(X64Reg::RCX)] &&
                               !regInUse[static_cast<int>(X64Reg::RDX)] &&
                               !regInUse[static_cast<int>(X64Reg::RDI)] &&
                               !regInUse[static_cast<int>(X64Reg::RSI)] &&
                               !regInUse[static_cast<int>(X64Reg::R8)];
            if (foundCounter && foundSingle && !strVar.empty() && scratchFree &&
                strVar != pinnedCounter && strVar != pinnedLimit &&
                variables.count(strVar) && !variables[strVar].isXMMRegister) {
                fastStringAppendLoop = true;
                fastStringVarName = strVar;
                fastStringLoc = variables[strVar];
                fastStringChar = strChar;
            } else if (foundCounter && foundGeneric && !genericVar.empty() &&
                       genericRhsIdx != INVALID_NODE && scratchFree &&
                       genericVar != pinnedCounter && genericVar != pinnedLimit &&
                       !knownIntVars.count(genericVar) &&
                       (!genericReadsCounter || genericPos < counterPos) &&
                       variables.count(genericVar) && !variables[genericVar].isXMMRegister) {
                fastGenericAppendLoop = true;
                fastGenericVarName = genericVar;
                fastGenericLoc = variables[genericVar];
                fastGenericRhs = genericRhsIdx;
            }
        }
    }

    if (fastArrayPushLoop || fastArrayPushExprLoop) {
        // Reserve exact append capacity once before entering the hot loop so the
        // block push path never pays repeated growth copies for a counted loop.
        X64Reg lReg = variables[ast.get(cond.left).name].reg;
        X64Reg rReg = variables[ast.get(cond.right).name].reg;
        emitMovRegReg(X64Reg::RAX, rReg);
        bool lHigh = static_cast<uint8_t>(lReg) >= 8;
        buf.emit8(0x48 | (lHigh ? 0x04 : 0));
        buf.emit8(0x29);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3)); // sub rax, counter
        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0); // test rax, rax
        buf.emit8(0x0F); buf.emit8(0x8E); // jle skip reserve
        size_t skipReservePatch = buf.getOffset(); buf.emit32(0);
        // Inline capacity fast path: skip native reserve when receiver is an array
        // with enough spare capacity.
        if (fastPushRecvLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
        }
        emitTestReg64Raw(buf, X64Reg::RDI);
        auto skipJcc = [&](uint8_t opcode) {
            buf.emit8(0x0F); buf.emit8(opcode);
            size_t patch = buf.getOffset(); buf.emit32(0);
            return patch;
        };
        std::vector<size_t> skipPatches;
        skipPatches.push_back(skipJcc(0x84)); // jz skip
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
        buf.emit8(5);
        skipPatches.push_back(skipJcc(0x85)); // jne skip
        emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8); // size
        emitTestReg64Raw(buf, X64Reg::RCX);
        skipPatches.push_back(skipJcc(0x88)); // js skip
        emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16); // capacity
        emitMovRegReg(X64Reg::R8, X64Reg::RCX);
        emitAddRegReg64Raw(buf, X64Reg::R8, X64Reg::RAX);
        emitCmpRegReg64Raw(buf, X64Reg::R8, X64Reg::RDX);
        skipPatches.push_back(skipJcc(0x8E)); // jle skip reserve call
        emitGCSafepoint();
        if (fastPushRecvLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
        }
        emitMovRegReg(X64Reg::RSI, X64Reg::RAX);
        buf.emit8(0x57); buf.emit8(0x56); // push rdi, rsi
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_reserve_append));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x5E); buf.emit8(0x5F); // pop rsi, rdi
        if (fastPushRecvLoc.isRegister) {
            emitMovRegReg(fastPushRecvLoc.reg, X64Reg::RAX);
        } else {
            emitStoreDisp32(buf, X64Reg::RBP, fastPushRecvLoc.stackOffset, X64Reg::RAX);
        }
        size_t skipReserveTarget = buf.getOffset();
        buf.patch32(skipReservePatch, static_cast<uint32_t>(skipReserveTarget - (skipReservePatch + 4)));
        for (size_t patch : skipPatches) {
            buf.patch32(patch, static_cast<uint32_t>(skipReserveTarget - (patch + 4)));
        }
    }

    if (fastStringAppendLoop) {
        fastStringFlagSlot = allocateStackSlot();
        fastStringPatternSlot = allocateStackSlot();
        emitXorReg(buf, X64Reg::RAX);
        emitStoreDisp32(buf, X64Reg::RBP, fastStringFlagSlot, X64Reg::RAX);
        uint64_t pattern = 0;
        for (int b = 0; b < 8; ++b) {
            pattern |= static_cast<uint64_t>(fastStringChar) << (b * 8);
        }
        emitMovImm64(buf, X64Reg::RAX, pattern);
        emitStoreDisp32(buf, X64Reg::RBP, fastStringPatternSlot, X64Reg::RAX);

        X64Reg counterReg = variables[ast.get(cond.left).name].reg;
        X64Reg limitReg = variables[ast.get(cond.right).name].reg;
        bool cHigh = static_cast<uint8_t>(counterReg) >= 8;
        emitMovRegReg(X64Reg::RAX, limitReg);
        buf.emit8(0x48 | (cHigh ? 0x04 : 0)); buf.emit8(0x29);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(counterReg) & 0x7) << 3)); // sub rax, counter
        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0); // test rax, rax
        buf.emit8(0x0F); buf.emit8(0x8E);
        size_t skipReserve1 = buf.getOffset(); buf.emit32(0); // jle skip
        buf.emit8(0x48); buf.emit8(0x3D); buf.emit32(1u << 24); // cmp rax, 16M
        buf.emit8(0x0F); buf.emit8(0x8F);
        size_t skipReserve2 = buf.getOffset(); buf.emit32(0); // jg skip
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(fastStringLoc.stackOffset + 8));
        buf.emit8(4);
        buf.emit8(0x0F); buf.emit8(0x85);
        size_t skipReserve3 = buf.getOffset(); buf.emit32(0); // jne skip
        emitGCSafepoint();
        if (fastStringLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastStringLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastStringLoc.stackOffset);
        }
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xC6); // mov rsi, rax
        buf.emit8(0x53);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_reserve_append));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
        buf.emit8(0x5B);
        if (fastStringLoc.isRegister) {
            emitMovRegReg(fastStringLoc.reg, X64Reg::RAX);
        } else {
            emitStoreDisp32(buf, X64Reg::RBP, fastStringLoc.stackOffset, X64Reg::RAX);
        }
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
        buf.emit32(1);
        size_t skipReserveTarget = buf.getOffset();
        buf.patch32(skipReserve1, static_cast<uint32_t>(skipReserveTarget - (skipReserve1 + 4)));
        buf.patch32(skipReserve2, static_cast<uint32_t>(skipReserveTarget - (skipReserve2 + 4)));
        buf.patch32(skipReserve3, static_cast<uint32_t>(skipReserveTarget - (skipReserve3 + 4)));
    }

    if (fastGenericAppendLoop) {
        fastGenericFlagSlot = allocateStackSlot();
        emitXorReg(buf, X64Reg::RAX);
        emitStoreDisp32(buf, X64Reg::RBP, fastGenericFlagSlot, X64Reg::RAX);
        X64Reg counterReg = variables[ast.get(cond.left).name].reg;
        X64Reg limitReg = variables[ast.get(cond.right).name].reg;
        bool cHigh = static_cast<uint8_t>(counterReg) >= 8;
        emitMovRegReg(X64Reg::RAX, limitReg);
        buf.emit8(0x48 | (cHigh ? 0x04 : 0)); buf.emit8(0x29);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(counterReg) & 0x7) << 3));
        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0);
        buf.emit8(0x0F); buf.emit8(0x8E);
        size_t skipGenericReserve1 = buf.getOffset(); buf.emit32(0);
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(fastGenericLoc.stackOffset + 8));
        buf.emit8(4);
        buf.emit8(0x0F); buf.emit8(0x85);
        size_t skipGenericReserve2 = buf.getOffset(); buf.emit32(0);
        emitGCSafepoint();
        emitSyncPinnedVars();
        if (fastGenericLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastGenericLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastGenericLoc.stackOffset);
        }
        emitMovImm64(buf, X64Reg::RSI, 16);
        buf.emit8(0x53);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_reserve_append));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
        buf.emit8(0x5B);
        if (fastGenericLoc.isRegister) {
            emitMovRegReg(fastGenericLoc.reg, X64Reg::RAX);
        } else {
            emitStoreDisp32(buf, X64Reg::RBP, fastGenericLoc.stackOffset, X64Reg::RAX);
        }
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(fastGenericFlagSlot));
        buf.emit32(1);
        size_t skipGenericTarget = buf.getOffset();
        buf.patch32(skipGenericReserve1, static_cast<uint32_t>(skipGenericTarget - (skipGenericReserve1 + 4)));
        buf.patch32(skipGenericReserve2, static_cast<uint32_t>(skipGenericTarget - (skipGenericReserve2 + 4)));
    }

    // Align loop start
    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90); // NOP
    }
    
    // loop_start:
    size_t loopStart = buf.getOffset();
    
    // Inline condition fast path: direct CMP + conditional jump for register-pinned comparisons
    bool inlineCondition = false;
    size_t jzPatch = 0;
    
    if (cond.type == NodeType::BINARY_OP && 
        (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT ||
         cond.binaryOp == BinaryOp::LTE || cond.binaryOp == BinaryOp::GTE)) {
        const ASTNode& leftCond = ast.get(cond.left);
        const ASTNode& rightCond = ast.get(cond.right);
        
        bool leftPinned = leftCond.type == NodeType::IDENTIFIER && knownIntVars.count(leftCond.name) > 0 &&
                          variables.count(leftCond.name) && variables[leftCond.name].isRegister;
        bool rightPinned = rightCond.type == NodeType::IDENTIFIER && knownIntVars.count(rightCond.name) > 0 &&
                           variables.count(rightCond.name) && variables[rightCond.name].isRegister;
        
        if (leftPinned && rightPinned) {
            X64Reg lReg = variables[leftCond.name].reg;
            X64Reg rReg = variables[rightCond.name].reg;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            
            // CMP lReg, rReg
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
            buf.emit8(0x39);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(lReg) & 0x7));
            
            // Conditional jump (inverted condition: exit when condition is FALSE)
            // LT  -> exit on JGE (0x8D)
            // GT  -> exit on JLE (0x8E)
            // LTE -> exit on JG  (0x8F)
            // GTE -> exit on JL  (0x8C)
            uint8_t jccOpcode = 0;
            switch (cond.binaryOp) {
                case BinaryOp::LT:  jccOpcode = 0x8D; break; // jge
                case BinaryOp::GT:  jccOpcode = 0x8E; break; // jle
                case BinaryOp::LTE: jccOpcode = 0x8F; break; // jg
                case BinaryOp::GTE: jccOpcode = 0x8C; break; // jl
                default: break;
            }
            
            buf.emit8(0x0F);
            buf.emit8(jccOpcode);
            jzPatch = buf.getOffset();
            buf.emit32(0); // Placeholder
            
            inlineCondition = true;
        }
    }
    
    if (!inlineCondition) {
        // Generic condition evaluation path
        JITValue cv = compileExpr(ast, node.left);
        X64Reg condReg = cv.valueReg;
        bool condHigh = static_cast<uint8_t>(condReg) >= 8;

        if (!isStaticInt(ast, node.left)) {
            bool condTypeHigh = static_cast<uint8_t>(cv.typeReg) >= 8;
            buf.emit8(0x48 | (condTypeHigh ? 0x01 : 0));
            buf.emit8(0x83); buf.emit8(0xF8 | (static_cast<uint8_t>(cv.typeReg) & 0x7)); buf.emit8(1);
            buf.emit8(0x75); size_t notFloatCond = buf.getOffset(); buf.emit8(0);
            buf.emit8(0x48 | (condHigh ? 0x01 : 0));
            buf.emit8(0xD1); buf.emit8(0xE0 | (static_cast<uint8_t>(condReg) & 0x7));
            buf.patch8(notFloatCond, static_cast<uint8_t>(buf.getOffset() - (notFloatCond + 1)));
        }
        
        // test condReg, condReg
        buf.emit8(0x48 | (condHigh ? 0x05 : 0));
        buf.emit8(0x85);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(condReg) & 0x7) << 3) | (static_cast<uint8_t>(condReg) & 0x7));
        
        freeReg(cv.valueReg);
        freeReg(cv.typeReg);
        
        // jz loop_end (exit if condition is false)
        buf.emit8(0x0F);
        buf.emit8(0x84);
        jzPatch = buf.getOffset();
        buf.emit32(0); // Placeholder
    }
    
    // Compile loop body (with optional unrolling)
    constexpr int UNROLL_FACTOR = 4;
    constexpr int FAST_BLOCK_FACTOR = 8;
    constexpr int ARRAY_PUSH_BLOCK = 64;

    bool fastBlockLoop = false;
    NodeIndex counterIncrementNode = INVALID_NODE;
    bool bodyReadsCounter = false;
    bool bodyOnlyCounterIncrement = false;
    bool canSkipCounterInFastBlock = false;
    if (inlineCondition && counterPinned && limitPinned && !loopHasNestedLoops &&
        !disableOptimizations && cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT) {
        bool bodyHasControl = false;
        bool counterIncrementGood = false;
        int counterWrites = 0;
        std::function<void(NodeIndex)> analyzeBody = [&](NodeIndex bIdx) {
            if (bIdx == INVALID_NODE || bodyHasControl) return;
            const ASTNode& bn = ast.get(bIdx);
            if (bn.type == NodeType::IF_STMT || bn.type == NodeType::WHILE_STMT ||
                bn.type == NodeType::FOR_STMT || bn.type == NodeType::TRY_STMT ||
                bn.type == NodeType::THROW_STMT || bn.type == NodeType::RETURN_STMT ||
                bn.type == NodeType::BREAK_STMT || bn.type == NodeType::CONTINUE_STMT ||
                bn.type == NodeType::AWAIT_EXPR) {
                bodyHasControl = true;
                return;
            }
            if (bn.type == NodeType::CALL && bn.left != INVALID_NODE) {
                const ASTNode& calleeNode = ast.get(bn.left);
                bool allowedInline = calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.name == "push";
                if (!allowedInline && calleeNode.type == NodeType::IDENTIFIER) {
                    std::string resolvedName = resolveUserFunctionName(calleeNode.name);
                    if (resolvedName.empty()) resolvedName = calleeNode.name;
                    std::unordered_set<std::string> inlineVisiting;
                    if (!disableOptimizations && isPureInlineFunction(resolvedName, inlineVisiting)) {
                        allowedInline = true;
                    }
                }
                if (!allowedInline) {
                    bodyHasControl = true;
                    return;
                }
            }
            if (bn.type == NodeType::VAR_ASSIGN && bn.name == pinnedCounter) {
                counterWrites++;
                counterIncrementNode = bIdx;
                bool ok = false;
                if (bn.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(bn.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT && std::get<int64_t>(n.literal.data) == 1;
                        };
                        ok = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                             (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                counterIncrementGood = ok;
                return;
            }
            if (bn.type == NodeType::IDENTIFIER && bn.name == pinnedCounter) {
                bodyReadsCounter = true;
            }
            if (bn.left != INVALID_NODE) analyzeBody(bn.left);
            if (bn.right != INVALID_NODE) analyzeBody(bn.right);
            if (bn.extra != INVALID_NODE) analyzeBody(bn.extra);
            for (NodeIndex ch : bn.children) analyzeBody(ch);
        };
        if (node.right != INVALID_NODE) analyzeBody(node.right);
        if (counterWrites == 1 && counterIncrementGood && !bodyHasControl) {
            fastBlockLoop = true;
            if (node.right != INVALID_NODE) {
                if (node.right == counterIncrementNode) {
                    canSkipCounterInFastBlock = true;
                    bodyOnlyCounterIncrement = true;
                } else {
                    const ASTNode& bodyNode = ast.get(node.right);
                    if (bodyNode.type == NodeType::BLOCK) {
                        int incChildren = 0;
                        for (NodeIndex ch : bodyNode.children) {
                            if (ch == counterIncrementNode) incChildren++;
                        }
                        if (incChildren == 1) {
                            canSkipCounterInFastBlock = true;
                            if (bodyNode.children.size() == 1) bodyOnlyCounterIncrement = true;
                        }
                    }
                }
            }
        }
    }

    std::vector<size_t> unrollExitPatches;
    LoopContext loopCtx;
    loopCtx.finallyDepth = activeFinallyBlocks.size();
    loopCtx.tryDepth = tryFrameDepth;
    loopStack.push_back(std::move(loopCtx));

    int unrollBodyNodes = 0;
    {
        std::function<void(NodeIndex)> countNodes = [&](NodeIndex ni) {
            if (ni == INVALID_NODE || unrollBodyNodes > 64) return;
            ++unrollBodyNodes;
            const ASTNode& n = ast.get(ni);
            if (n.left != INVALID_NODE) countNodes(n.left);
            if (n.right != INVALID_NODE) countNodes(n.right);
            if (n.extra != INVALID_NODE) countNodes(n.extra);
            for (NodeIndex ch : n.children) countNodes(ch);
        };
        countNodes(node.right);
    }
    const bool allowGenericUnroll = unrollBodyNodes <= 64;

    if (inlineCondition && counterPinned && limitPinned && !loopHasNestedLoops) {
        bool skipCounterInFastBlock = canSkipCounterInFastBlock && !bodyReadsCounter;
        auto emitFastBodyIteration = [&]() {
            if (node.right == INVALID_NODE) return;
            if (skipCounterInFastBlock) {
                if (bodyOnlyCounterIncrement || node.right == counterIncrementNode) return;
                const ASTNode& bodyNode = ast.get(node.right);
                if (bodyNode.type == NodeType::BLOCK) {
                    for (NodeIndex ch : bodyNode.children) {
                        if (ch != counterIncrementNode) compileStatement(ast, ch);
                    }
                    return;
                }
            }
            compileStatement(ast, node.right);
        };

        if (fastStringAppendLoop) {
            constexpr int STRING_BLOCK = 120;
            std::vector<size_t> scalarTypePatches;
            std::vector<size_t> helperPatches;
            std::vector<size_t> tailPatches;
            std::vector<size_t> tailHelperPatches;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg limitReg = variables[ast.get(cond.right).name].reg;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;

            emitMovRegReg(X64Reg::RAX, limitReg);
            buf.emit8(0x48 | (lHigh ? 0x04 : 0)); buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3)); // sub rax, counter
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF8);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C); // jl tail path
            tailPatches.push_back(buf.getOffset()); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringLoc.stackOffset + 8));
            buf.emit8(4); // string type
            buf.emit8(0x0F); buf.emit8(0x85);
            scalarTypePatches.push_back(buf.getOffset()); buf.emit32(0);

            if (fastStringLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastStringLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastStringLoc.stackOffset);
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
            buf.emit8(0); // cmp qword flag, 0
            buf.emit8(0x0F); buf.emit8(0x84); // je helper path (first block allocates fresh buffer)
            helperPatches.push_back(buf.getOffset()); buf.emit32(0);

            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);  // length
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16); // capacity
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD0);  // mov rax, rdx
            buf.emit8(0x48); buf.emit8(0x29); buf.emit8(0xC8);  // sub rax, rcx
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF8);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C); // jl helper path (grow)
            helperPatches.push_back(buf.getOffset()); buf.emit32(0);

            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, fastStringPatternSlot);
            emitMovRegReg(X64Reg::R8, X64Reg::RDI);
            buf.emit8(0x49); buf.emit8(0x01); buf.emit8(0xC8); // add r8, rcx
            for (int u = 0; u < STRING_BLOCK / 8; ++u) {
                int off = u * 8;
                buf.emit8(0x49); buf.emit8(0x89);
                if (off == 0) {
                    buf.emit8(0x00);
                } else {
                    buf.emit8(0x40);
                    buf.emit8(static_cast<uint8_t>(off));
                }
            }
            buf.emit8(0x41); buf.emit8(0xC6); buf.emit8(0x40);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK)); buf.emit8(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0x47); buf.emit8(0xF8);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

            size_t helperStart = buf.getOffset();
            for (size_t p : helperPatches) {
                buf.patch32(p, static_cast<uint32_t>(helperStart - (p + 4)));
            }
            buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
            buf.emit32(1);
            emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(STRING_BLOCK));
            emitMovImm64(buf, X64Reg::RDX, static_cast<uint64_t>(fastStringChar));
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
            emitSyncPinnedVars();
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_add_char_block));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx
            if (fastStringLoc.isRegister) {
                emitMovRegReg(fastStringLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastStringLoc.stackOffset, X64Reg::RAX);
            }
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0xE9);
            int32_t helperBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(helperBack));

            size_t tailStart = buf.getOffset();
            for (size_t p : tailPatches) {
                buf.patch32(p, static_cast<uint32_t>(tailStart - (p + 4)));
            }
            // RAX holds remaining iterations (1..63)
            emitMovRegReg(X64Reg::R8, X64Reg::RAX);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringLoc.stackOffset + 8));
            buf.emit8(4);
            buf.emit8(0x0F); buf.emit8(0x85);
            scalarTypePatches.push_back(buf.getOffset()); buf.emit32(0);
            if (fastStringLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastStringLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastStringLoc.stackOffset);
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
            buf.emit8(0);
            buf.emit8(0x0F); buf.emit8(0x84);
            tailHelperPatches.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);  // old length
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16); // capacity
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD0);  // mov rax, rdx
            buf.emit8(0x48); buf.emit8(0x29); buf.emit8(0xC8);  // sub rax, rcx
            buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xC0);  // cmp rax, r8
            buf.emit8(0x0F); buf.emit8(0x8C); // jl tail helper
            tailHelperPatches.push_back(buf.getOffset()); buf.emit32(0);
            // add qword [rdi-8], r8 (length += remaining)
            buf.emit8(0x4C); buf.emit8(0x01); buf.emit8(0x47); buf.emit8(0xF8);
            // mov rsi, rdi; add rsi, rcx; mov rdi, rsi
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xFE);
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xCE);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xF7);
            // mov rcx, r8; mov al, ch; cld; rep stosb; mov byte [rdi], 0
            buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xC1);
            buf.emit8(0xB0); buf.emit8(fastStringChar);
            buf.emit8(0xFC); buf.emit8(0xF3); buf.emit8(0xAA);
            buf.emit8(0xC6); buf.emit8(0x07); buf.emit8(0);
            emitMovRegReg(lReg, limitReg);
            buf.emit8(0xE9);
            int32_t tailBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(tailBack));

            size_t tailHelperStart = buf.getOffset();
            for (size_t p : tailHelperPatches) {
                buf.patch32(p, static_cast<uint32_t>(tailHelperStart - (p + 4)));
            }
            emitSyncPinnedVars();
            emitMovRegReg(X64Reg::RSI, X64Reg::R8);
            emitMovImm64(buf, X64Reg::RDX, static_cast<uint64_t>(fastStringChar));
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_add_char_block));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
            if (fastStringLoc.isRegister) {
                emitMovRegReg(fastStringLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastStringLoc.stackOffset, X64Reg::RAX);
            }
            emitMovRegReg(lReg, limitReg);
            buf.emit8(0xE9);
            int32_t tailHelperBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(tailHelperBack));

            size_t scalarStart = buf.getOffset();
            for (size_t p : scalarTypePatches) {
                buf.patch32(p, static_cast<uint32_t>(scalarStart - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStructLoop) {
            constexpr int STRUCT_BLOCK = 64;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            emitMovRegReg(X64Reg::RCX, rReg);
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (lHigh ? 0x04 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | 0x01); // sub rcx, counter
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF9);
            buf.emit8(static_cast<uint8_t>(STRUCT_BLOCK)); // cmp rcx, 64
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset(); buf.emit32(0);

            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC0);
            buf.emit8(static_cast<uint8_t>(STRUCT_BLOCK - 1)); // rax = last iteration value
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(STRUCT_BLOCK)); // add counter, 64

            X64Reg objReg = fastStructObjLoc.reg;
            if (!fastStructObjLoc.isRegister) {
                objReg = X64Reg::RDI;
                emitLoadDisp32(buf, objReg, X64Reg::RBP, fastStructObjLoc.stackOffset);
            }
            emitStoreDisp32(buf, objReg, fastStructFieldOffset, X64Reg::RAX);
            buf.emit8(0x31); buf.emit8(0xC9); // xor ecx, ecx
            emitStoreDisp32(buf, objReg, fastStructFieldOffset + 8, X64Reg::RCX);
            if (fastStructXLoc.isRegister) {
                emitMovRegReg(fastStructXLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastStructXLoc.stackOffset, X64Reg::RAX);
            }
            emitStoreDisp32(buf, X64Reg::RBP, fastStructXLoc.stackOffset + 8, X64Reg::RCX);

            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));
            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStart - (scalarJumpPatch + 4)));
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastKnapsackLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation arrLoc = variables[fastKnapsackArrName];
            VarLocation weightLoc = variables[fastKnapsackWeightName];
            VarLocation valueLoc = variables[fastKnapsackValueName];
            std::vector<size_t> failJumps;
            std::vector<size_t> bailJumps;
            auto ksJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            auto ksBail = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                bailJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            if (weightLoc.isRegister) emitMovRegReg(X64Reg::RCX, weightLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, weightLoc.stackOffset);
            if (valueLoc.isRegister) emitMovRegReg(X64Reg::R8, valueLoc.reg);
            else emitLoadDisp32(buf, X64Reg::R8, X64Reg::RBP, valueLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RCX);
            ksJcc(0x8E);
            emitTestReg64Raw(buf, X64Reg::RSI);
            ksJcc(0x88);
            emitTestReg64Raw(buf, X64Reg::RDX);
            ksJcc(0x88);
            emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
            ksJcc(0x8E);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, arrLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
            ksJcc(0x85);
            if (arrLoc.isRegister) emitMovRegReg(X64Reg::RDI, arrLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, arrLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            ksJcc(0x84);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -24);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
            ksJcc(0x85);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, -8);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RSI);
            ksJcc(0x8E);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, -16);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RSI);
            ksJcc(0x8E);
            emitLoadDisp8_32Raw(buf, X64Reg::R10, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::R10, 254);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t packedOkPatch = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::R10);
            ksJcc(0x85);
            size_t elemOk = buf.getOffset();
            buf.patch32(packedOkPatch, static_cast<uint32_t>(elemOk - (packedOkPatch + 4)));
            auto emitKnapsackLoop = [&](bool packed) {
                int scale = packed ? 2 : 3;
                emitMovRegReg(X64Reg::RAX, X64Reg::RSI);
                emitSubRegRegRaw(buf, X64Reg::RAX, X64Reg::RDX);
                emitTestReg64Raw(buf, X64Reg::RAX);
                buf.emit8(0x0F); buf.emit8(0x8E);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
                emitMovRegReg(X64Reg::R9, X64Reg::RAX);
                auto emitSubImm8 = [&](X64Reg reg, int8_t imm) {
                    bool high = static_cast<uint8_t>(reg) >= 8;
                    buf.emit8(0x48 | (high ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xE8 | (static_cast<uint8_t>(reg) & 7));
                    buf.emit8(static_cast<uint8_t>(imm));
                };
                auto emitDec = [&](X64Reg reg) {
                    bool high = static_cast<uint8_t>(reg) >= 8;
                    buf.emit8(0x48 | (high ? 0x01 : 0));
                    buf.emit8(0xFF);
                    buf.emit8(0xC8 | (static_cast<uint8_t>(reg) & 7));
                };
                auto emitUpdate = [&]() {
                    emitMovRegReg(X64Reg::R11, X64Reg::RSI);
                    emitSubRegRegRaw(buf, X64Reg::R11, X64Reg::RCX);
                    emitLoadIndexedSizedRaw(buf, X64Reg::RAX, X64Reg::RDI, X64Reg::R11, scale, packed);
                    emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::R8);
                    emitLoadIndexedSizedRaw(buf, X64Reg::R10, X64Reg::RDI, X64Reg::RSI, scale, packed);
                    emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::R10);
                    buf.emit8(0x49); buf.emit8(0x0F); buf.emit8(0x4E); buf.emit8(0xC2); // cmovle rax, r10
                    if (packed) {
                        emitMovsxdReg32Raw(buf, X64Reg::R11, X64Reg::RAX);
                        emitCmpRegReg64Raw(buf, X64Reg::R11, X64Reg::RAX);
                        ksBail(0x85);
                        emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RAX);
                    } else {
                        emitStoreIndexed64Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RAX);
                    }
                    emitDec(X64Reg::RSI);
                };
                emitCmpRegImm32Raw(buf, X64Reg::R9, 16);
                buf.emit8(0x0F); buf.emit8(0x8C);
                size_t tailCheckJump = buf.getOffset(); buf.emit32(0);
                size_t ksLoop8Start = buf.getOffset();
                for (int u = 0; u < 16; ++u) emitUpdate();
                emitSubImm8(X64Reg::R9, 16);
                emitCmpRegImm32Raw(buf, X64Reg::R9, 16);
                buf.emit8(0x0F); buf.emit8(0x8D);
                int32_t back8 = static_cast<int32_t>(ksLoop8Start - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(back8));
                size_t tailCheck = buf.getOffset();
                buf.patch32(tailCheckJump, static_cast<uint32_t>(tailCheck - (tailCheckJump + 4)));
                emitTestReg64Raw(buf, X64Reg::R9);
                buf.emit8(0x0F); buf.emit8(0x8E);
                size_t doneJump = buf.getOffset(); buf.emit32(0);
                size_t ksLoopStart = buf.getOffset();
                emitUpdate();
                emitDec(X64Reg::R9);
                emitTestReg64Raw(buf, X64Reg::R9);
                buf.emit8(0x0F); buf.emit8(0x85);
                int32_t back = static_cast<int32_t>(ksLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(back));
                size_t ksDone = buf.getOffset();
                buf.patch32(doneJump, static_cast<uint32_t>(ksDone - (doneJump + 4)));
                emitMovRegReg(lReg, X64Reg::RSI);
                buf.emit8(0xE9);
                int32_t backCond = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(backCond));
            };
            emitTestReg64Raw(buf, X64Reg::R10);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t toGenericJump = buf.getOffset(); buf.emit32(0);
            emitKnapsackLoop(true);
            size_t genericStart = buf.getOffset();
            buf.patch32(toGenericJump, static_cast<uint32_t>(genericStart - (toGenericJump + 4)));
            emitKnapsackLoop(false);
            size_t bailLabel = buf.getOffset();
            for (size_t p : bailJumps) {
                buf.patch32(p, static_cast<uint32_t>(bailLabel - (p + 4)));
            }
            emitMovRegReg(lReg, X64Reg::RSI);
            buf.emit8(0xE9);
            size_t bailJump = buf.getOffset(); buf.emit32(0);
            size_t fallbackLabel = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallbackLabel - (p + 4)));
            }
            buf.patch32(bailJump, static_cast<uint32_t>(fallbackLabel - (bailJump + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStencil3Loop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation srcLoc = variables[fastStencilSrcName];
            VarLocation dstLoc = variables[fastStencilDstName];
            std::vector<size_t> failJumps;
            std::vector<size_t> bailJumps;
            auto stJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            auto stBail = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                bailJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(X64Reg::R9, lReg);
            emitTestReg64Raw(buf, X64Reg::R9);
            stJcc(0x88);
            emitMovRegReg(X64Reg::RDX, rReg);
            emitCmpRegReg64Raw(buf, X64Reg::R9, X64Reg::RDX);
            stJcc(0x8D);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, srcLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
            stJcc(0x85);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, dstLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
            stJcc(0x85);
            if (srcLoc.isRegister) emitMovRegReg(X64Reg::RDI, srcLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, srcLoc.stackOffset);
            if (dstLoc.isRegister) emitMovRegReg(X64Reg::R8, dstLoc.reg);
            else emitLoadDisp32(buf, X64Reg::R8, X64Reg::RBP, dstLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            stJcc(0x84);
            emitTestReg64Raw(buf, X64Reg::R8);
            stJcc(0x84);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -24);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
            stJcc(0x85);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::R8, -24);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
            stJcc(0x85);
            emitLoadDisp8_32Raw(buf, X64Reg::R10, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::R10, 254);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t srcPackedOkPatch = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::R10);
            stJcc(0x85);
            size_t srcElemOk = buf.getOffset();
            buf.patch32(srcPackedOkPatch, static_cast<uint32_t>(srcElemOk - (srcPackedOkPatch + 4)));
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::R8, -20);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::R10);
            stJcc(0x85);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, -8);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8E);
            failJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::R8, -8);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            stJcc(0x8C);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::R8, -16);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            stJcc(0x8C);
            size_t packBit = 0;
            auto emitStencilBody = [&](int elemSize, bool packed) {
                emitMovRegReg(X64Reg::RAX, X64Reg::RDX);
                emitSubRegRegRaw(buf, X64Reg::RAX, X64Reg::R9);
                emitTestReg64Raw(buf, X64Reg::RAX);
                buf.emit8(0x0F); buf.emit8(0x8E);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
                emitImulRegRegImm8Raw(buf, X64Reg::RAX, X64Reg::R9, static_cast<int8_t>(elemSize));
                emitAddRegReg64Raw(buf, X64Reg::RDI, X64Reg::RAX);
                emitAddRegReg64Raw(buf, X64Reg::R8, X64Reg::RAX);
                emitMovRegReg(X64Reg::RDX, X64Reg::RDX);
                emitSubRegRegRaw(buf, X64Reg::RDX, X64Reg::R9);
                size_t loopStart = buf.getOffset();
                auto loadSigned = [&](X64Reg dst, int32_t disp) {
                    if (packed) {
                        emitLoadDisp8_32Raw(buf, dst, X64Reg::RDI, static_cast<int8_t>(disp));
                        emitMovsxdReg32Raw(buf, dst, dst);
                    } else {
                        emitLoadDisp32(buf, dst, X64Reg::RDI, disp);
                    }
                };
                loadSigned(X64Reg::RAX, -elemSize);
                loadSigned(X64Reg::RCX, 0);
                emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
                loadSigned(X64Reg::RCX, elemSize);
                emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
                if (packed) {
                    emitMovsxdReg32Raw(buf, X64Reg::RCX, X64Reg::RAX);
                    emitCmpRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                    stBail(0x85);
                    buf.emit8(0x41); buf.emit8(0x89); buf.emit8(0x00);
                } else {
                    buf.emit8(0x49); buf.emit8(0x89); buf.emit8(0x00);
                }
                emitAddRegImm32Raw(buf, X64Reg::RDI, elemSize);
                emitAddRegImm32Raw(buf, X64Reg::R8, elemSize);
                emitAddRegImm32Raw(buf, X64Reg::R9, 1);
                emitAddRegImm32Raw(buf, X64Reg::RDX, -1);
                emitTestReg64Raw(buf, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x85);
                int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(back));
                buf.emit8(0xE9);
                size_t doneJump = buf.getOffset(); buf.emit32(0);
                return doneJump;
            };
            emitTestReg64Raw(buf, X64Reg::R10);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t toGenericJump = buf.getOffset(); buf.emit32(0);
            size_t packedDoneJump = emitStencilBody(4, true);
            size_t genericStart = buf.getOffset();
            buf.patch32(toGenericJump, static_cast<uint32_t>(genericStart - (toGenericJump + 4)));
            size_t genericDoneJump = emitStencilBody(8, false);
            size_t fastDone = buf.getOffset();
            buf.patch32(packedDoneJump, static_cast<uint32_t>(fastDone - (packedDoneJump + 4)));
            buf.patch32(genericDoneJump, static_cast<uint32_t>(fastDone - (genericDoneJump + 4)));
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t backToCond = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(backToCond));
            size_t bailLabel = buf.getOffset();
            for (size_t p : bailJumps) {
                buf.patch32(p, static_cast<uint32_t>(bailLabel - (p + 4)));
            }
            emitMovRegReg(lReg, X64Reg::R9);
            buf.emit8(0xE9);
            size_t bailToFallback = buf.getOffset(); buf.emit32(0);
            size_t fallbackLabel = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallbackLabel - (p + 4)));
            }
            buf.patch32(bailToFallback, static_cast<uint32_t>(fallbackLabel - (bailToFallback + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStrideArrayFillLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation arrLoc = variables[fastStrideArrName];
            std::vector<size_t> failJumps;
            auto strideJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (fastStrideStepIsLiteral) {
                emitMovImm64(buf, X64Reg::RCX, static_cast<uint64_t>(fastStrideStepValue));
            } else {
                VarLocation stepLoc = variables[fastStrideStepName];
                if (stepLoc.isRegister) emitMovRegReg(X64Reg::RCX, stepLoc.reg);
                else emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, stepLoc.stackOffset);
            }
            bool trustedPackedStride = knownPackedIntArrayVars.count(fastStrideArrName) > 0 &&
                                       knownIntArrayVars.count(fastStrideArrName) > 0;
            bool stepKnownPositive = fastStrideStepIsLiteral
                ? (fastStrideStepValue > 0)
                : (knownPositiveVars.count(fastStrideStepName) > 0 &&
                   knownIntVars.count(fastStrideStepName) > 0);
            if (!stepKnownPositive) {
                emitTestReg64Raw(buf, X64Reg::RCX);
                strideJcc(0x8E);
            }
            emitMovRegReg(X64Reg::RSI, lReg);
            if (knownNonNegVars.count(pinnedCounter) == 0) {
                emitTestReg64Raw(buf, X64Reg::RSI);
                strideJcc(0x88);
            }
            emitMovRegReg(X64Reg::RDX, rReg);
            if (!trustedPackedStride) {
                emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, arrLoc.stackOffset + 8);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
                strideJcc(0x85);
            }
            if (arrLoc.isRegister) emitMovRegReg(X64Reg::RDI, arrLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, arrLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            strideJcc(0x84);
            size_t notPackedJump = 0;
            if (!trustedPackedStride) {
                emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -24);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
                strideJcc(0x85);
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RDI, -8);
                emitTestReg64Raw(buf, X64Reg::R8);
                strideJcc(0x88);
                emitCmpRegReg64Raw(buf, X64Reg::RDX, X64Reg::R8);
                strideJcc(0x8F);
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RDI, -16);
                emitCmpRegReg64Raw(buf, X64Reg::RDX, X64Reg::R8);
                strideJcc(0x8F);
                emitCmpRegReg64Raw(buf, X64Reg::RCX, X64Reg::RDX);
                strideJcc(0x8F);
                emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, 254);
                buf.emit8(0x0F); buf.emit8(0x85);
                notPackedJump = buf.getOffset(); buf.emit32(0);
            } else {
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RDI, -8);
                emitTestReg64Raw(buf, X64Reg::R8);
                strideJcc(0x88);
                emitCmpRegReg64Raw(buf, X64Reg::RDX, X64Reg::R8);
                strideJcc(0x8F);
                emitCmpRegReg64Raw(buf, X64Reg::RCX, X64Reg::RDX);
                strideJcc(0x8F);
            }
            if (fastStrideLinearFill) {
                X64Reg baseReg = X64Reg::RAX;
                VarLocation baseLoc = variables[fastStrideLinearBase];
                if (baseLoc.isRegister) emitMovRegReg(X64Reg::RAX, baseLoc.reg);
                else emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, baseLoc.stackOffset);
                auto imulRR = [&](X64Reg dst, X64Reg src) {
                    bool dh = static_cast<uint8_t>(dst) >= 8;
                    bool sh = static_cast<uint8_t>(src) >= 8;
                    buf.emit8(0x48 | (dh ? 0x04 : 0) | (sh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0xAF);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 7) << 3) |
                                      (static_cast<uint8_t>(src) & 7));
                };
                emitMovRegReg(X64Reg::R9, X64Reg::RSI);
                imulRR(X64Reg::R9, baseReg);
                if (fastStrideLinearAdd != 0) {
                    emitAddRegImm32Raw(buf, X64Reg::R9, static_cast<int32_t>(fastStrideLinearAdd));
                }
                emitMovRegReg(X64Reg::R11, baseReg);
                imulRR(X64Reg::R11, X64Reg::RCX);
                size_t linearLoopStart = buf.getOffset();
                emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::R9);
                emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                emitAddRegReg64Raw(buf, X64Reg::R9, X64Reg::R11);
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8C);
                int32_t linearBack = static_cast<int32_t>(linearLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(linearBack));
                emitMovRegReg(lReg, X64Reg::RSI);
                buf.emit8(0xE9);
                int32_t linearOut = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(linearOut));
                size_t strideFallbackLinear = buf.getOffset();
                for (size_t patch : failJumps) {
                    buf.patch32(patch, static_cast<uint32_t>(strideFallbackLinear - (patch + 4)));
                }
                if (notPackedJump != 0) {
                    buf.patch32(notPackedJump, static_cast<uint32_t>(strideFallbackLinear - (notPackedJump + 4)));
                }
                emitSyncPinnedVars();
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            } else if (fastStrideFillCounter) {
                size_t counterLoopStart = buf.getOffset();
                emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RSI);
                emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8C);
                int32_t counterBack = static_cast<int32_t>(counterLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(counterBack));
                if (!trustedPackedStride) {
                    buf.emit8(0xE9);
                    size_t packedCounterDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t notPackedCounter = buf.getOffset();
                    buf.patch32(notPackedJump, static_cast<uint32_t>(notPackedCounter - (notPackedJump + 4)));
                    emitTestReg64Raw(buf, X64Reg::RAX);
                    strideJcc(0x85);
                    size_t genericCounterStart = buf.getOffset();
                    emitStoreIndexed64Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RSI);
                    emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                    emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                    buf.emit8(0x0F); buf.emit8(0x8C);
                    int32_t genericBack = static_cast<int32_t>(genericCounterStart - (buf.getOffset() + 4));
                    buf.emit32(static_cast<uint32_t>(genericBack));
                    size_t genericCounterDone = buf.getOffset();
                    buf.patch32(packedCounterDoneJump, static_cast<uint32_t>(genericCounterDone - (packedCounterDoneJump + 4)));
                }
                emitMovRegReg(lReg, X64Reg::RSI);
                buf.emit8(0xE9);
                int32_t counterOut = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(counterOut));
                size_t strideFallbackCounter = buf.getOffset();
                for (size_t patch : failJumps) {
                    buf.patch32(patch, static_cast<uint32_t>(strideFallbackCounter - (patch + 4)));
                }
                emitSyncPinnedVars();
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            } else {
            emitMovImm64(buf, X64Reg::R9, static_cast<uint64_t>(fastStrideFillValue));
            // Pointer and byte-stride setup for an unrolled packed store loop.
            emitMovRegReg(X64Reg::R10, X64Reg::RSI);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(2); // shl r10,2
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
            emitMovRegReg(X64Reg::R8, X64Reg::RCX);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE0); buf.emit8(2); // shl r8,2
            auto emitPackStore32 = [&](X64Reg basePtr, X64Reg src) {
                bool sh = static_cast<uint8_t>(src) >= 8;
                bool bh = static_cast<uint8_t>(basePtr) >= 8;
                if (sh || bh) buf.emit8(0x40 | (sh ? 0x04 : 0) | (bh ? 0x01 : 0));
                buf.emit8(0x89);
                buf.emit8(0x40 | ((static_cast<uint8_t>(src) & 0x7) << 3) |
                           (static_cast<uint8_t>(basePtr) & 0x7));
                buf.emit8(0);
            };
            size_t packedQuadStart = buf.getOffset();
            emitMovRegReg(X64Reg::RAX, X64Reg::RCX);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RAX);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RSI);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8D);
            size_t packedQuadExitPatch = buf.getOffset(); buf.emit32(0);
            for (int u = 0; u < 4; ++u) {
                emitPackStore32(X64Reg::R10, X64Reg::R9);
                if (u != 3) emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::R8);
            }
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::R8);
            emitMovRegReg(X64Reg::RAX, X64Reg::RCX);
            buf.emit8(0x48); buf.emit8(0xC1); buf.emit8(0xE0); buf.emit8(2); // shl rax,2
            emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RAX);
            buf.emit8(0xE9);
            int32_t packedQuadBack = static_cast<int32_t>(packedQuadStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(packedQuadBack));
            size_t packedQuadExit = buf.getOffset();
            buf.patch32(packedQuadExitPatch, static_cast<uint32_t>(packedQuadExit - (packedQuadExitPatch + 4)));
            emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8D);
            size_t packedSkipPatch = buf.getOffset(); buf.emit32(0);
            size_t packedLoopStart = buf.getOffset();
            emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::R9);
            emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
            emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8C);
            int32_t packedBack = static_cast<int32_t>(packedLoopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(packedBack));
            size_t packedDone = buf.getOffset();
            buf.patch32(packedSkipPatch, static_cast<uint32_t>(packedDone - (packedSkipPatch + 4)));
            if (!trustedPackedStride) {
                buf.emit8(0xE9);
                size_t packedJumpDone = buf.getOffset(); buf.emit32(0);
                size_t notPackedStart = buf.getOffset();
                buf.patch32(notPackedJump, static_cast<uint32_t>(notPackedStart - (notPackedJump + 4)));
                emitTestReg64Raw(buf, X64Reg::RAX);
                strideJcc(0x85);
                emitMovImm64(buf, X64Reg::R9, static_cast<uint64_t>(fastStrideFillValue));
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8D);
                size_t genericSkipPatch = buf.getOffset(); buf.emit32(0);
                size_t genericLoopStart = buf.getOffset();
                emitStoreIndexed64Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::R9);
                emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8C);
                int32_t genericBack = static_cast<int32_t>(genericLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(genericBack));
                size_t genericDone = buf.getOffset();
                buf.patch32(genericSkipPatch, static_cast<uint32_t>(genericDone - (genericSkipPatch + 4)));
                size_t strideDone = buf.getOffset();
                buf.patch32(packedJumpDone, static_cast<uint32_t>(strideDone - (packedJumpDone + 4)));
            }
            emitMovRegReg(lReg, X64Reg::RSI);
            buf.emit8(0xE9);
            int32_t strideBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(strideBack));
            size_t strideFallback = buf.getOffset();
            for (size_t patch : failJumps) {
                buf.patch32(patch, static_cast<uint32_t>(strideFallback - (patch + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
            }
        } else if (fastStringHashLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation strLoc = variables[fastStringHashStrName];
            VarLocation accLoc = variables[fastStringHashAccName];
            std::vector<size_t> failJumps;
            auto hashJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (strLoc.isRegister) emitMovRegReg(X64Reg::RDI, strLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, strLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            hashJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, strLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 4);
            hashJcc(0x85);
            emitLoadDisp32Raw(buf, X64Reg::RDX, X64Reg::RDI, -8);
            emitTestReg64Raw(buf, X64Reg::RDX);
            hashJcc(0x88);
            emitCmpRegReg64Raw(buf, rReg, X64Reg::RDX);
            hashJcc(0x8F);
            emitTestReg64Raw(buf, lReg);
            hashJcc(0x88);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, accLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 0);
            hashJcc(0x85);
            if (accLoc.isRegister) emitMovRegReg(X64Reg::RCX, accLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, accLoc.stackOffset);
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            emitMovImm64(buf, X64Reg::R8, static_cast<uint64_t>(fastStringHashBase));
            emitMovImm64(buf, X64Reg::R9, static_cast<uint64_t>(fastStringHashMod));
            buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_poly_hash));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
            if (accLoc.isRegister) emitMovRegReg(accLoc.reg, X64Reg::RAX);
            else emitStoreDisp32(buf, X64Reg::RBP, accLoc.stackOffset, X64Reg::RAX);
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(back));
            size_t fallback = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallback - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStringSumLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation strLoc = variables[fastStringSumArgName];
            VarLocation accLoc = variables[fastStringSumAccName];
            std::vector<size_t> failJumps;
            auto strJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (strLoc.isRegister) emitMovRegReg(X64Reg::RDI, strLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, strLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            strJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, strLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RCX, 4);
            strJcc(0x85);
            emitLoadDisp32Raw(buf, X64Reg::RDX, X64Reg::RDI, -8);
            emitCmpRegReg64Raw(buf, rReg, X64Reg::RDX);
            strJcc(0x8F);
            emitTestReg64Raw(buf, lReg);
            strJcc(0x88);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(accLoc.stackOffset + 8));
            buf.emit8(0);
            strJcc(0x85);
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_byte_sum));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
            if (accLoc.isRegister) {
                emitAddRegReg64Raw(buf, accLoc.reg, X64Reg::RAX);
            } else {
                emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, accLoc.stackOffset);
                emitAddRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                emitStoreDisp32(buf, X64Reg::RBP, accLoc.stackOffset, X64Reg::RCX);
            }
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(back));
            size_t fallback = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallback - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastArraySumLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation arrLoc = variables[fastArraySumArrName];
            VarLocation accLoc = variables[fastArraySumAccName];
            std::vector<size_t> failJumps;
            auto sumJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (arrLoc.isRegister) emitMovRegReg(X64Reg::RDI, arrLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, arrLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            sumJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, arrLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RCX, 5);
            sumJcc(0x85);
            emitLoadDisp32Raw(buf, X64Reg::RDX, X64Reg::RDI, -8);
            emitTestReg64Raw(buf, X64Reg::RDX);
            sumJcc(0x88);
            emitCmpRegReg64Raw(buf, rReg, X64Reg::RDX); // rReg - size; jg fail
            sumJcc(0x8F);
            emitTestReg64Raw(buf, lReg);
            sumJcc(0x88);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(accLoc.stackOffset + 8));
            buf.emit8(0);
            sumJcc(0x85);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t packedOk = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::RAX);
            sumJcc(0x85);
            size_t elemOk = buf.getOffset();
            buf.patch32(packedOk, static_cast<uint32_t>(elemOk - (packedOk + 4)));
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_sum_range));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
            if (accLoc.isRegister) {
                emitAddRegReg64Raw(buf, accLoc.reg, X64Reg::RAX);
            } else {
                emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, accLoc.stackOffset);
                emitAddRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                emitStoreDisp32(buf, X64Reg::RBP, accLoc.stackOffset, X64Reg::RCX);
            }
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(back));
            size_t fallback = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallback - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastArrayPushLiteral) {
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            std::vector<size_t> failJumps;
            auto litJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(X64Reg::RAX, rReg);
            emitSubRegRegRaw(buf, X64Reg::RAX, lReg);
            emitTestReg64Raw(buf, X64Reg::RAX);
            buf.emit8(0x0F); buf.emit8(0x8E);
            size_t emptyJumpPatch = buf.getOffset(); buf.emit32(0); // jle -> jump to loop start exit
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            litJcc(0x85);
            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            emitTestReg64Raw(buf, X64Reg::RDI);
            litJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);
            emitTestReg64Raw(buf, X64Reg::RCX);
            litJcc(0x88);
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16);
            emitMovRegReg(X64Reg::R9, X64Reg::RCX);
            emitAddRegReg64Raw(buf, X64Reg::R9, X64Reg::RAX);
            emitCmpRegReg64Raw(buf, X64Reg::R9, X64Reg::RDX);
            litJcc(0x8F);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t litPackedPathPatch = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::RAX);
            litJcc(0x85);
            // Generic int64 array fill via rep stosq
            emitMovRegReg(X64Reg::R8, X64Reg::R9);
            emitSubRegRegRaw(buf, X64Reg::R8, X64Reg::RCX);
            emitMovRegReg(X64Reg::R10, X64Reg::RCX);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(3); // shl r10,3
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
            emitMovRegReg(X64Reg::R11, X64Reg::RDI);
            emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(fastArrayPushLiteralValue));
            emitMovRegReg(X64Reg::RCX, X64Reg::R8);
            emitMovRegReg(X64Reg::RDI, X64Reg::R10);
            buf.emit8(0xFC); // cld
            buf.emit8(0xF3); buf.emit8(0x48); buf.emit8(0xAB); // rep stosq
            emitMovRegReg(X64Reg::RDI, X64Reg::R11);
            emitStoreDisp32Raw(buf, X64Reg::RDI, -8, X64Reg::R9);
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t litBackGeneric = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(litBackGeneric));
            size_t litPackedPath = buf.getOffset();
            buf.patch32(litPackedPathPatch, static_cast<uint32_t>(litPackedPath - (litPackedPathPatch + 4)));
            emitMovRegReg(X64Reg::R8, X64Reg::R9);
            emitSubRegRegRaw(buf, X64Reg::R8, X64Reg::RCX);
            emitMovRegReg(X64Reg::R10, X64Reg::RCX);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(2); // shl r10,2
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
            emitMovRegReg(X64Reg::R11, X64Reg::RDI);
            buf.emit8(0xB8); // mov eax, imm32
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(fastArrayPushLiteralValue)));
            emitMovRegReg(X64Reg::RCX, X64Reg::R8);
            emitMovRegReg(X64Reg::RDI, X64Reg::R10);
            buf.emit8(0xFC); // cld
            buf.emit8(0xF3); buf.emit8(0xAB); // rep stosd
            emitMovRegReg(X64Reg::RDI, X64Reg::R11);
            emitStoreDisp32Raw(buf, X64Reg::RDI, -8, X64Reg::R9);
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t litBackLoop = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(litBackLoop));
            size_t litSuccessTarget = buf.getOffset();
            buf.patch32(emptyJumpPatch, static_cast<uint32_t>(litSuccessTarget - (emptyJumpPatch + 4)));
            buf.emit8(0xE9);
            int32_t emptyBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(emptyBack));
            size_t litFallback = buf.getOffset();
            for (size_t pt : failJumps) buf.patch32(pt, static_cast<uint32_t>(litFallback - (pt + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastArrayPushExprLoop) {
            constexpr int PUSH_EXPR_BLOCK = 8;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            emitMovRegReg(diffReg, rReg);
            emitSubRegRegRaw(buf, diffReg, lReg);
            emitCmpRegImm32Raw(buf, diffReg, PUSH_EXPR_BLOCK);
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset(); buf.emit32(0);
            freeReg(diffReg);

            const X64Reg baseReg = X64Reg::RDI;
            const X64Reg idxReg = X64Reg::RSI;
            const X64Reg tempReg = X64Reg::R11;
            regInUse[static_cast<int>(baseReg)] = true;
            regInUse[static_cast<int>(idxReg)] = true;
            regInUse[static_cast<int>(tempReg)] = true;
            regPinned[static_cast<int>(baseReg)] = true;
            regPinned[static_cast<int>(idxReg)] = true;
            regPinned[static_cast<int>(tempReg)] = true;
            std::vector<size_t> midSlowJumps;
            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(baseReg, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, baseReg, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            buf.emit8(0x0F); buf.emit8(0x85);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitTestReg64Raw(buf, baseReg);
            buf.emit8(0x0F); buf.emit8(0x84);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32Raw(buf, idxReg, baseReg, -8);
            emitTestReg64Raw(buf, idxReg);
            buf.emit8(0x0F); buf.emit8(0x88);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32Raw(buf, tempReg, baseReg, -16);
            emitAddRegImm32Raw(buf, idxReg, PUSH_EXPR_BLOCK);
            emitCmpRegReg64Raw(buf, idxReg, tempReg);
            buf.emit8(0x0F); buf.emit8(0x8F);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitAddRegImm32Raw(buf, idxReg, -PUSH_EXPR_BLOCK);
            emitLoadDisp8_32Raw(buf, tempReg, baseReg, -20);
            emitCmpRegImm32Raw(buf, tempReg, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            buf.emit8(0x0F); buf.emit8(0x85);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);

            for (int u = 0; u < PUSH_EXPR_BLOCK; ++u) {
                JITValue val = compileExpr(ast, fastArrayPushArg);
                if (!fastArrayPushFitsI32) {
                    emitMovsxdReg32Raw(buf, tempReg, val.valueReg);
                    emitCmpRegReg64Raw(buf, tempReg, val.valueReg);
                    buf.emit8(0x0F); buf.emit8(0x85);
                    midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
                }
                emitStoreIndexed32Raw(buf, baseReg, idxReg, val.valueReg);
                emitAddRegImm32Raw(buf, idxReg, 1);
                emitAddRegImm32Raw(buf, lReg, 1);
                freeReg(val.valueReg);
                if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
            }
            emitStoreDisp32Raw(buf, baseReg, -8, idxReg);
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

            size_t scalarStartPos = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStartPos - (scalarJumpPatch + 4)));
            for (size_t p : midSlowJumps) {
                buf.patch32(p, static_cast<uint32_t>(scalarStartPos - (p + 4)));
            }
            // Remaining (< PUSH_EXPR_BLOCK) iterations execute in an inline machine loop
            // instead of falling back to runtime push calls.
            std::vector<size_t> eValBails;
            std::vector<size_t> eFitBails;
            auto evJcc = [&](std::vector<size_t>& list, uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                list.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(baseReg, rReg);
            emitSubRegRegRaw(buf, baseReg, lReg);
            buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0); // test rax,rax
            evJcc(eValBails, 0x8E); // jle bail
            emitMovRegReg(X64Reg::RDX, baseReg); // remaining
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            evJcc(eValBails, 0x85);
            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(baseReg, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, baseReg, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            emitTestReg64Raw(buf, baseReg);
            evJcc(eValBails, 0x84);
            emitLoadDisp32(buf, idxReg, baseReg, -8);
            emitTestReg64Raw(buf, idxReg);
            evJcc(eValBails, 0x88);
            emitLoadDisp32(buf, tempReg, baseReg, -16);
            emitMovRegReg(X64Reg::RAX, idxReg);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, tempReg);
            evJcc(eValBails, 0x8F); // jg bail
            emitLoadDisp8_32Raw(buf, tempReg, baseReg, -20);
            emitCmpRegImm32Raw(buf, tempReg, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            evJcc(eValBails, 0x85);
            size_t eTailLoop = buf.getOffset();
            JITValue val = compileExpr(ast, fastArrayPushArg);
            if (!fastArrayPushFitsI32) {
                emitMovsxdReg32Raw(buf, tempReg, val.valueReg);
                emitCmpRegReg64Raw(buf, tempReg, val.valueReg);
                evJcc(eFitBails, 0x85);
            }
            emitStoreIndexed32Raw(buf, baseReg, idxReg, val.valueReg);
            emitAddRegImm32Raw(buf, idxReg, 1);
            emitAddRegImm32Raw(buf, lReg, 1);
            freeReg(val.valueReg);
            if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
            emitCmpRegReg64Raw(buf, lReg, rReg);
            buf.emit8(0x0F); buf.emit8(0x8C);
            int32_t eBack = static_cast<int32_t>(eTailLoop - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(eBack));
            emitStoreDisp32Raw(buf, baseReg, -8, idxReg);
            buf.emit8(0xE9);
            size_t eTailSuccess = buf.getOffset(); buf.emit32(0);
            size_t eFitBailLabel = buf.getOffset();
            for (size_t pt : eFitBails) buf.patch32(pt, static_cast<uint32_t>(eFitBailLabel - (pt + 4)));
            emitStoreDisp32Raw(buf, baseReg, -8, idxReg);
            buf.emit8(0xE9);
            size_t eFitToFallback = buf.getOffset(); buf.emit32(0);
            size_t eFallbackLabel = buf.getOffset();
            for (size_t pt : eValBails) buf.patch32(pt, static_cast<uint32_t>(eFallbackLabel - (pt + 4)));
            buf.patch32(eFitToFallback, static_cast<uint32_t>(eFallbackLabel - (eFitToFallback + 4)));
            regPinned[static_cast<int>(baseReg)] = false;
            regPinned[static_cast<int>(idxReg)] = false;
            regPinned[static_cast<int>(tempReg)] = false;
            regInUse[static_cast<int>(baseReg)] = false;
            regInUse[static_cast<int>(idxReg)] = false;
            regInUse[static_cast<int>(tempReg)] = false;
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
            size_t eBranchEnd = buf.getOffset();
            buf.patch32(eTailSuccess, static_cast<uint32_t>(eBranchEnd - (eTailSuccess + 4)));
        } else if (fastArrayPushLoop) {
            // Specialized block loop for the canonical counted int-array push pattern:
            // while (k < limit) { arr.push(k); k = k + 1 }
            // Runs ARRAY_PUSH_BLOCK pushes per capacity/type check and updates size once.
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset();
            buf.emit32(0);
            freeReg(diffReg);


            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            // Receiver dynamic type must be ARRAY (5).
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t typeSlowPatch = buf.getOffset(); buf.emit32(0);

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x4F); buf.emit8(0xF8); // mov rcx, [rdi-8] size
            buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
            buf.emit8(0x0F); buf.emit8(0x88); // js slow (forwarded alias)
            size_t sizeSlowPatch = buf.getOffset(); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x57); buf.emit8(0xF0); // mov rdx, [rdi-16] capacity
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0x41); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK)); // lea rax,[rcx+64]
            buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD0); // cmp rax, rdx
            buf.emit8(0x0F); buf.emit8(0x8F); // jg slow
            size_t capSlowPatch = buf.getOffset(); buf.emit32(0);

            buf.emit8(0x81); buf.emit8(0x7F); buf.emit8(0xEC);
            buf.emit32(static_cast<uint32_t>(JIT_ARRAY_PACKED_INT)); // cmpl $254, [rdi-20] elemType
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t elemSlowPatch = buf.getOffset(); buf.emit32(0);

            std::vector<size_t> rangeSlowPatches;
            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC0); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK - 1)); // rax = last
            buf.emit8(0x48); buf.emit8(0x3D); buf.emit32(0x7FFFFFFFu); // cmp rax, INT32_MAX
            buf.emit8(0x0F); buf.emit8(0x8F);
            rangeSlowPatches.push_back(buf.getOffset()); buf.emit32(0);
            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x48); buf.emit8(0x3D); buf.emit32(0x80000000u); // cmp rax, -2147483648
            buf.emit8(0x0F); buf.emit8(0x8C);
            rangeSlowPatches.push_back(buf.getOffset()); buf.emit32(0);

            // r9 = data + size*4
            buf.emit8(0x4C); buf.emit8(0x8D); buf.emit8(0x0C); buf.emit8(0x8F);
            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x4C); buf.emit8(0x8D); buf.emit8(0x40); buf.emit8(0x01); // lea r8, [rax+1]
            buf.emit8(0x4C); buf.emit8(0x8D); buf.emit8(0x50); buf.emit8(0x02); // lea r10, [rax+2]
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0x48); buf.emit8(0x03); // lea rcx, [rax+3]
            auto emitStoreR9 = [&](int off, X64Reg src) {
                uint8_t code = static_cast<uint8_t>(src) & 0x7;
                bool hi = static_cast<uint8_t>(src) >= 8;
                buf.emit8(0x41 | (hi ? 0x04 : 0));
                buf.emit8(0x89);
                if (off == 0) {
                    buf.emit8((code << 3) | 0x01);
                } else {
                    buf.emit8(0x40 | (code << 3) | 0x01);
                    buf.emit8(static_cast<uint8_t>(off));
                }
            };
            constexpr int GROUPS = ARRAY_PUSH_BLOCK / 4;
            for (int g = 0; g < GROUPS; ++g) {
                emitStoreR9(0, X64Reg::RAX);
                emitStoreR9(4, X64Reg::R8);
                emitStoreR9(8, X64Reg::R10);
                emitStoreR9(12, X64Reg::RCX);
                if (g + 1 < GROUPS) {
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC0); buf.emit8(0x04); // add rax, 4
                    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC0); buf.emit8(0x04); // add r8, 4
                    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC2); buf.emit8(0x04); // add r10, 4
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC1); buf.emit8(0x04); // add rcx, 4
                    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC1); buf.emit8(0x10); // add r9, 16
                }
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0x47); buf.emit8(0xF8); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK)); // add qword [rdi-8], 64
            bool cHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (cHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7)); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK)); // add counter, 64
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStart - (scalarJumpPatch + 4)));
            buf.patch32(typeSlowPatch, static_cast<uint32_t>(scalarStart - (typeSlowPatch + 4)));
            buf.patch32(capSlowPatch, static_cast<uint32_t>(scalarStart - (capSlowPatch + 4)));
            buf.patch32(elemSlowPatch, static_cast<uint32_t>(scalarStart - (elemSlowPatch + 4)));
            for (size_t p : rangeSlowPatches) {
                buf.patch32(p, static_cast<uint32_t>(scalarStart - (p + 4)));
            }
            buf.patch32(sizeSlowPatch, static_cast<uint32_t>(scalarStart - (sizeSlowPatch + 4)));
            // Fast inline loop for the remaining (< 64) canonical counter pushes.
            {
                std::vector<size_t> cBails;
                auto cJcc = [&](uint8_t opcode) {
                    buf.emit8(0x0F); buf.emit8(opcode);
                    cBails.push_back(buf.getOffset()); buf.emit32(0);
                };
                emitMovRegReg(X64Reg::R8, rReg);
                emitSubRegRegRaw(buf, X64Reg::R8, lReg);
                emitTestReg64Raw(buf, X64Reg::R8);
                cJcc(0x8E);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
                buf.emit8(5);
                cJcc(0x85);
                if (fastPushRecvLoc.isRegister) {
                    emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
                } else {
                    emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
                }
                emitTestReg64Raw(buf, X64Reg::RDI);
                cJcc(0x84);
                emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);
                emitTestReg64Raw(buf, X64Reg::RCX);
                cJcc(0x88);
                emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16);
                emitMovRegReg(X64Reg::RAX, X64Reg::RCX);
                emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::R8);
                emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
                cJcc(0x8F);
                emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
                cJcc(0x85);
                emitMovImm64(buf, X64Reg::RDX, 0xFFFFFFFF80000000ULL);
                emitCmpRegReg64Raw(buf, lReg, X64Reg::RDX);
                cJcc(0x8C);
                emitMovRegReg(X64Reg::RAX, rReg);
                emitAddRegImm32Raw(buf, X64Reg::RAX, -1);
                buf.emit8(0x48); buf.emit8(0x3D);
                buf.emit32(0x7FFFFFFFu);
                cJcc(0x8F);
                emitMovRegReg(X64Reg::RAX, lReg);
                emitMovRegReg(X64Reg::R10, X64Reg::RCX);
                buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(2); // shl r10,2
                emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
                size_t cLoop = buf.getOffset();
                buf.emit8(0x41); buf.emit8(0x89); buf.emit8(0x02); // mov [r10], eax (value in rax)
                emitAddRegImm32Raw(buf, X64Reg::RAX, 1);
                emitAddRegImm32Raw(buf, X64Reg::R10, 4);
                emitAddRegImm32Raw(buf, X64Reg::R8, -1);
                emitTestReg64Raw(buf, X64Reg::R8);
                buf.emit8(0x0F); buf.emit8(0x85);
                int32_t cBack = static_cast<int32_t>(cLoop - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(cBack));
                emitMovRegReg(X64Reg::RAX, rReg);
                emitSubRegRegRaw(buf, X64Reg::RAX, lReg);
                emitAddRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                emitStoreDisp32Raw(buf, X64Reg::RDI, -8, X64Reg::RCX);
                emitMovRegReg(lReg, rReg);
                buf.emit8(0xE9);
                size_t cSuccess = buf.getOffset(); buf.emit32(0);
                size_t cFallback = buf.getOffset();
                for (size_t pt : cBails) buf.patch32(pt, static_cast<uint32_t>(cFallback - (pt + 4)));
                emitSyncPinnedVars();
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
                size_t cBranchEnd = buf.getOffset();
                buf.patch32(cSuccess, static_cast<uint32_t>(cBranchEnd - (cSuccess + 4)));
            }
        } else if (fastGenericAppendLoop) {
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastGenericFlagSlot));
            buf.emit8(0);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t scalarGenericJump = buf.getOffset(); buf.emit32(0);
            emitSyncPinnedVars();
            JITValue rhsVal = compileExpr(ast, fastGenericRhs);
            int32_t rhsValSlot = allocateStackSlot();
            int32_t rhsTypeSlot = rhsValSlot + 8;
            emitStoreDisp32(buf, X64Reg::RBP, rhsValSlot, rhsVal.valueReg);
            emitStoreDisp32(buf, X64Reg::RBP, rhsTypeSlot, rhsVal.typeReg);
            freeReg(rhsVal.valueReg);
            freeReg(rhsVal.typeReg);
            emitGCSafepoint();
            emitSyncPinnedVars();
            if (fastGenericLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastGenericLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastGenericLoc.stackOffset);
            }
            emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, rhsValSlot);
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RBP, rhsTypeSlot);
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_add_any));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
            if (fastGenericLoc.isRegister) {
                emitMovRegReg(fastGenericLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastGenericLoc.stackOffset, X64Reg::RAX);
            }
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(1);
            buf.emit8(0xE9);
            int32_t genericBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(genericBack));
            size_t scalarGenericStart = buf.getOffset();
            buf.patch32(scalarGenericJump, static_cast<uint32_t>(scalarGenericStart - (scalarGenericJump + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastIntAccumLoop) {
            constexpr int ACC_BLOCK = 8;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(ACC_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarPatch = buf.getOffset(); buf.emit32(0);
            freeReg(diffReg);
            X64Reg accReg = variables[fastIntAccumName].reg;
            X64Reg scratch = X64Reg::RSP;
            if (fastIntAccumMasked) scratch = allocateReg();
            auto emitAddAccumBlock = [&](X64Reg baseReg, X64Reg valueReg) {
                uint8_t a = static_cast<uint8_t>(baseReg);
                uint8_t v = static_cast<uint8_t>(valueReg);
                bool ah = a >= 8;
                bool vh = v >= 8;
                buf.emit8(0x48 | (ah ? 0x04 : 0) | (vh ? 0x02 : 0) | (ah ? 0x01 : 0));
                buf.emit8(0x8D);
                buf.emit8(0x40 | ((a & 0x7) << 3) | 0x04);
                buf.emit8(0xC0 | ((v & 0x7) << 3) | (a & 0x7));
                buf.emit8(static_cast<uint8_t>(ACC_BLOCK * (ACC_BLOCK - 1) / 2));
            };
            auto emitAdvanceCounter = [&]() {
                buf.emit8(0x48 | (lHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
                buf.emit8(static_cast<uint8_t>(ACC_BLOCK));
            };
            bool fastBlockSum = !fastIntAccumMasked ||
                (fastIntAccumMask >= static_cast<uint64_t>(ACC_BLOCK - 1));
            if (fastBlockSum) {
                size_t wrapPatch = 0;
                bool hasWrapCheck = false;
                if (fastIntAccumMasked) {
                    emitMovRegReg(scratch, lReg);
                    bool sh = static_cast<uint8_t>(scratch) >= 8;
                    buf.emit8(0x48 | (sh ? 0x01 : 0));
                    buf.emit8(0x81);
                    buf.emit8(0xE0 | (static_cast<uint8_t>(scratch) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastIntAccumMask));
                    buf.emit8(0x48 | (sh ? 0x01 : 0));
                    buf.emit8(0x81);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(scratch) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastIntAccumMask - (ACC_BLOCK - 1)));
                    buf.emit8(0x0F); buf.emit8(0x87);
                    wrapPatch = buf.getOffset(); buf.emit32(0);
                    hasWrapCheck = true;
                    emitAddAccumBlock(accReg, scratch);
                } else {
                    emitAddAccumBlock(accReg, lReg);
                }
                emitAdvanceCounter();
                buf.emit8(0xE9);
                int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(fastBack));
                size_t scalarStart = buf.getOffset();
                buf.patch32(scalarPatch, static_cast<uint32_t>(scalarStart - (scalarPatch + 4)));
                if (hasWrapCheck) {
                    buf.patch32(wrapPatch, static_cast<uint32_t>(scalarStart - (wrapPatch + 4)));
                }
                if (fastIntAccumMasked) freeReg(scratch);
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            } else {
                for (int u = 0; u < ACC_BLOCK; ++u) {
                    emitMovRegReg(scratch, lReg);
                    bool sh = static_cast<uint8_t>(scratch) >= 8;
                    buf.emit8(0x48 | (sh ? 0x01 : 0));
                    buf.emit8(0x81);
                    buf.emit8(0xE0 | (static_cast<uint8_t>(scratch) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastIntAccumMask));
                    bool dh = static_cast<uint8_t>(accReg) >= 8;
                    buf.emit8(0x48 | (sh ? 0x04 : 0) | (dh ? 0x01 : 0));
                    buf.emit8(0x01);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(scratch) & 0x7) << 3) |
                                      (static_cast<uint8_t>(accReg) & 0x7));
                    buf.emit8(0x48 | (lHigh ? 0x01 : 0));
                    buf.emit8(0xFF);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
                }
                freeReg(scratch);
                buf.emit8(0xE9);
                int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(fastBack));
                size_t scalarStart = buf.getOffset();
                buf.patch32(scalarPatch, static_cast<uint32_t>(scalarStart - (scalarPatch + 4)));
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            }
        } else if (fastStructAccumLoop) {
            constexpr int ACC_BLOCK = 8;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(ACC_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarPatch = buf.getOffset(); buf.emit32(0);
            freeReg(diffReg);
            X64Reg objReg = variables[fastStructAccumObjName].reg;
            X64Reg totalReg = variables[fastStructAccumTotalName].reg;
            X64Reg scratch = allocateReg();
            buf.emit8(0x48); buf.emit8(0x83);
            buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStructAccumObjLoc.stackOffset + 8));
            buf.emit8(7);
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t typeBadPatch = buf.getOffset(); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83);
            buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStructAccumTotalLoc.stackOffset + 8));
            buf.emit8(0);
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t totalTypeBadPatch = buf.getOffset(); buf.emit32(0);
            emitXorReg(buf, scratch);
            emitStoreDisp32(buf, objReg, fastStructAccumFieldOffset + 8, scratch);
            for (int u = 0; u < ACC_BLOCK; ++u) {
                X64Reg valueReg = lReg;
                if (fastStructAccumMul != 1) {
                    bool sh = static_cast<uint8_t>(scratch) >= 8;
                    buf.emit8(0x48 | (sh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
                    buf.emit8(0x69);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(scratch) & 0x7) << 3) |
                                      (static_cast<uint8_t>(lReg) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastStructAccumMul));
                    valueReg = scratch;
                }
                emitStoreDisp32(buf, objReg, fastStructAccumFieldOffset, valueReg);
                bool vh = static_cast<uint8_t>(valueReg) >= 8;
                bool th = static_cast<uint8_t>(totalReg) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0) | (th ? 0x01 : 0));
                buf.emit8(0x01);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3) |
                                  (static_cast<uint8_t>(totalReg) & 0x7));
                buf.emit8(0x48 | (lHigh ? 0x01 : 0));
                buf.emit8(0xFF);
                buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            }
            freeReg(scratch);
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));
            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarPatch, static_cast<uint32_t>(scalarStart - (scalarPatch + 4)));
            buf.patch32(typeBadPatch, static_cast<uint32_t>(scalarStart - (typeBadPatch + 4)));
            buf.patch32(totalTypeBadPatch, static_cast<uint32_t>(scalarStart - (totalTypeBadPatch + 4)));
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastBlockLoop) {
            // Block-counted fast loop: one distance check per block iteration.
            constexpr int PACKED_FLOAT_BLOCK = 64;
            const int blockFactor = packedFloat.active ? PACKED_FLOAT_BLOCK : FAST_BLOCK_FACTOR;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            // mov diffReg, limitReg
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            // sub diffReg, counterReg
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            // cmp diffReg, blockFactor
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(blockFactor));
            // jl scalar tail
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset();
            buf.emit32(0);
            freeReg(diffReg);

            if (packedFloat.active) {
                uint8_t cIdx = static_cast<uint8_t>(packedFloat.constXMM) -
                               static_cast<uint8_t>(X64Reg::XMM0);
                for (int u = 0; u < blockFactor / 2; ++u) {
                    X64Reg pairXMM = packedFloat.pairs[static_cast<size_t>(u) % packedFloat.pairs.size()];
                    uint8_t pIdx = static_cast<uint8_t>(pairXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x58); // addpd pair, const
                    buf.emit8(0xC0 | (pIdx << 3) | cIdx);
                }
                bool cHigh = static_cast<uint8_t>(lReg) >= 8;
                buf.emit8(0x48 | (cHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
                buf.emit8(static_cast<uint8_t>(blockFactor));
            } else {
                for (int u = 0; u < blockFactor; ++u) {
                    selectAccumulatorRegs(u);
                    if (!(skipCounterInFastBlock && bodyOnlyCounterIncrement)) {
                        emitFastBodyIteration();
                    }
                }
                if (skipCounterInFastBlock) {
                    X64Reg cReg = variables[ast.get(cond.left).name].reg;
                    bool cHigh = static_cast<uint8_t>(cReg) >= 8;
                    buf.emit8(0x48 | (cHigh ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(cReg) & 0x7));
                    buf.emit8(static_cast<uint8_t>(blockFactor));
                }
                selectAccumulatorRegs(0);
            }
            // jmp fast loop start
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStart - (scalarJumpPatch + 4)));
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (allowGenericUnroll) {
            // Unrolled loop body with accumulator interleaving
            for (int u = 0; u < UNROLL_FACTOR; ++u) {
                selectAccumulatorRegs(u);
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
                
                // After each unrolled body except the last, check if we've exceeded limit
                if (u < UNROLL_FACTOR - 1) {
                    X64Reg lReg = variables[ast.get(cond.left).name].reg;
                    X64Reg rReg = variables[ast.get(cond.right).name].reg;
                    bool lHigh = static_cast<uint8_t>(lReg) >= 8;
                    bool rHigh = static_cast<uint8_t>(rReg) >= 8;
                    
                    buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
                    buf.emit8(0x39);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(lReg) & 0x7));
                    
                    uint8_t jccOpcode2 = 0;
                    switch (cond.binaryOp) {
                        case BinaryOp::LT:  jccOpcode2 = 0x8D; break;
                        case BinaryOp::GT:  jccOpcode2 = 0x8E; break;
                        case BinaryOp::LTE: jccOpcode2 = 0x8F; break;
                        case BinaryOp::GTE: jccOpcode2 = 0x8C; break;
                        default: break;
                    }
                    
                    buf.emit8(0x0F);
                    buf.emit8(jccOpcode2);
                    size_t earlyExitPatch = buf.getOffset();
                    buf.emit32(0);
                    unrollExitPatches.push_back(earlyExitPatch);
                }
            }
            selectAccumulatorRegs(0);
        } else {
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        }
    } else {
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }
    }

    LoopContext finishedWhileCtx = std::move(loopStack.back());
    loopStack.pop_back();

    for (size_t patchOffset : finishedWhileCtx.continuePatches) {
        buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopStart - (patchOffset + 4))));
    }
    
    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));
    
    // loop_end: patch the jz
    size_t loopEnd = buf.getOffset();
    int32_t jzOffset = static_cast<int32_t>(loopEnd - (jzPatch + 4));
    buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));

    // Patch early exit points from unrolled loop iterations
    for (size_t patchOffset : unrollExitPatches) {
        int32_t earlyExitOffset = static_cast<int32_t>(loopEnd - (patchOffset + 4));
        buf.patch32(patchOffset, static_cast<uint32_t>(earlyExitOffset));
    }

    for (size_t patchOffset : finishedWhileCtx.breakPatches) {
        buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopEnd - (patchOffset + 4))));
    }

    if (packedFloat.active) {
        uint8_t pIdx = static_cast<uint8_t>(packedFloat.primaryXMM) -
                       static_cast<uint8_t>(X64Reg::XMM0);
        for (X64Reg pairXMM : packedFloat.pairs) {
            uint8_t pairIdx = static_cast<uint8_t>(pairXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            // addsd primary, pair (low lane)
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
            buf.emit8(0xC0 | (pIdx << 3) | pairIdx);
            // movhlps xmm0, pair (high lane into low scratch)
            buf.emit8(0x0F); buf.emit8(0x12); buf.emit8(0xC0 | pairIdx);
            // addsd primary, xmm0
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
            buf.emit8(0xC0 | (pIdx << 3));
            freeXMMReg(pairXMM);
        }
    }

    // Merge shadow accumulators into primary: addsd primary, shadow
    for (const auto& sa : shadowAccums) {
        uint8_t pIdx = static_cast<uint8_t>(sa.primaryXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        for (X64Reg shadowXMM : sa.shadows) {
            uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
            buf.emit8(0xC0 | (pIdx << 3) | sIdx);
            freeXMMReg(shadowXMM);
        }
    }

    activePinnedSync = previousPinnedSync;

    // Restore Pinned Variables and Store back to stack
    if (counterPinned && counterNewPin) {
        emitStoreDisp32(buf, X64Reg::RBP, oldCounterLoc.stackOffset, counterPinReg);
        variables[pinnedCounter] = oldCounterLoc;
        regInUse[static_cast<int>(counterPinReg)] = false;
        regPinned[static_cast<int>(counterPinReg)] = false;
    }
    if (limitPinned && limitNewPin) {
        emitStoreDisp32(buf, X64Reg::RBP, oldLimitLoc.stackOffset, limitPinReg);
        variables[pinnedLimit] = oldLimitLoc;
        regInUse[static_cast<int>(limitPinReg)] = false;
        regPinned[static_cast<int>(limitPinReg)] = false;
    }

    // Restore dynamically pinned variables to stack context
    for (const auto& pv : dynamicPins) {
        bool regHigh = static_cast<uint8_t>(pv.reg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(pv.reg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));
        variables[pv.name] = pv.oldLoc;
        regInUse[static_cast<int>(pv.reg)] = false;
        regPinned[static_cast<int>(pv.reg)] = false;
    }

    // Callee-saved registers restored in emitEpilogue

    // Restore XMM-pinned float variables to stack
    for (const auto& xpv : xmmPins) {
        uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
        int32_t offset = xpv.oldLoc.stackOffset;

        // movsd [rbp + offset], xmmN
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
        buf.emit8(0x85 | (xmmIdx << 3));
        buf.emit32(static_cast<uint32_t>(offset));

        variables[xpv.name] = xpv.oldLoc;
        freeXMMReg(xpv.xmmReg);
    }

    // Release hoisted float constant XMM registers
    for (const auto& hc : hoistedFloatConstants) {
        freeXMMReg(hc.second);
    }
    hoistedFloatConstants = prevHoistedConstants;

    // Intersect post-loop static types with loop-entry invariant types (loop may run 0 times)
    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };
    intersectSet(knownIntVars, loopEntryInt);
    intersectSet(knownNonNegVars, loopEntryNonNeg);
    intersectSet(knownPositiveVars, loopEntryPositive);
    intersectSet(knownFloatVars, loopEntryFloat);
    intersectSet(knownStringVars, loopEntryStr);
    intersectSet(knownIntArrayVars, loopEntryIntArr);
    intersectSet(knownPackedIntArrayVars, loopEntryPackedArr);
}

// Compile for loop (supports Range iteration) - fully optimized with register pinning,
// dynamic variable allocation, inline condition, and loop unrolling.
void JIT::compileFor(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    const std::string& iterName = node.name;

    if (node.left == INVALID_NODE) return;

    invalidateLoopStaticTypes(ast, node.right);
    knownPackedIntArrayVars.clear();
    auto loopEntryInt = knownIntVars;
    auto loopEntryNonNeg = knownNonNegVars;
    auto loopEntryPositive = knownPositiveVars;
    auto loopEntryFloat = knownFloatVars;
    auto loopEntryStr = knownStringVars;
    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };

    const ASTNode& iterable = ast.get(node.left);

    // Check if iterable is Range() call
    bool isRange = false;
    if (iterable.type == NodeType::CALL && iterable.left != INVALID_NODE) {
        const ASTNode& callee = ast.get(iterable.left);
        if (callee.type == NodeType::IDENTIFIER && callee.name == "Range" && iterable.children.size() >= 2) {
            isRange = true;
        }
    }

    if (!isRange) {
        CodeBuffer& buf = codegen.getCode();
        
        // Evaluate collection expression
        JITValue collVal = compileExpr(ast, node.left);
        
        int32_t collSlot = allocateStackSlot();
        int32_t collTypeSlot = allocateStackSlot();
        int32_t idxSlot = allocateStackSlot();
        int32_t limitSlot = allocateStackSlot();
        int32_t iterSlot = allocateStackSlot();
        
        // Save collVal to [rbp + collSlot] and [rbp + collTypeSlot]
        bool collValHigh = static_cast<uint8_t>(collVal.valueReg) >= 8;
        buf.emit8(0x48 | (collValHigh ? 0x04 : 0));
        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(collVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        bool collTypeHigh = static_cast<uint8_t>(collVal.typeReg) >= 8;
        buf.emit8(0x48 | (collTypeHigh ? 0x04 : 0));
        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(collVal.typeReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        
        freeReg(collVal.valueReg);
        freeReg(collVal.typeReg);
        
        // Check if coll is MAP (type tag == 6). If so, convert to keys array via jit_map_keys
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        buf.emit8(6);
        buf.emit8(0x75); // jne not_map
        size_t notMapPatch = buf.getOffset();
        buf.emit8(0);
        
        // Save scratch
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // call jit_map_keys
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_map_keys));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // mov [rbp + collSlot], rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // mov qword ptr [rbp + collTypeSlot], 5
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        buf.emit32(5);
        
        size_t notMapTarget = buf.getOffset();
        buf.patch8(notMapPatch, static_cast<uint8_t>(notMapTarget - (notMapPatch + 1)));
        
        // Query length: jit_len([rbp + collSlot], [rbp + collTypeSlot])
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // mov rsi, [rbp + collTypeSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        
        // call jit_len
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_len));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // mov [rbp + limitSlot], rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(limitSlot));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // Initialize idx = 0: mov qword ptr [rbp + idxSlot], 0
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        buf.emit32(0);
        
        // Setup iteration variable
        VarLocation iterLoc;
        iterLoc.stackOffset = iterSlot;
        iterLoc.isRegister = false;
        
        auto savedIter = variables.find(iterName);
        bool hadIter = (savedIter != variables.end());
        VarLocation oldIterLoc = hadIter ? savedIter->second : iterLoc;
        variables[iterName] = iterLoc;
        
        // Loop start alignment
        while (buf.getOffset() % 16 != 0) {
            buf.emit8(0x90);
        }
        size_t loopStart = buf.getOffset();
        
        // Loop condition: cmp idx, limit; jge loopEnd
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85); // mov rax, [rbp + idxSlot]
        buf.emit32(static_cast<uint32_t>(idxSlot));
        buf.emit8(0x48); buf.emit8(0x3B); buf.emit8(0x85); // cmp rax, [rbp + limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D); // jge rel32
        size_t jgePatch = buf.getOffset();
        buf.emit32(0);
        
        // Fetch element: jit_array_get([rbp + collSlot], [rbp + idxSlot])
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // mov rsi, [rbp + idxSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        
        // call jit_array_get
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_array_get));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // Store element value to [rbp + iterSlot]
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(iterSlot));
        
        // Store element type to [rbp + iterSlot + 8]
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(iterSlot + 8));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // Collection iterator elements can have arbitrary runtime types
        knownIntVars.erase(iterName);
        knownNonNegVars.erase(iterName);
        knownPositiveVars.erase(iterName);
        knownFloatVars.erase(iterName);
        knownStringVars.erase(iterName);

        LoopContext collLoopCtx;
        collLoopCtx.finallyDepth = activeFinallyBlocks.size();
        collLoopCtx.tryDepth = tryFrameDepth;
        loopStack.push_back(std::move(collLoopCtx));

        // Compile loop body
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }

        LoopContext finishedCollCtx = std::move(loopStack.back());
        loopStack.pop_back();

        size_t continueTarget = buf.getOffset();
        for (size_t patchOffset : finishedCollCtx.continuePatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(continueTarget - (patchOffset + 4))));
        }
        
        // Increment idx: inc qword ptr [rbp + idxSlot]
        buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        
        // jmp loopStart
        buf.emit8(0xE9);
        int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
        buf.emit32(static_cast<uint32_t>(jumpBack));
        
        // Patch loop exit
        size_t loopEnd = buf.getOffset();
        buf.patch32(jgePatch, static_cast<int32_t>(loopEnd - (jgePatch + 4)));
        for (size_t patchOffset : finishedCollCtx.breakPatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopEnd - (patchOffset + 4))));
        }
        
        // Cleanup iterator variable and restore loop-invariant static types
        intersectSet(knownIntVars, loopEntryInt);
        intersectSet(knownFloatVars, loopEntryFloat);
        intersectSet(knownStringVars, loopEntryStr);
        if (hadIter) {
            variables[iterName] = oldIterLoc;
        } else {
            variables.erase(iterName);
            knownIntVars.erase(iterName);
            knownNonNegVars.erase(iterName);
            knownPositiveVars.erase(iterName);
        knownPositiveVars.erase(iterName);
            knownFloatVars.erase(iterName);
            knownStringVars.erase(iterName);
        }
        
        return;
    }

    CodeBuffer& buf = codegen.getCode();

    // --- Phase 1: Iterator and Limit Setup ---

    // Allocate stack slot for iterator (needed for type tag and post-loop restore)
    VarLocation iterLoc;
    iterLoc.stackOffset = allocateStackSlot();
    iterLoc.isRegister = false;

    // Compile start value and spill to iterLoc before evaluating end value
    // so arbitrary function calls inside endVal never clobber startVal
    JITValue startVal = compileExpr(ast, iterable.children[0]);
    {
        bool regHigh = static_cast<uint8_t>(startVal.valueReg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(startVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    }
    freeReg(startVal.valueReg);
    freeReg(startVal.typeReg);

    JITValue endVal = compileExpr(ast, iterable.children[1]);

    // Store iterator type tag (INT = 0)
    // mov qword [rbp + offset + 8], 0
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset + 8));
    buf.emit32(0);

    // --- Call Detection and Variable Frequency Analysis ---
    std::unordered_map<std::string, int> varFreq;
    bool loopHasCalls = false;
    bool loopHasNestedLoops = false;
    std::function<void(NodeIndex)> scanAST = [&](NodeIndex currIdx) {
        if (currIdx == INVALID_NODE) return;
        const ASTNode& currNode = ast.get(currIdx);
        if (currNode.type == NodeType::CALL ||
            currNode.type == NodeType::INDEX_ACCESS ||
            currNode.type == NodeType::INDEX_ASSIGN ||
            currNode.type == NodeType::MEMBER_ACCESS ||
            currNode.type == NodeType::ARRAY_LITERAL ||
            currNode.type == NodeType::MAP_LITERAL ||
            currNode.type == NodeType::STRUCT_INIT ||
            currNode.type == NodeType::THROW_STMT ||
            currNode.type == NodeType::TRY_STMT ||
            currNode.type == NodeType::RETURN_STMT ||
            currNode.type == NodeType::AWAIT_EXPR ||
            (currNode.type == NodeType::BINARY_OP &&
             (currNode.binaryOp == BinaryOp::DIV || currNode.binaryOp == BinaryOp::MOD))) {
            loopHasCalls = true;
        }
        if (currNode.type == NodeType::WHILE_STMT || currNode.type == NodeType::FOR_STMT ||
            currNode.type == NodeType::BREAK_STMT || currNode.type == NodeType::CONTINUE_STMT) {
            loopHasNestedLoops = true;
        }
        if (currNode.type == NodeType::IDENTIFIER || currNode.type == NodeType::VAR_ASSIGN) {
            varFreq[currNode.name]++;
        }
        scanAST(currNode.left);
        scanAST(currNode.right);
        scanAST(currNode.extra);
        for (NodeIndex child : currNode.children) { scanAST(child); }
    };
    scanAST(node.right);
    varFreq.erase(iterName);
    if (disableOptimizations) {
        loopHasCalls = true;
    }

    // --- Phase 2: Pin Iterator to R12, Limit to R13 (only if no function calls) ---
    bool iterPinned  = false;
    bool limitPinned = false;
    VarLocation oldIterLoc = iterLoc;

    if (!loopHasCalls && !regInUse[static_cast<int>(X64Reg::R12)]) {
        // mov r12, [rbp + iterLoc.stackOffset]
        buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0xA5);
        buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));

        iterLoc.isRegister = true;
        iterLoc.reg = X64Reg::R12;
        regInUse[static_cast<int>(X64Reg::R12)] = true;
        regPinned[static_cast<int>(X64Reg::R12)] = true;
        iterPinned = true;
    }
    variables[iterName] = iterLoc;
    knownIntVars.insert(iterName);
    knownNonNegVars.erase(iterName);
    knownFloatVars.erase(iterName);
    knownStringVars.erase(iterName);

    int32_t limitSlot = 0;
    if (!loopHasCalls && !regInUse[static_cast<int>(X64Reg::R13)]) {
        bool srcHigh = static_cast<uint8_t>(endVal.valueReg) >= 8;
        buf.emit8(0x49 | (srcHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC5 | ((static_cast<uint8_t>(endVal.valueReg) & 0x7) << 3));

        regInUse[static_cast<int>(X64Reg::R13)] = true;
        regPinned[static_cast<int>(X64Reg::R13)] = true;
        limitPinned = true;
    } else {
        limitSlot = allocateStackSlot();
        bool regHigh = static_cast<uint8_t>(endVal.valueReg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(endVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(limitSlot));
    }
    freeReg(endVal.valueReg);
    freeReg(endVal.typeReg);

    // --- Phase 3: Dynamic Frequency-Based Variable Pinning ---
    std::vector<std::pair<std::string, int>> sortedVars(varFreq.begin(), varFreq.end());
    std::sort(sortedVars.begin(), sortedVars.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });

    X64Reg pinRegs[] = {X64Reg::R14, X64Reg::R15, X64Reg::RBX};
    struct PinnedVar { std::string name; VarLocation oldLoc; X64Reg reg; };
    std::vector<PinnedVar> dynamicPins;

    if (!loopHasCalls) {
        size_t regIdx = 0;
        for (const auto& pair : sortedVars) {
            if (regIdx >= 3) break;
            const std::string& varName = pair.first;
            if (variables.count(varName) && !variables[varName].isRegister &&
                !variables[varName].isXMMRegister &&
                !regInUse[static_cast<int>(pinRegs[regIdx])] &&
                knownIntVars.count(varName) > 0) {

                X64Reg targetReg = pinRegs[regIdx];
                PinnedVar pv = {varName, variables[varName], targetReg};
                dynamicPins.push_back(pv);

                VarLocation newLoc = pv.oldLoc;
                newLoc.isRegister = true;
                newLoc.reg = targetReg;
                variables[varName] = newLoc;
                regInUse[static_cast<int>(targetReg)] = true;
                regPinned[static_cast<int>(targetReg)] = true;

                bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                buf.emit8(0x48 | (regHigh ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(targetReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));

                regIdx++;
            }
        }
    }

    // --- Phase 4: XMM Float Variable Pinning ---

    struct XMMPin { std::string name; VarLocation oldLoc; X64Reg xmmReg; };
    std::vector<XMMPin> xmmPins;

    if (!loopHasCalls) {
        for (const auto& pair : sortedVars) {
            const std::string& varName = pair.first;
            if (knownFloatVars.count(varName) && variables.count(varName) &&
                !variables[varName].isXMMRegister) {
                X64Reg xmmReg = X64Reg::XMM0;
                if (!allocateXMMReg(xmmReg)) break;

                XMMPin xpv = {varName, variables[varName], xmmReg};
                xmmPins.push_back(xpv);

                VarLocation newLoc = xpv.oldLoc;
                newLoc.isXMMRegister = true;
                newLoc.reg = xmmReg;
                variables[varName] = newLoc;

                uint8_t xmmIdx = static_cast<uint8_t>(xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
                int32_t offset = xpv.oldLoc.stackOffset;

                // movsd xmmN, [rbp + offset]
                buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                buf.emit8(0x85 | (xmmIdx << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            }
        }
    }

    // --- Phase 5: Float Constant Hoisting ---
    auto prevHoistedConstants = hoistedFloatConstants;
    hoistedFloatConstants.clear();
    if (!loopHasCalls) {
        std::function<void(NodeIndex)> scanConstants = [&](NodeIndex cIdx) {
            if (cIdx == INVALID_NODE) return;
            const ASTNode& scanNode = ast.get(cIdx);
            if (scanNode.type == NodeType::VAR_ASSIGN) {
                if (scanNode.left != INVALID_NODE) {
                    const ASTNode& expr = ast.get(scanNode.left);
                    if (expr.type == NodeType::BINARY_OP &&
                        (expr.binaryOp == BinaryOp::ADD || expr.binaryOp == BinaryOp::SUB ||
                         expr.binaryOp == BinaryOp::MUL || expr.binaryOp == BinaryOp::DIV)) {
                        const ASTNode& lOp = ast.get(expr.left);
                        const ASTNode& rOp = ast.get(expr.right);
                        if (lOp.type == NodeType::IDENTIFIER && lOp.name == scanNode.name &&
                            rOp.type == NodeType::LITERAL_FLOAT) {
                            double constVal = std::get<double>(rOp.literal.data);
                            uint64_t bits;
                            std::memcpy(&bits, &constVal, sizeof(bits));
                            std::string key = nevaarize::formatDecimal(bits);

                            if (hoistedFloatConstants.find(key) == hoistedFloatConstants.end()) {
                                X64Reg constXMM = X64Reg::XMM0;
                                if (allocateXMMReg(constXMM)) {
                                    hoistedFloatConstants[key] = constXMM;
                                    uint8_t xmmIdx = static_cast<uint8_t>(constXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                                    buf.emit8(0x48); buf.emit8(0xB8);
                                    buf.emit64(bits);
                                    buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                                    buf.emit8(0xC0 | (xmmIdx << 3));
                                }
                            }
                        }
                    }
                }
            }
            for (NodeIndex child : scanNode.children) { scanConstants(child); }
            scanConstants(scanNode.left);
            scanConstants(scanNode.right);
        };
        scanConstants(node.right);
    }

    // --- Phase 6: Loop Header (16-byte aligned) ---

    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90);
    }

    size_t loopStart = buf.getOffset();
    size_t jgePatch = 0;

    if (iterPinned && limitPinned) {
        // Inline: cmp r12, r13; jge loop_end
        buf.emit8(0x4D); buf.emit8(0x39); buf.emit8(0xEC); // cmp r12, r13
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else if (!iterPinned && limitPinned) {
        buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xAD); // cmp [rbp+off], r13
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else if (iterPinned && !limitPinned) {
        buf.emit8(0x4C); buf.emit8(0x3B); buf.emit8(0xA5); // cmp r12, [rbp+limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else {
        // Both in memory
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85); // mov rax, [rbp+oldIterLoc.stackOffset]
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        buf.emit8(0x48); buf.emit8(0x3B); buf.emit8(0x85); // cmp rax, [rbp+limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    }

    // --- Phase 7: Loop Body (with optional 4x unrolling) ---

    constexpr int UNROLL_FACTOR = 4;

    struct ShadowAccum { std::string varName; X64Reg primaryXMM; X64Reg shadowXMM; };
    std::vector<ShadowAccum> shadowAccums;
    std::vector<size_t> unrollExitPatches;

    LoopContext rangeLoopCtx;
    rangeLoopCtx.finallyDepth = activeFinallyBlocks.size();
    rangeLoopCtx.tryDepth = tryFrameDepth;
    loopStack.push_back(std::move(rangeLoopCtx));

    if (iterPinned && limitPinned && !loopHasNestedLoops && allowFloatReassociation) {
        // Allocate shadow accumulators ONLY for pure additive XMM-pinned float variables
        for (const auto& xpv : xmmPins) {
            if (!isPureAdditiveFloatAccum(ast, node.right, xpv.name)) continue;
            X64Reg shadowXMM = X64Reg::XMM0;
            if (!allocateXMMReg(shadowXMM)) break;
            shadowAccums.push_back({xpv.name, xpv.xmmReg, shadowXMM});
            uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            // xorpd shadow, shadow (initialize to 0.0)
            buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x57);
            buf.emit8(0xC0 | (sIdx << 3) | sIdx);
        }

        // 4x unrolled loop body
        for (int u = 0; u < UNROLL_FACTOR; ++u) {
            // Alternate between primary and shadow XMM for float dependency breaking
            if (u % 2 == 1) {
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.shadowXMM;
                    }
                }
            } else if (u > 0) {
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.primaryXMM;
                    }
                }
            }

            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }

            // Increment iterator: inc r12
            buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC4);

            // Early exit check between unrolled bodies (except after last)
            if (u < UNROLL_FACTOR - 1) {
                buf.emit8(0x4D); buf.emit8(0x39); buf.emit8(0xEC); // cmp r12, r13
                buf.emit8(0x0F); buf.emit8(0x8D);
                size_t earlyExitPatch = buf.getOffset();
                buf.emit32(0);
                unrollExitPatches.push_back(earlyExitPatch);
            }
        }

        // Restore primary XMM after unrolled block
        for (const auto& sa : shadowAccums) {
            auto it = variables.find(sa.varName);
            if (it != variables.end() && it->second.isXMMRegister) {
                it->second.reg = sa.primaryXMM;
            }
        }
        LoopContext finishedRangeCtx = std::move(loopStack.back());
        loopStack.pop_back();
    } else {
        // Non-unrolled fallback
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }

        LoopContext finishedRangeCtx = std::move(loopStack.back());
        loopStack.pop_back();

        size_t continueTarget = buf.getOffset();
        for (size_t patchOffset : finishedRangeCtx.continuePatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(continueTarget - (patchOffset + 4))));
        }

        // Increment iterator
        if (iterPinned) {
            buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC4); // inc r12
        } else {
            buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0x85); // inc [rbp+offset]
            buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        }

        for (size_t patchOffset : finishedRangeCtx.breakPatches) {
            unrollExitPatches.push_back(patchOffset);
        }
    }

    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));

    // --- Phase 8: Loop End + Cleanup ---

    size_t loopEnd = buf.getOffset();
    buf.patch32(jgePatch, static_cast<int32_t>(loopEnd - (jgePatch + 4)));

    // Patch early exit points from unrolled iterations
    for (size_t patchOffset : unrollExitPatches) {
        buf.patch32(patchOffset, static_cast<int32_t>(loopEnd - (patchOffset + 4)));
    }

    // Merge shadow accumulators: addsd primary, shadow
    for (const auto& sa : shadowAccums) {
        uint8_t pIdx = static_cast<uint8_t>(sa.primaryXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        uint8_t sIdx = static_cast<uint8_t>(sa.shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
        buf.emit8(0xC0 | (pIdx << 3) | sIdx);
        freeXMMReg(sa.shadowXMM);
    }

    // Restore iterator register to stack
    if (iterPinned) {
        buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xA5); // mov [rbp+off], r12
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        variables[iterName] = oldIterLoc;
        regInUse[static_cast<int>(X64Reg::R12)] = false;
        regPinned[static_cast<int>(X64Reg::R12)] = false;
    }

    // Restore limit register
    if (limitPinned) {
        regInUse[static_cast<int>(X64Reg::R13)] = false;
        regPinned[static_cast<int>(X64Reg::R13)] = false;
    }

    // Restore dynamically pinned variables to stack
    for (const auto& pv : dynamicPins) {
        bool regHigh = static_cast<uint8_t>(pv.reg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(pv.reg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));
        variables[pv.name] = pv.oldLoc;
        regInUse[static_cast<int>(pv.reg)] = false;
        regPinned[static_cast<int>(pv.reg)] = false;
    }

    // Restore XMM-pinned float variables to stack
    for (const auto& xpv : xmmPins) {
        uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
        buf.emit8(0x85 | (xmmIdx << 3));
        buf.emit32(static_cast<uint32_t>(xpv.oldLoc.stackOffset));
        variables[xpv.name] = xpv.oldLoc;
        freeXMMReg(xpv.xmmReg);
    }

    // Release hoisted float constant XMM registers
    for (const auto& hc : hoistedFloatConstants) {
        freeXMMReg(hc.second);
    }
    hoistedFloatConstants = prevHoistedConstants;

    intersectSet(knownIntVars, loopEntryInt);
    intersectSet(knownNonNegVars, loopEntryNonNeg);
    intersectSet(knownPositiveVars, loopEntryPositive);
    intersectSet(knownFloatVars, loopEntryFloat);
    intersectSet(knownStringVars, loopEntryStr);
}

void JIT::compileTryCatch(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    bool hasFinally = (!node.children.empty() && node.children[0] != INVALID_NODE);

    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };

    auto emitPushFrame = [&](size_t& catchRipPatch) {
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(48); // sub rsp, 48
        buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0x15); // lea rdx, [rip + disp32]
        catchRipPatch = buf.getOffset();
        buf.emit32(0);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x54); buf.emit8(0x24); buf.emit8(0x08); // mov [rsp+8], rdx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x6C); buf.emit8(0x24); buf.emit8(0x10); // mov [rsp+16], rbp
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x64); buf.emit8(0x24); buf.emit8(0x18); // mov [rsp+24], rsp

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_push_exception_frame)); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
    };

    auto emitPopFrame = [&]() {
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_pop_exception_frame)); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48
    };

    auto emitLoadException = [&](int32_t valSlot, int32_t typeSlot) {
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_get_current_exception)); // call rax -> {RAX=val, RDX=type}
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(valSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(typeSlot));
    };

    // Pre-allocate error variable slot before exception frame setup
    VarLocation errLoc;
    if (!node.name.empty()) {
        errLoc.stackOffset = allocateStackSlot();
        errLoc.isRegister = false;
        variables[node.name] = errLoc;
    }

    int32_t hasPendingExSlot = 0;
    int32_t pendingValSlot = 0;
    int32_t pendingTypeSlot = 0;
    size_t finallyCatchRipPatch = 0;
    NodeIndex finallyNode = INVALID_NODE;

    if (hasFinally) {
        finallyNode = node.children[0];
        hasPendingExSlot = allocateStackSlot();
        pendingValSlot = allocateStackSlot();
        pendingTypeSlot = allocateStackSlot();

        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit32(0);

        emitPushFrame(finallyCatchRipPatch);
        tryFrameDepth++;
        activeFinallyBlocks.push_back(finallyNode);
    }

    // Invalidate static types that may change inside try before saving pre-catch invariant sets
    if (node.left != INVALID_NODE) {
        invalidateLoopStaticTypes(ast, node.left);
    }
    auto preInt = knownIntVars;
    auto preNonNeg = knownNonNegVars;
    auto prePositive = knownPositiveVars;
    auto preFloat = knownFloatVars;
    auto preStr = knownStringVars;
    auto preIntArr = knownIntArrayVars;
    auto prePackedArr = knownPackedIntArrayVars;

    if (node.right != INVALID_NODE) {
        size_t catchRipPatch = 0;
        emitPushFrame(catchRipPatch);
        tryFrameDepth++;

        if (node.left != INVALID_NODE) {
            compileStatement(ast, node.left);
        }

        tryFrameDepth--;
        emitPopFrame();

        buf.emit8(0xE9);
        size_t endTryPatch = buf.getOffset();
        buf.emit32(0);

        // catch_label:
        size_t catchTarget = buf.getOffset();
        buf.patch32(catchRipPatch, static_cast<int32_t>(catchTarget - (catchRipPatch + 4)));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48

        if (!node.name.empty()) {
            emitLoadException(errLoc.stackOffset, errLoc.stackOffset + 8);
        }

        auto tryInt = std::move(knownIntVars);
        auto tryNonNeg = std::move(knownNonNegVars);
        auto tryPositive = std::move(knownPositiveVars);
        auto tryFloat = std::move(knownFloatVars);
        auto tryStr = std::move(knownStringVars);
        auto tryIntArr = std::move(knownIntArrayVars);
        auto tryPackedArr = std::move(knownPackedIntArrayVars);
        knownIntVars = preInt;
        knownNonNegVars = preNonNeg;
        knownPositiveVars = prePositive;
        knownPositiveVars = prePositive;
        knownFloatVars = preFloat;
        knownStringVars = preStr;
        knownIntArrayVars = preIntArr;
        knownPackedIntArrayVars = prePackedArr;
        if (!node.name.empty()) {
            knownIntVars.erase(node.name);
            knownNonNegVars.erase(node.name);
            knownPositiveVars.erase(node.name);
            knownFloatVars.erase(node.name);
            knownStringVars.erase(node.name);
        }

        compileStatement(ast, node.right);

        intersectSet(knownIntVars, tryInt);
        intersectSet(knownNonNegVars, tryNonNeg);
        intersectSet(knownPositiveVars, tryPositive);
        intersectSet(knownFloatVars, tryFloat);
        intersectSet(knownStringVars, tryStr);
        intersectSet(knownIntArrayVars, tryIntArr);
        intersectSet(knownPackedIntArrayVars, tryPackedArr);

        size_t endTarget = buf.getOffset();
        buf.patch32(endTryPatch, static_cast<int32_t>(endTarget - (endTryPatch + 4)));
    } else {
        if (node.left != INVALID_NODE) {
            compileStatement(ast, node.left);
        }
    }

    if (hasFinally) {
        activeFinallyBlocks.pop_back();
        tryFrameDepth--;

        // Normal completion: pop finally frame and jump to finally block
        emitPopFrame();
        buf.emit8(0xE9);
        size_t runFinallyPatch = buf.getOffset();
        buf.emit32(0);

        // Exception unwound past catch or uncaught from try: save exception and run finally
        size_t finallyCatchTarget = buf.getOffset();
        buf.patch32(finallyCatchRipPatch, static_cast<int32_t>(finallyCatchTarget - (finallyCatchRipPatch + 4)));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48

        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit32(1);
        emitLoadException(pendingValSlot, pendingTypeSlot);

        size_t runFinallyTarget = buf.getOffset();
        buf.patch32(runFinallyPatch, static_cast<int32_t>(runFinallyTarget - (runFinallyPatch + 4)));

        compileStatement(ast, finallyNode);

        // Rethrow pending exception after finally finishes
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit8(0x00);
        buf.emit8(0x0F); buf.emit8(0x84);
        size_t skipRethrowPatch = buf.getOffset();
        buf.emit32(0);

        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(pendingValSlot));
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(pendingTypeSlot));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_throw_from_runtime));

        buf.patch32(skipRethrowPatch, static_cast<int32_t>(buf.getOffset() - (skipRethrowPatch + 4)));
    }
}

void JIT::compileThrow(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    JITValue expr = compileExpr(ast, node.left);

    int32_t valSlot = allocateStackSlot();
    int32_t typeSlot = allocateStackSlot();

    bool valHigh = static_cast<uint8_t>(expr.valueReg) >= 8;
    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0x85 | ((static_cast<uint8_t>(expr.valueReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(valSlot));

    bool typeHigh = static_cast<uint8_t>(expr.typeReg) >= 8;
    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0x85 | ((static_cast<uint8_t>(expr.typeReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(typeSlot));

    freeReg(expr.valueReg);
    freeReg(expr.typeReg);

    // Load args into RDI/RSI and unwind via thread-local runtime helper (safe on worker threads)
    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
    buf.emit32(static_cast<uint32_t>(valSlot));
    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
    buf.emit32(static_cast<uint32_t>(typeSlot));
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_throw_from_runtime));
}

// Compile return statement
void JIT::compileBreakOrContinue(const AST& ast, bool isBreak) {
    if (loopStack.empty()) {
        throw std::runtime_error(isBreak ? "'break' used outside of loop" : "'continue' used outside of loop");
    }
    CodeBuffer& buf = codegen.getCode();
    const LoopContext& loopCtx = loopStack.back();

    for (size_t i = tryFrameDepth; i > loopCtx.tryDepth; --i) {
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_pop_exception_frame)); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48
    }

    if (activeFinallyBlocks.size() > loopCtx.finallyDepth) {
        auto savedFinally = activeFinallyBlocks;
        for (size_t i = savedFinally.size(); i > loopCtx.finallyDepth; --i) {
            activeFinallyBlocks.assign(savedFinally.begin(), savedFinally.begin() + static_cast<ptrdiff_t>(i - 1));
            compileStatement(ast, savedFinally[i - 1]);
        }
        activeFinallyBlocks = std::move(savedFinally);
    }

    buf.emit8(0xE9); // jmp rel32
    size_t patchOff = buf.getOffset();
    buf.emit32(0);
    if (isBreak) {
        loopStack.back().breakPatches.push_back(patchOff);
    } else {
        loopStack.back().continuePatches.push_back(patchOff);
    }
}

void JIT::compileReturn(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    if (node.left != INVALID_NODE) {
        JITValue result = compileExpr(ast, node.left);
        
        // Move value to RAX and type to RDX safely without clobbering
        if (result.valueReg == X64Reg::RDX && result.typeReg == X64Reg::RAX) {
            buf.emit8(0x48); buf.emit8(0x87); buf.emit8(0xD0); // xchg rax, rdx
        } else if (result.typeReg == X64Reg::RAX) {
            // Move type from RAX to RDX before overwriting RAX with value
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xC2); // mov rdx, rax
            if (result.valueReg != X64Reg::RAX) {
                bool srcHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (srcHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | 0);
            }
        } else {
            if (result.valueReg != X64Reg::RAX) {
                bool srcHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (srcHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | 0);
            }
            if (result.typeReg != X64Reg::RDX) {
                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC2 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
            }
        }
        
        freeReg(result.valueReg);
        freeReg(result.typeReg);
    } else {
        // Return 0 (value)
        buf.emit8(0x48);
        buf.emit8(0x31);
        buf.emit8(0xC0);
        
        // Type = 0 (int)
        buf.emit8(0x48);
        buf.emit8(0x31);
        buf.emit8(0xD2);
    }

    if (!activeFinallyBlocks.empty()) {
        int32_t retValSlot = allocateStackSlot();
        int32_t retTypeSlot = allocateStackSlot();
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retValSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));

        auto savedFinally = activeFinallyBlocks;
        for (size_t i = savedFinally.size(); i > 0; --i) {
            activeFinallyBlocks.assign(savedFinally.begin(), savedFinally.begin() + static_cast<ptrdiff_t>(i - 1));
            compileStatement(ast, savedFinally[i - 1]);
        }
        activeFinallyBlocks = savedFinally;

        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retValSlot));
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    }
    
    if (!inFunctionCall) {
        if (currentFunctionHasTry) {
            // Unwind any active exception frames belonging to this returning frame
            buf.emit8(0x50); // push rax
            buf.emit8(0x52); // push rdx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xEF); // mov rdi, rbp
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_pop_frames_for_rbp));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx
            buf.emit8(0x5A); // pop rdx
            buf.emit8(0x58); // pop rax
        }
        if (compilingStandaloneFn) {
            const int64_t depthTls = jit_call_depth_tls_offset();
            buf.emit8(0x64); buf.emit8(0x48); buf.emit8(0x8B); // mov rcx, fs:[depth]
            buf.emit8(0x0C); buf.emit8(0x25);
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(depthTls)));
            buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
            buf.emit8(0x0F); buf.emit8(0x8E); // jle skip
            size_t skipPatch = buf.getOffset(); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0xC9); // dec rcx
            buf.emit8(0x64); buf.emit8(0x48); buf.emit8(0x89); // mov fs:[depth], rcx
            buf.emit8(0x0C); buf.emit8(0x25);
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(depthTls)));
            size_t doneOffset = buf.getOffset();
            buf.patch32(skipPatch, static_cast<uint32_t>(doneOffset - (skipPatch + 4)));
        }
        emitEpilogue(!(compilingStandaloneFn && currentFunctionScalarOnly));
    } else {
        // Emit JMP to end of inlined function body (patched later)
        buf.emit8(0xE9); // JMP rel32
        inlinedReturnPatches.push_back(buf.getOffset());
        buf.emit32(0); // Placeholder
    }
}


void JIT::compileCall(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    emitGCSafepoint();
    
    // Get the function name
    if (node.left == INVALID_NODE) return;
    const ASTNode& callee = ast.get(node.left);
    
    if (callee.type != NodeType::IDENTIFIER && callee.type != NodeType::MEMBER_ACCESS) {
        throw std::runtime_error("Unsupported callee expression in call statement");
    }
    
    CodeBuffer& buf = codegen.getCode();
    std::string funcName = callee.name;
    bool isStdlibIoCall = false;
    
    // Check for MEMBER_ACCESS (module calls)
    if (callee.type == NodeType::MEMBER_ACCESS) {
        const std::string& memberName = callee.name;
        
        // Check for module namespace calls (e.g., math.square())
        if (callee.left != INVALID_NODE) {
            const ASTNode& moduleNode = ast.get(callee.left);
            if (moduleNode.type == NodeType::IDENTIFIER) {
                const std::string& moduleAlias = moduleNode.name;
                
                // Check if this is a loaded module
                if (modules.count(moduleAlias)) {
                    const std::string& memberFuncName = callee.name;
                    std::string namespacedName = moduleAlias + "_" + memberFuncName;
                    
                    // Call the namespaced function
                    if (userFunctions.count(namespacedName)) {
                        JITValue result = compileUserCall(ast, idx, namespacedName);
                        freeReg(result.valueReg);
                        freeReg(result.typeReg);
                        return;
                    }
                }
                
                // Check if this is a standard library alias
                if (stdlibAliases.count(moduleAlias)) {
                    const std::string& moduleName = stdlibAliases[moduleAlias];
                    if (moduleName == "io") {
                        if (memberName == "Println" || memberName == "print") {
                            funcName = "print";
                            isStdlibIoCall = true;
                        } else if (memberName == "Write" || memberName == "write") {
                            funcName = "write";
                            isStdlibIoCall = true;
                        }
                    }
                }
            }
        }
        
        if (!isStdlibIoCall) {
            if (userFunctions.count(memberName)) {
                 JITValue result = compileUserCall(ast, idx, memberName);
                 freeReg(result.valueReg);
                 freeReg(result.typeReg);
                 return;
            }
            
            JITValue result = compileExpr(ast, idx);
            freeReg(result.valueReg);
            freeReg(result.typeReg);
            return;
        }
    }
    
    // Handle built-in print function
    if (funcName == "print") {
        // Compile each argument and print it
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (i > 0) emitPrintSpace();
            
            const ASTNode& argNode = ast.get(node.children[i]);
            
            // Check if argument is a string literal
            if (argNode.type == NodeType::LITERAL_STRING) {
                // Simplification: direct print
                std::string strVal = std::get<std::string>(argNode.literal.data);
                // Simple escape processing
                std::string processed;
                for (size_t j = 0; j < strVal.length(); ++j) {
                    if (strVal[j] == '\\' && j + 1 < strVal.length()) {
                        char next = strVal[j + 1];
                        if (next == 'n') { processed += '\n'; ++j; }
                        else if (next == 't') { processed += '\t'; ++j; }
                        else processed += strVal[j];
                    } else {
                        processed += strVal[j];
                    }
                }
                emitPrintStringNoNewline(processed);
            } else {
                JITValue val = compileExpr(ast, node.children[i]);
                int32_t valSlot = allocateStackSlot();
                int32_t typeSlot = allocateStackSlot();

                bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));

                bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(typeSlot));

                freeReg(val.valueReg);
                freeReg(val.typeReg);

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_print_value_no_newline));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
        }
        emitPrintNewline();
    } else if (funcName == "write") {
        for (NodeIndex argIdx : node.children) {
            const ASTNode& argNode = ast.get(argIdx);
            if (argNode.type == NodeType::LITERAL_STRING) {
                std::string strVal = std::get<std::string>(argNode.literal.data);
                // Simple escape processing
                std::string processed;
                for (size_t j = 0; j < strVal.length(); ++j) {
                    if (strVal[j] == '\\' && j + 1 < strVal.length()) {
                        char next = strVal[j + 1];
                        if (next == 'n') { processed += '\n'; ++j; }
                        else if (next == 't') { processed += '\t'; ++j; }
                        else processed += strVal[j];
                    } else {
                        processed += strVal[j];
                    }
                }
                emitPrintStringNoNewline(processed);
            } else {
                JITValue val = compileExpr(ast, argIdx);
                int32_t valSlot = allocateStackSlot();
                int32_t typeSlot = allocateStackSlot();

                bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));

                bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(typeSlot));

                freeReg(val.valueReg);
                freeReg(val.typeReg);

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_print_value_no_newline));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
        }
    } else {
        std::string resolvedFunc = resolveUserFunctionName(funcName);
        if (!resolvedFunc.empty()) {
            // User-defined function call
            JITValue val = compileUserCall(ast, idx, resolvedFunc);
            freeReg(val.valueReg);
            freeReg(val.typeReg);
        } else {
            JITValue val = compileExpr(ast, idx);
            freeReg(val.valueReg);
            freeReg(val.typeReg);
        }
    }
}


} // namespace nevaarize
