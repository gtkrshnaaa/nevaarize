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
                    std::string lowerConst = node.name;
                    std::transform(lowerConst.begin(), lowerConst.end(), lowerConst.begin(),
                                   [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                    double val = 0.0;
                    if (nevaarize::stdlib::math_arsenal::lookupConstant(lowerConst, val)) {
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
            bool provenStructReceiver = false;
            int64_t provenFieldTag = -1;
            if (objIsLocalVar) {
                auto stIt = knownStructVars.find(leftNode.name);
                if (stIt != knownStructVars.end()) {
                    auto defIt = structs.find(stIt->second);
                    if (defIt != structs.end()) {
                        for (size_t i = 0; i < defIt->second.fieldNames.size(); ++i) {
                            if (defIt->second.fieldNames[i] == node.name) {
                                uniqueFieldIdx = static_cast<int32_t>(i);
                                provenStructReceiver = true;
                                if (i < defIt->second.fieldTypes.size() &&
                                    !defIt->second.fieldTypes[i].nullable) {
                                    if (defIt->second.fieldTypes[i].isIntegerKind()) {
                                        provenFieldTag = 0;
                                    } else if (defIt->second.fieldTypes[i].kind == TypeKind::FLOAT) {
                                        provenFieldTag = 1;
                                    }
                                }
                                break;
                            }
                        }
                    }
                }
            }
            bool directStructField = provenStructReceiver || (distinctIndices.size() == 1 && uniqueFieldIdx >= 0);
            if (directStructField && !provenStructReceiver) {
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

                // Load Type: constant immediate for proven non-nullable primitive fields, else load [objReg + fieldOffset + 8]
                if (provenFieldTag >= 0) {
                    emitMovImm64(buf, resType, static_cast<uint64_t>(provenFieldTag));
                } else {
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
                knownStructVars.clear();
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
        
        case NodeType::TERNARY: {
            CodeBuffer& buf = codegen.getCode();
            JITValue cond = compileExpr(ast, node.left);
            // Branch to else if cond == 0
            emitTestReg64(buf, cond.valueReg);
            if (cond.typeReg != X64Reg::RSP) freeReg(cond.typeReg);
            freeReg(cond.valueReg);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t elsePatch = buf.getOffset();
            buf.emit32(0);

            int32_t resValSlot = allocateStackSlot();
            int32_t resTypeSlot = allocateStackSlot();
            JITValue thenVal = compileExpr(ast, node.right);
            emitStoreDisp32(buf, X64Reg::RBP, resValSlot, thenVal.valueReg);
            emitStoreDisp32(buf, X64Reg::RBP, resTypeSlot, thenVal.typeReg);
            freeReg(thenVal.valueReg);
            freeReg(thenVal.typeReg);
            buf.emit8(0xE9);
            size_t donePatch = buf.getOffset();
            buf.emit32(0);

            buf.patch32(elsePatch, static_cast<uint32_t>(buf.getOffset() - (elsePatch + 4)));
            JITValue elseVal = compileExpr(ast, node.extra);
            emitStoreDisp32(buf, X64Reg::RBP, resValSlot, elseVal.valueReg);
            emitStoreDisp32(buf, X64Reg::RBP, resTypeSlot, elseVal.typeReg);
            freeReg(elseVal.valueReg);
            freeReg(elseVal.typeReg);

            buf.patch32(donePatch, static_cast<uint32_t>(buf.getOffset() - (donePatch + 4)));
            JITValue out;
            out.valueReg = allocateReg();
            out.typeReg = allocateReg();
            emitLoadDisp32(buf, out.valueReg, X64Reg::RBP, resValSlot);
            emitLoadDisp32(buf, out.typeReg, X64Reg::RBP, resTypeSlot);
            return out;
        }

        case NodeType::SLICE_ACCESS: {
            CodeBuffer& buf = codegen.getCode();
            JITValue cont = compileExpr(ast, node.left);
            int32_t contSlot = allocateStackSlot();
            int32_t contTypeSlot = allocateStackSlot();
            emitStoreDisp32(buf, X64Reg::RBP, contSlot, cont.valueReg);
            emitStoreDisp32(buf, X64Reg::RBP, contTypeSlot, cont.typeReg);
            freeReg(cont.valueReg);
            freeReg(cont.typeReg);

            int32_t stSlot = allocateStackSlot();
            int32_t hasStSlot = allocateStackSlot();
            if (node.right != INVALID_NODE) {
                JITValue sv = compileExpr(ast, node.right);
                emitStoreDisp32(buf, X64Reg::RBP, stSlot, sv.valueReg);
                freeReg(sv.valueReg);
                freeReg(sv.typeReg);
                X64Reg one = allocateReg();
                emitMovImm64(buf, one, 1);
                emitStoreDisp32(buf, X64Reg::RBP, hasStSlot, one);
                freeReg(one);
            } else {
                emitStoreDisp32ImmZero(buf, stSlot);
                emitStoreDisp32ImmZero(buf, hasStSlot);
            }

            int32_t enSlot = allocateStackSlot();
            int32_t hasEnSlot = allocateStackSlot();
            if (node.extra != INVALID_NODE) {
                JITValue ev = compileExpr(ast, node.extra);
                emitStoreDisp32(buf, X64Reg::RBP, enSlot, ev.valueReg);
                freeReg(ev.valueReg);
                freeReg(ev.typeReg);
                X64Reg one = allocateReg();
                emitMovImm64(buf, one, 1);
                emitStoreDisp32(buf, X64Reg::RBP, hasEnSlot, one);
                freeReg(one);
            } else {
                emitStoreDisp32ImmZero(buf, enSlot);
                emitStoreDisp32ImmZero(buf, hasEnSlot);
            }

            return emitNativeCall(reinterpret_cast<uint64_t>(jit_slice_value),
                                  {contSlot, contTypeSlot, stSlot, hasStSlot, enSlot, hasEnSlot}, -1, false);
        }

        case NodeType::SPREAD:
            return compileExpr(ast, node.left);

        default:
            throw std::runtime_error("Unsupported expression node type in JIT compiler");
    }
}




} // namespace nevaarize
