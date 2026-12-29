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
                if (node.name == "nil") {
                    JITValue result;
                    result.valueReg = allocateReg();
                    result.typeReg = allocateReg();
                    emitMovImm64(buf, result.valueReg, 0);
                    emitMovImm64(buf, result.typeReg, 3);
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
            // Fast path: compile pure-float arithmetic trees (including proven struct float fields)
            // directly in SSE2 XMM registers with zero type-tag loads or GP<->XMM bounces.
            if (!disableOptimizations &&
                (node.binaryOp == BinaryOp::ADD || node.binaryOp == BinaryOp::SUB ||
                 node.binaryOp == BinaryOp::MUL || node.binaryOp == BinaryOp::DIV)) {
                auto lookupStructFloatField = [&](NodeIndex eidx, VarLocation& outLoc, int32_t& outOffset) -> bool {
                    if (eidx == INVALID_NODE) return false;
                    const ASTNode& en = ast.get(eidx);
                    if (en.type != NodeType::MEMBER_ACCESS || en.left == INVALID_NODE) return false;
                    const ASTNode& obj = ast.get(en.left);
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
                                outOffset = static_cast<int32_t>(i * 16);
                                return true;
                            }
                            return false;
                        }
                    }
                    return false;
                };
                std::function<int(NodeIndex, int)> pureFloatDepth = [&](NodeIndex eidx, int d) -> int {
                    if (eidx == INVALID_NODE || d > 6) return -1;
                    const ASTNode& en = ast.get(eidx);
                    if (en.type == NodeType::LITERAL_FLOAT) return 1;
                    if (en.type == NodeType::IDENTIFIER && knownFloatVars.count(en.name) > 0 &&
                        variables.count(en.name) > 0) return 1;
                    VarLocation dummyLoc; int32_t dummyOff = 0;
                    if (lookupStructFloatField(eidx, dummyLoc, dummyOff)) return 1;
                    if (en.type == NodeType::BINARY_OP &&
                        (en.binaryOp == BinaryOp::ADD || en.binaryOp == BinaryOp::SUB ||
                         en.binaryOp == BinaryOp::MUL || en.binaryOp == BinaryOp::DIV)) {
                        int ld = pureFloatDepth(en.left, d + 1);
                        if (ld < 0) return -1;
                        if (lookupStructFloatField(en.right, dummyLoc, dummyOff)) return ld;
                        int rd = pureFloatDepth(en.right, d + 1);
                        if (rd < 0) return -1;
                        return std::max(ld, rd + 1);
                    }
                    return -1;
                };
                int neededXmms = pureFloatDepth(idx, 0);
                if (neededXmms >= 1 && neededXmms <= 4) {
                    int baseXmm = -1;
                    for (int k = 0; k + neededXmms <= 16; ++k) {
                        bool ok = true;
                        for (int j = 0; j < neededXmms; ++j) {
                            if (xmmInUse[k + j]) { ok = false; break; }
                        }
                        if (ok) { baseXmm = k; break; }
                    }
                    if (baseXmm >= 0) {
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
                        auto emitMovqFromXmm = [&](X64Reg gp, uint8_t xmm) {
                            buf.emit8(0x66);
                            uint8_t rex = 0x48;
                            if (xmm >= 8) rex |= 0x04;
                            if (static_cast<uint8_t>(gp) >= 8) rex |= 0x01;
                            buf.emit8(rex);
                            buf.emit8(0x0F); buf.emit8(0x7E);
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
                        auto loadObjPtr = [&](const VarLocation& loc) -> X64Reg {
                            if (loc.isRegister) return loc.reg;
                            emitLoadDisp32(buf, scratchGp, X64Reg::RBP, loc.stackOffset);
                            return scratchGp;
                        };
                        std::function<void(NodeIndex, uint8_t)> emitFloatTree = [&](NodeIndex eidx, uint8_t dstXmm) {
                            const ASTNode& en = ast.get(eidx);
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
                            VarLocation fieldLoc; int32_t fieldOff = 0;
                            if (lookupStructFloatField(eidx, fieldLoc, fieldOff)) {
                                X64Reg objReg = loadObjPtr(fieldLoc);
                                emitSseMem(0x10, dstXmm, objReg, fieldOff);
                                return;
                            }
                            emitFloatTree(en.left, dstXmm);
                            uint8_t op = sseOpFor(en.binaryOp);
                            if (lookupStructFloatField(en.right, fieldLoc, fieldOff)) {
                                X64Reg objReg = loadObjPtr(fieldLoc);
                                emitSseMem(op, dstXmm, objReg, fieldOff);
                                return;
                            }
                            uint8_t rhsXmm = static_cast<uint8_t>(dstXmm + 1);
                            emitFloatTree(en.right, rhsXmm);
                            emitSseReg(op, dstXmm, rhsXmm);
                        };
                        emitFloatTree(idx, static_cast<uint8_t>(baseXmm));
                        freeReg(scratchGp);
                        JITValue result;
                        result.valueReg = allocateReg();
                        result.typeReg = allocateReg();
                        emitMovqFromXmm(result.valueReg, static_cast<uint8_t>(baseXmm));
                        emitMovImm64(buf, result.typeReg, 1);
                        return result;
                    }
                }
            }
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
                    bool provenDirectMember = false;
                    if (n.type == NodeType::MEMBER_ACCESS && n.left != INVALID_NODE) {
                        const ASTNode& objNode = ast.get(n.left);
                        if (objNode.type == NodeType::IDENTIFIER &&
                            knownStructVars.count(objNode.name) > 0) {
                            provenDirectMember = true;
                        }
                    }
                    if (!inlineIndex && !provenDirectMember && (n.type == NodeType::CALL ||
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

