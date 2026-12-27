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

    // G005/G006 Phase 3: checked runtime boundary on typed bindings receiving dynamic/any values.
    if (node.hasTypeAnnotations && node.declaredType.isSpecified() &&
        node.declaredType.kind != TypeKind::ANY && node.declaredType.kind != TypeKind::UNKNOWN &&
        !node.declaredType.nullable && node.declaredType.kind != TypeKind::VOID &&
        node.declaredType.kind != TypeKind::RESULT && node.declaredType.kind != TypeKind::TUPLE &&
        node.declaredType.kind != TypeKind::ENUM) {
        bool provenSafe =
            (node.declaredType.isIntegerKind() && isStaticInt(ast, node.left)) ||
            (node.declaredType.isFloatKind() &&
             (isStaticFloat(ast, node.left) || isStaticInt(ast, node.left))) ||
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

