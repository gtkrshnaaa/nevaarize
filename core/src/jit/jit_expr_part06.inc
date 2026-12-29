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
                    return compileUserCall(ast, idx, resolvedFunc, deferUserSafepoint);
                }

                // Indirect call through a local or visible global variable holding a function pointer (type 8)
                if (variables.count(funcName) || isVisibleGlobal(funcName)) {
                    CodeBuffer& buf = codegen.getCode();
                    JITValue fnVal = compileExpr(ast, node.left);
                    int32_t fnValSlot = allocateStackSlot();
                    int32_t fnTypeSlot = fnValSlot + 8;
                    emitStoreDisp32(buf, X64Reg::RBP, fnValSlot, fnVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, fnTypeSlot, fnVal.typeReg);
                    freeReg(fnVal.valueReg);
                    freeReg(fnVal.typeReg);

                    if (!compilingStandaloneFn) {
                        knownIntVars.clear();
                        knownNonNegVars.clear();
                        knownPositiveVars.clear();
                        knownFloatVars.clear();
                        knownStringVars.clear();
                        knownStructVars.clear();
                    }

                    size_t argCount = node.children.size();
                    int32_t argsBaseOffset = 0;
                    if (argCount > 0) {
                        for (size_t i = 0; i < argCount; ++i) {
                            argsBaseOffset = allocateStackSlot();
                        }
                        for (size_t i = 0; i < argCount; ++i) {
                            JITValue argVal = compileExpr(ast, node.children[i]);
                            int32_t elemValOff = argsBaseOffset + static_cast<int32_t>(i * 16);
                            int32_t elemTypeOff = elemValOff + 8;
                            emitStoreDisp32(buf, X64Reg::RBP, elemValOff, argVal.valueReg);
                            emitStoreDisp32(buf, X64Reg::RBP, elemTypeOff, argVal.typeReg);
                            freeReg(argVal.valueReg);
                            freeReg(argVal.typeReg);
                        }
                    }

                    int32_t retSlot = allocateStackSlot();
                    int32_t retTypeSlot = retSlot + 8;
                    emitActivePinnedSync();

                    struct SavedReg { X64Reg reg; uint8_t pushLow; uint8_t popLow; bool rex; };
                    static constexpr SavedReg callerSaved[] = {
                        {X64Reg::RAX, 0x50, 0x58, false},
                        {X64Reg::RCX, 0x51, 0x59, false},
                        {X64Reg::RDX, 0x52, 0x5A, false},
                        {X64Reg::RSI, 0x56, 0x5E, false},
                        {X64Reg::RDI, 0x57, 0x5F, false},
                        {X64Reg::R8,  0x50, 0x58, true},
                        {X64Reg::R9,  0x51, 0x59, true},
                        {X64Reg::R10, 0x52, 0x5A, true},
                        {X64Reg::R11, 0x53, 0x5B, true},
                    };
                    std::vector<SavedReg> savedRegs;
                    for (const SavedReg& candidate : callerSaved) {
                        int ridx = static_cast<int>(candidate.reg);
                        if (regInUse[ridx] && !regPinned[ridx]) {
                            savedRegs.push_back(candidate);
                        }
                    }
                    for (const SavedReg& saved : savedRegs) {
                        if (saved.rex) buf.emit8(0x41);
                        buf.emit8(saved.pushLow);
                    }
                    const bool needsPadding = (savedRegs.size() % 2) == 0;
                    if (needsPadding) {
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08);
                    }

                    // Validate type tag == 8 (compiled function pointer)
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                    buf.emit32(static_cast<uint32_t>(fnTypeSlot));
                    buf.emit8(0x08);
                    buf.emit8(0x74); // je ok
                    size_t jeOkPatch = buf.getOffset();
                    buf.emit8(0);
                    static const char kNotCallableMsg[] = "Call target is not a function";
                    emitMovImm64(buf, X64Reg::RDI, reinterpret_cast<uint64_t>(kNotCallableMsg));
                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_raise_runtime_error));
                    buf.patch8(jeOkPatch, static_cast<int8_t>(buf.getOffset() - (jeOkPatch + 1)));

                    // Load target function pointer into rax, args into rdi/rsi
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(fnValSlot));
                    if (argCount > 0) {
                        buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xBD);
                        buf.emit32(static_cast<uint32_t>(argsBaseOffset));
                        emitMovImm64(buf, X64Reg::RSI, static_cast<int64_t>(argCount));
                    } else {
                        buf.emit8(0x31); buf.emit8(0xFF); // xor edi, edi
                        buf.emit8(0x31); buf.emit8(0xF6); // xor esi, esi
                    }
                    buf.emit8(0xFF); buf.emit8(0xD0); // call rax

                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
                    buf.emit32(static_cast<uint32_t>(retTypeSlot));

                    if (needsPadding) {
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08);
                    }
                    for (auto rit = savedRegs.rbegin(); rit != savedRegs.rend(); ++rit) {
                        if (rit->rex) buf.emit8(0x41);
                        buf.emit8(rit->popLow);
                    }

                    JITValue finalRes;
                    finalRes.valueReg = allocateReg();
                    finalRes.typeReg = allocateReg();
                    bool resValHigh = static_cast<uint8_t>(finalRes.valueReg) >= 8;
                    buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(finalRes.valueReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    bool resTypeHigh = static_cast<uint8_t>(finalRes.typeReg) >= 8;
                    buf.emit8(0x48 | (resTypeHigh ? 0x04 : 0));
                    buf.emit8(0x8B);
                    buf.emit8(0x85 | ((static_cast<uint8_t>(finalRes.typeReg) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retTypeSlot));
                    return finalRes;
                }
            } else if (callee.type == NodeType::MEMBER_ACCESS) {
                const std::string& memberName = callee.name;
                
                // Check for module namespace calls (e.g., math.square())
                if (callee.left != INVALID_NODE) {
                    const ASTNode& moduleNode = ast.get(callee.left);
                    if (moduleNode.type == NodeType::IDENTIFIER && modules.count(moduleNode.name)) {
                        std::string namespacedName = moduleNode.name + "_" + memberName;
                        if (userFunctions.count(namespacedName)) {
                            return compileUserCall(ast, idx, namespacedName, deferUserSafepoint);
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
                                memberName == "lastIndexOf" || memberName == "count" ||
                                memberName == "startsWith" || memberName == "endsWith" ||
                                memberName == "charAt" || memberName == "CharAt" ||
                                memberName == "charCodeAt" || memberName == "CharCodeAt" ||
                                memberName == "codePointAt" || memberName == "CodePointAt" ||
                                memberName == "join" || memberName == "repeat" ||
                                memberName == "format" || memberName == "Format" ||
                                memberName == "template" || memberName == "Template" ||
                                memberName == "viewByteAt" || memberName == "ViewByteAt") requiredArgs = 2;
                            else if (memberName == "replace" || memberName == "replaceFirst" || memberName == "replaceLast" || memberName == "substring" || memberName == "Substring" ||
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
                            else if (memberName == "replaceFirst") fnPtr = reinterpret_cast<uint64_t>(jit_string_replace_first);
                            else if (memberName == "replaceLast") fnPtr = reinterpret_cast<uint64_t>(jit_string_replace_last);
                            else if (memberName == "substring" || memberName == "Substring") fnPtr = reinterpret_cast<uint64_t>(jit_string_substring);
                            else if (memberName == "charAt" || memberName == "CharAt") fnPtr = reinterpret_cast<uint64_t>(jit_string_char_at);
                            else if (memberName == "charCodeAt" || memberName == "CharCodeAt") { fnPtr = reinterpret_cast<uint64_t>(jit_string_char_code_at); retType = 0; }
                            else if (memberName == "contains") { fnPtr = reinterpret_cast<uint64_t>(jit_string_contains); retType = 0; }
                            else if (memberName == "indexOf") { fnPtr = reinterpret_cast<uint64_t>(jit_string_index_of); retType = 0; }
                            else if (memberName == "lastIndexOf") { fnPtr = reinterpret_cast<uint64_t>(jit_string_last_index_of); retType = 0; }
                            else if (memberName == "count") { fnPtr = reinterpret_cast<uint64_t>(jit_string_count); retType = 0; }
                            else if (memberName == "startsWith") { fnPtr = reinterpret_cast<uint64_t>(jit_string_starts_with); retType = 0; }
                            else if (memberName == "endsWith") { fnPtr = reinterpret_cast<uint64_t>(jit_string_ends_with); retType = 0; }
                            else if (memberName == "length" || memberName == "Length") { fnPtr = reinterpret_cast<uint64_t>(jit_string_length); retType = 0; }
                            else if (memberName == "byteLength" || memberName == "ByteLength") { fnPtr = reinterpret_cast<uint64_t>(jit_string_length); retType = 0; }
                            else if (memberName == "join" || memberName == "Join") { fnPtr = reinterpret_cast<uint64_t>(jit_string_join); retType = 4; }
                            else if (memberName == "repeat" || memberName == "Repeat") { fnPtr = reinterpret_cast<uint64_t>(jit_string_repeat); retType = 4; }
                            else if (memberName == "splitJoin" || memberName == "SplitJoin") { fnPtr = reinterpret_cast<uint64_t>(jit_string_join_parts_fast); retType = 4; }
                            else if (memberName == "format" || memberName == "Format") { fnPtr = reinterpret_cast<uint64_t>(jit_string_format); retType = 4; }
                            else if (memberName == "template" || memberName == "Template") { fnPtr = reinterpret_cast<uint64_t>(jit_string_template); retType = 4; }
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
                            else if (memberName == "traceStart" || memberName == "TraceStart") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_traceStart); requiredArgs = 1; retType = 4; }
                            else if (memberName == "traceEnd" || memberName == "TraceEnd") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_traceEnd); requiredArgs = 2; }
                            else if (memberName == "traceParent" || memberName == "TraceParent") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_traceParent); requiredArgs = 1; }
                            else if (memberName == "traceCurrent" || memberName == "TraceCurrent") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_traceCurrent); requiredArgs = 0; retType = 4; }
                            else if (memberName == "traceRender" || memberName == "TraceRender") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_traceRender); requiredArgs = 0; retType = 4; }
                            else if (memberName == "traceReset" || memberName == "TraceReset") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_traceReset); requiredArgs = 0; }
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
                            else if (memberName == "storeOpen" || memberName == "StoreOpen") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_store_open); requiredArgs = 1; retType = 0; }
                            else if (memberName == "storeClose" || memberName == "StoreClose") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_store_close); requiredArgs = 1; retType = 0; }
                            else if (memberName == "storeSync" || memberName == "StoreSync") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_store_sync); requiredArgs = 1; retType = 0; }
                            else if (memberName == "storeCompact" || memberName == "StoreCompact") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_store_compact); requiredArgs = 1; retType = 0; }
                            else if (memberName == "storeStats" || memberName == "StoreStats") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_store_stats); requiredArgs = 1; retType = 4; }
                            else if (memberName == "storeLastError" || memberName == "StoreLastError") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_store_last_error); requiredArgs = 0; retType = 4; }
                            else if (memberName == "cacheSet" || memberName == "CacheSet") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_cache_set); requiredArgs = 4; retType = 0; }
                            else if (memberName == "cacheGet" || memberName == "CacheGet") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_cache_get); requiredArgs = 2; retType = 4; }
                            else if (memberName == "cacheDelete" || memberName == "CacheDelete") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_cache_delete); requiredArgs = 2; retType = 0; }
                            else if (memberName == "sessionSet" || memberName == "SessionSet") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_session_set); requiredArgs = 3; retType = 0; }
                            else if (memberName == "sessionGet" || memberName == "SessionGet") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_session_get); requiredArgs = 2; retType = 4; }
                            else if (memberName == "sessionDelete" || memberName == "SessionDelete") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_session_delete); requiredArgs = 2; retType = 0; }
                            else if (memberName == "queuePush" || memberName == "QueuePush") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_queue_push); requiredArgs = 3; retType = 0; }
                            else if (memberName == "queueClaim" || memberName == "QueueClaim") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_queue_claim); requiredArgs = 3; retType = 4; }
                            else if (memberName == "queueLastClaimId" || memberName == "QueueLastClaimId") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_queue_last_claim_id); requiredArgs = 1; retType = 0; }
                            else if (memberName == "queueAck" || memberName == "QueueAck") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_queue_ack); requiredArgs = 2; retType = 0; }
                            else if (memberName == "queueNack" || memberName == "QueueNack") { fnPtr = reinterpret_cast<uint64_t>(jit_harness_queue_nack); requiredArgs = 2; retType = 0; }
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
                            else if (lowerName == "x25519public") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_x25519_public); requiredArgs = 1; }
                            else if (lowerName == "x25519shared") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_x25519_shared); requiredArgs = 2; }
                            else if (lowerName == "p256public") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_p256_public); requiredArgs = 1; }
                            else if (lowerName == "p256sign") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_p256_sign); requiredArgs = 2; }
                            else if (lowerName == "p256verify") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_p256_verify); requiredArgs = 3; retType = 0; }
                            else if (lowerName == "ed25519public") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_ed25519_public); requiredArgs = 1; }
                            else if (lowerName == "ed25519sign") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_ed25519_sign); requiredArgs = 2; }
                            else if (lowerName == "ed25519verify") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_ed25519_verify); requiredArgs = 3; retType = 0; }
                            else if (lowerName == "x509verify") { fnPtr = reinterpret_cast<uint64_t>(jit_crypto_x509_verify); requiredArgs = 4; retType = 0; }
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
                        if (moduleName == "json" && (memberName == "StringifyCompact" || memberName == "stringifyCompact")) {
                            std::vector<NodeIndex> valArg;
                            if (!node.children.empty()) valArg.push_back(node.children[0]);
                            auto slots = evalTypedArgsToSlots(valArg, 1);
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_stringify_compact), slots, 4);
                        }
                        if (moduleName == "json" && (memberName == "StringifyPretty" || memberName == "stringifyPretty")) {
                            std::vector<NodeIndex> valArg;
                            if (!node.children.empty()) valArg.push_back(node.children[0]);
                            auto slots = evalTypedArgsToSlots(valArg, 1);
                            if (node.children.size() >= 2) {
                                auto indSlots = evalArgsToSlots({node.children[1]});
                                slots.push_back(indSlots[0]);
                            } else {
                                padSlotZero(slots);
                            }
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_json_stringify_pretty), slots, 4);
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

