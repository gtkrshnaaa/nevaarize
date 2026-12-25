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
            
