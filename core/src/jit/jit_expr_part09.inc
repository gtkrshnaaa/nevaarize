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
                
