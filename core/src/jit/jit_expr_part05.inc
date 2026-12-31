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

                case UnaryOp::ADDR_OF: {
                    // For local identifier x: if runtime value is already a STRUCT_INSTANCE (7),
                    // pass its heap pointer directly (zero double-indirection for &buf / v.field);
                    // otherwise return native stack address &slot ([rbp + slot]) for in-place *p = val.
                    if (node.left != INVALID_NODE && ast.get(node.left).type == NodeType::IDENTIFIER) {
                        const std::string& nm = ast.get(node.left).name;
                        auto lit = variables.find(nm);
                        if (lit != variables.end()) {
                            if (jitOwnedPtrVars.count(nm) > 0) {
                                // Borrowing an owned *T cell yields its cell pointer directly (&T).
                                if (lit->second.isRegister) {
                                    emitMovRegReg(operand.valueReg, lit->second.reg);
                                } else {
                                    emitLoadDisp32(buf, operand.valueReg, X64Reg::RBP, lit->second.stackOffset);
                                }
                                emitXorReg(buf, operand.typeReg);
                                break;
                            }
                            bool valHigh = static_cast<uint8_t>(operand.valueReg) >= 8;
                            uint8_t vc = static_cast<uint8_t>(operand.valueReg) & 7;
                            emitLoadDisp32(buf, operand.typeReg, X64Reg::RBP, lit->second.stackOffset + 8);
                            emitCmpRegImm32SignExt(buf, operand.typeReg, static_cast<int32_t>(nevaarize::ValueType::STRUCT_INSTANCE));
                            buf.emit8(0x0F); buf.emit8(0x85);
                            size_t jStackAddr = buf.getOffset(); buf.emit32(0);
                            emitLoadDisp32(buf, operand.valueReg, X64Reg::RBP, lit->second.stackOffset);
                            buf.emit8(0xE9);
                            size_t jDoneAddr = buf.getOffset(); buf.emit32(0);
                            buf.patch32(jStackAddr, static_cast<uint32_t>(buf.getOffset() - (jStackAddr + 4)));
                            buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                            buf.emit8(0x8D);
                            buf.emit8(static_cast<uint8_t>(0x85 | (vc << 3)));
                            buf.emit32(static_cast<uint32_t>(lit->second.stackOffset));
                            emitXorReg(buf, operand.typeReg);
                            buf.patch32(jDoneAddr, static_cast<uint32_t>(buf.getOffset() - (jDoneAddr + 4)));
                            break;
                        }
                    }
                    // Fallback: leave pointer address in operand.valueReg
                    emitXorReg(buf, operand.typeReg);
                    break;
                }

                case UnaryOp::DEREF: {
                    // Load value = [ptr], type = [ptr + 8]
                    uint8_t vc = static_cast<uint8_t>(operand.valueReg);
                    uint8_t tc = static_cast<uint8_t>(operand.typeReg);
                    bool vHi = vc >= 8;
                    bool tHi = tc >= 8;
                    buf.emit8(0x48 | (tHi ? 0x04 : 0) | (vHi ? 0x01 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(static_cast<uint8_t>(0x40 | ((tc & 7) << 3) | (vc & 7)));
                    buf.emit8(8);
                    buf.emit8(0x48 | (vHi ? 0x05 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(static_cast<uint8_t>(((vc & 7) << 3) | (vc & 7)));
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
            bool deferUserSafepoint = false;
            if (!disableOptimizations && callee.type == NodeType::IDENTIFIER) {
                std::string resolvedUser = resolveUserFunctionName(callee.name);
                if (!resolvedUser.empty() && userFunctions.count(resolvedUser)) {
                    deferUserSafepoint = true;
                }
            } else if (!disableOptimizations && callee.type == NodeType::MEMBER_ACCESS &&
                       callee.left != INVALID_NODE) {
                const ASTNode& moduleNode = ast.get(callee.left);
                if (moduleNode.type == NodeType::IDENTIFIER && modules.count(moduleNode.name)) {
                    std::string namespaced = moduleNode.name + "_" + callee.name;
                    if (userFunctions.count(namespaced)) deferUserSafepoint = true;
                }
            }
            if (needsEntrySafepoint && !deferUserSafepoint) emitGCSafepoint();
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
                
                if (funcName == "stdinLines") {
                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_stdin_lines), {}, 5, false);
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
                    
