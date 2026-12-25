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
        
