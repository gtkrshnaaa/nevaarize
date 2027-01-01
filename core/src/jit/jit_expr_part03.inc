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
                        uint8_t regCode = static_cast<uint8_t>(result.valueReg) & 0x7;
                        if (staticIntPath && regCode != 4 &&
                            (immVal == 2 || immVal == 3 || immVal == 5 || immVal == 9)) {
                            int scale = (immVal == 2) ? 0 : (immVal == 3) ? 1 : (immVal == 5) ? 2 : 3;
                            buf.emit8(0x48 | (resHigh ? 0x07 : 0));
                            buf.emit8(0x8D); // LEA r64, [r + r*scale]
                            uint8_t sib = static_cast<uint8_t>((scale << 6) | (regCode << 3) | regCode);
                            if (regCode == 5) {
                                buf.emit8(0x44 | (regCode << 3)); // mod=01 disp8=0 for RBP/R13 base
                                buf.emit8(sib);
                                buf.emit8(0);
                            } else {
                                buf.emit8(0x04 | (regCode << 3));
                                buf.emit8(sib);
                            }
                        } else if (staticIntPath && (immVal == 4 || immVal == 8)) {
                            buf.emit8(0x48 | (resHigh ? 0x01 : 0));
                            buf.emit8(0xC1); // SHL r64, imm8
                            buf.emit8(0xE0 | regCode);
                            buf.emit8(immVal == 4 ? 2 : 3);
                        } else {
                            buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                            buf.emit8(0x69); // IMUL r64, r/m64, imm32
                            buf.emit8(0xC0 | (regCode << 3) | regCode);
                            buf.emit32(static_cast<uint32_t>(immVal));
                        }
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
                     bool resHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                     bool resTypeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                     uint8_t setcc = 0;
                     switch (node.binaryOp) {
                         case BinaryOp::LT: setcc = 0x9C; break; // setl (signed)
                         case BinaryOp::GT: setcc = 0x9F; break; // setg
                         case BinaryOp::LTE: setcc = 0x9E; break; // setle
                         case BinaryOp::GTE: setcc = 0x9D; break; // setge
                         default: break;
                     }

                     if (!staticIntPath && !rightIsImm) {
                         bool rTypeHigh = static_cast<uint8_t>(right.typeReg) >= 8;
                         bool rValHigh = static_cast<uint8_t>(right.valueReg) >= 8;
                         // Check if both operands are STRING (type tag 4)
                         buf.emit8(0x48 | (resTypeHigh ? 0x01 : 0));
                         buf.emit8(0x83);
                         buf.emit8(0xF8 | (static_cast<uint8_t>(result.typeReg) & 0x7));
                         buf.emit8(0x04);
                         buf.emit8(0x75); // jne notBothStr1
                         size_t jne1 = buf.getOffset();
                         buf.emit8(0x00);

                         buf.emit8(0x48 | (rTypeHigh ? 0x01 : 0));
                         buf.emit8(0x83);
                         buf.emit8(0xF8 | (static_cast<uint8_t>(right.typeReg) & 0x7));
                         buf.emit8(0x04);
                         buf.emit8(0x75); // jne notBothStr2
                         size_t jne2 = buf.getOffset();
                         buf.emit8(0x00);

                         // === STRING ORDERING PATH ===
                         int32_t sRet = allocateStackSlot();
                         int32_t sVal1 = allocateStackSlot();
                         int32_t sVal2 = allocateStackSlot();

                         buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                         buf.emit8(0x89);
                         buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                         buf.emit32(static_cast<uint32_t>(sVal1));

                         buf.emit8(0x48 | (rValHigh ? 0x04 : 0));
                         buf.emit8(0x89);
                         buf.emit8(0x85 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3));
                         buf.emit32(static_cast<uint32_t>(sVal2));

                         buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                         buf.emit8(0x56); buf.emit8(0x57);
                         buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                         buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                         buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                         buf.emit32(static_cast<uint32_t>(sVal1));
                         buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
                         buf.emit32(static_cast<uint32_t>(sVal2));

                         buf.emit8(0x53);
                         buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                         buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);

                         emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_cmp));

                         buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
                         buf.emit8(0x5B);

                         // cmp rax, 0; setcc al; movzx rax, al
                         buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF8); buf.emit8(0x00);
                         buf.emit8(0x0F); buf.emit8(setcc); buf.emit8(0xC0);
                         buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0xB6); buf.emit8(0xC0);

                         buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                         buf.emit32(static_cast<uint32_t>(sRet));

                         buf.emit8(0x41); buf.emit8(0x5B);
                         buf.emit8(0x41); buf.emit8(0x5A);
                         buf.emit8(0x41); buf.emit8(0x59);
                         buf.emit8(0x41); buf.emit8(0x58);
                         buf.emit8(0x5F); buf.emit8(0x5E);
                         buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                         buf.emit8(0x48 | (resHigh ? 0x04 : 0));
                         buf.emit8(0x8B);
                         buf.emit8(0x85 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3));
                         buf.emit32(static_cast<uint32_t>(sRet));

                         buf.emit8(0xE9); // jmp doneStrCmp
                         size_t jmpDone = buf.getOffset();
                         buf.emit32(0);

                         // === NON-STRING FALLBACK (integer compare) ===
                         size_t notStrPos = buf.getOffset();
                         buf.patch8(jne1, static_cast<uint8_t>(notStrPos - (jne1 + 1)));
                         buf.patch8(jne2, static_cast<uint8_t>(notStrPos - (jne2 + 1)));

                         buf.emit8(0x48 | (rValHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                         buf.emit8(0x39); // CMP r/m64, r64
                         buf.emit8(0xC0 | ((static_cast<uint8_t>(right.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         buf.emit8(0x40 | (resHigh ? 0x01 : 0));
                         buf.emit8(0x0F); buf.emit8(setcc);
                         buf.emit8(0xC0 | (static_cast<uint8_t>(result.valueReg) & 0x7));
                         buf.emit8(0x48 | (resHigh ? 0x04 : 0) | (resHigh ? 0x01 : 0));
                         buf.emit8(0x0F); buf.emit8(0xB6);
                         buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | (static_cast<uint8_t>(result.valueReg) & 0x7));

                         size_t donePos = buf.getOffset();
                         buf.patch32(jmpDone, static_cast<uint32_t>(donePos - (jmpDone + 4)));

                         emitXorReg(buf, result.typeReg);
                         break;
                     }

                     // Comparison code (cmp + setcc + movzx)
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

            if (staticIntPath) {
                // Static-int operands already carry type tag zero in result.typeReg.
            } else if (isLogicalOrBitwise) {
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
                    
