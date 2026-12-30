                // Update [rbp + tempOffset] with returned pointer (may differ after resize)
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                buf.emit32(static_cast<uint32_t>(tempOffset));
                
                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            X64Reg baseReg = allocateReg();
            bool baseHigh = static_cast<uint8_t>(baseReg) >= 8;
            buf.emit8(0x48 | (baseHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(baseReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(tempOffset));

            JITValue result;
            result.valueReg = baseReg;
            result.typeReg = allocateReg();
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(static_cast<uint64_t>(ValueType::MAP));
            
            return result;
        }
        
        case NodeType::INDEX_ACCESS: {
            // map/array[index] - load element dynamically based on type
            CodeBuffer& buf = codegen.getCode();
            if (!disableOptimizations && node.left != INVALID_NODE && node.right != INVALID_NODE) {
                const ASTNode& inlineLeft = ast.get(node.left);
                if (inlineLeft.type == NodeType::IDENTIFIER && inlineArrays.count(inlineLeft.name)) {
                    const ASTNode& indexNode = ast.get(node.right);
                    if (indexNode.type == NodeType::LITERAL_INT) {
                        ensureInlineArraySlots(inlineLeft.name);
                        const InlineArrayInfo& info = inlineArrays[inlineLeft.name];
                        int64_t indexValue = std::get<int64_t>(indexNode.literal.data);
                        X64Reg valReg = allocateReg();
                        X64Reg typeReg = allocateReg();
                        if (indexValue < 0 || indexValue >= info.maxLen) {
                            emitXorReg(buf, valReg);
                            emitXorReg(buf, typeReg);
                        } else {
                            emitLoadDisp32(buf, valReg, X64Reg::RBP, info.slots[static_cast<size_t>(indexValue)].first);
                            if (info.allInt) emitXorReg(buf, typeReg);
                            else emitLoadDisp32(buf, typeReg, X64Reg::RBP, info.slots[static_cast<size_t>(indexValue)].second);
                        }
                        JITValue result;
                        result.valueReg = valReg;
                        result.typeReg = typeReg;
                        return result;
                    }
                }
            }
            if (!disableOptimizations && node.left != INVALID_NODE && node.right != INVALID_NODE) {
                const ASTNode& fastLeft = ast.get(node.left);
                if (fastLeft.type == NodeType::IDENTIFIER && variables.count(fastLeft.name) &&
                    !variables[fastLeft.name].isXMMRegister && isStaticInt(ast, node.right)) {
                    VarLocation arrLoc = variables[fastLeft.name];
                    bool trustedPackedArray = knownPackedIntArrayVars.count(fastLeft.name) > 0;
                    bool trustedInt64Array = knownInt64ArrayVars.count(fastLeft.name) > 0;
                    bool trustedMapArray = knownMapVars.count(fastLeft.name) > 0;
                    bool trustedIntArray = knownIntArrayVars.count(fastLeft.name) > 0 || trustedPackedArray || trustedInt64Array;
                    JITValue idxVal = compileExpr(ast, node.right);
                    X64Reg idxReg = idxVal.valueReg;
                    if (idxVal.typeReg != X64Reg::RSP) freeReg(idxVal.typeReg);
                    X64Reg baseReg = allocateReg();
                    X64Reg typeReg = allocateReg();
                    if (arrLoc.isRegister) {
                        emitMovRegRegRaw(buf, baseReg, arrLoc.reg);
                    } else {
                        emitLoadDisp32(buf, baseReg, X64Reg::RBP, arrLoc.stackOffset);
                    }
                    std::vector<size_t> fastSlowJumps;
                    auto fastJmp = [&](uint8_t opcode) {
                        buf.emit8(0x0F); buf.emit8(opcode);
                        fastSlowJumps.push_back(buf.getOffset());
                        buf.emit32(0);
                    };
                    size_t earlyMapJump = 0;
                    size_t directMapJump = 0;
                    if (trustedMapArray) {
                        buf.emit8(0xE9);
                        directMapJump = buf.getOffset(); buf.emit32(0);
                    } else if (!trustedIntArray) {
                        emitLoadDisp32(buf, typeReg, X64Reg::RBP, arrLoc.stackOffset + 8);
                        emitCmpRegImm32SignExt(buf, typeReg, 6);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        earlyMapJump = buf.getOffset(); buf.emit32(0);
                        emitCmpRegImm32SignExt(buf, typeReg, 5);
                        fastJmp(0x85); // jne slow
                        emitTestReg64(buf, baseReg);
                        fastJmp(0x84); // jz slow
                    }
                    emitLoadDisp32(buf, typeReg, baseReg, -8);
                    if (trustedPackedArray || trustedInt64Array) {
                        emitCmpRegReg64(buf, idxReg, typeReg);
                        fastJmp(0x83); // jae slow (negative or out of bounds)
                    } else {
                        if (!(trustedIntArray && isStaticNonNegative(ast, node.right))) {
                            emitTestReg64(buf, idxReg);
                            fastJmp(0x88); // js slow
                        }
                        if (!trustedIntArray) {
                            emitTestReg64(buf, typeReg);
                            fastJmp(0x88); // js slow forwarded
                        }
                        emitCmpRegReg64(buf, idxReg, typeReg);
                        fastJmp(0x8D); // jge slow
                    }
                    size_t fastDoneJump = 0;
                    if (trustedPackedArray) {
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 2, true);
                        emitLoadImm32Or64(buf, typeReg, 0);
                        buf.emit8(0xE9);
                        fastDoneJump = buf.getOffset(); buf.emit32(0);
                    } else if (trustedInt64Array) {
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 3, false);
                        emitLoadImm32Or64(buf, typeReg, 0);
                        buf.emit8(0xE9);
                        fastDoneJump = buf.getOffset(); buf.emit32(0);
                    } else {
                        emitLoadDisp8_32(buf, typeReg, baseReg, -20);
                        emitCmpRegImm32SignExt(buf, typeReg, 254);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t fastPackedJump = buf.getOffset(); buf.emit32(0);
                        emitTestReg64(buf, typeReg);
                        fastJmp(0x85); // jne slow
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 3, false);
                        buf.emit8(0xE9);
                        size_t fastLoadDone = buf.getOffset(); buf.emit32(0);
                        size_t fastPacked = buf.getOffset();
                        buf.patch32(fastPackedJump, static_cast<uint32_t>(fastPacked - (fastPackedJump + 4)));
                        emitLoadIndexedLoad(buf, baseReg, baseReg, idxReg, 2, true);
                        size_t fastLoadDonePos = buf.getOffset();
                        buf.patch32(fastLoadDone, static_cast<uint32_t>(fastLoadDonePos - (fastLoadDone + 4)));
                        emitLoadImm32Or64(buf, typeReg, 0);
                        buf.emit8(0xE9);
                        fastDoneJump = buf.getOffset(); buf.emit32(0);
                    }

                    size_t slowStart = buf.getOffset();
                    for (size_t patch : fastSlowJumps) {
                        buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                    }
                    // Slow path keeps the same live registers and dispatches via runtime helpers.
                    int32_t slotMark = nextStackSlot;
                    int32_t slowArrSlot = allocateStackSlot();
                    int32_t slowIdxSlot = allocateStackSlot();
                    int32_t slowIdxTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, slowArrSlot, baseReg);
                    emitStoreDisp32(buf, X64Reg::RBP, slowIdxSlot, idxReg);
                    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(slowIdxTypeSlot));
                    buf.emit32(0);
                    emitLoadDisp32(buf, typeReg, X64Reg::RBP, arrLoc.stackOffset + 8);
                    emitCmpRegImm32SignExt(buf, typeReg, 6);
                    buf.emit8(0x0F); buf.emit8(0x84);
                    size_t mapBranchPatch = buf.getOffset(); buf.emit32(0);
                    emitCmpRegImm32SignExt(buf, typeReg, 5);
                    buf.emit8(0x0F); buf.emit8(0x84);
                    size_t arrBranchPatch = buf.getOffset(); buf.emit32(0);
                    emitCmpRegImm32SignExt(buf, typeReg, 4);
                    buf.emit8(0x0F); buf.emit8(0x85);
                    size_t errBranchPatch = buf.getOffset(); buf.emit32(0);
                    JITValue strIdxRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_string_index_get),
                                                        {slowArrSlot, slowIdxSlot}, -1);
                    emitMovRegRegRaw(buf, baseReg, strIdxRes.valueReg);
                    emitMovRegRegRaw(buf, typeReg, strIdxRes.typeReg);
                    freeReg(strIdxRes.valueReg);
                    freeReg(strIdxRes.typeReg);
                    buf.emit8(0xE9);
                    size_t strDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t arrTarget = buf.getOffset();
                    buf.patch32(arrBranchPatch, static_cast<uint32_t>(arrTarget - (arrBranchPatch + 4)));
                    JITValue arrayRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_array_get),
                                                       {slowArrSlot, slowIdxSlot}, -1);
                    emitMovRegRegRaw(buf, baseReg, arrayRes.valueReg);
                    emitMovRegRegRaw(buf, typeReg, arrayRes.typeReg);
                    freeReg(arrayRes.valueReg);
                    freeReg(arrayRes.typeReg);
                    buf.emit8(0xE9);
                    size_t arrEndJump = buf.getOffset(); buf.emit32(0);
                    buf.patch32(strDoneJump, static_cast<uint32_t>(buf.getOffset() - (strDoneJump + 4)));
                    buf.patch32(arrEndJump, static_cast<uint32_t>(buf.getOffset() - (arrEndJump + 4)));
                    buf.emit8(0xE9);
                    size_t arrayDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t errTarget = buf.getOffset();
                    buf.patch32(errBranchPatch, static_cast<uint32_t>(errTarget - (errBranchPatch + 4)));
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_raise_index_access_error));
                    size_t mapTarget = buf.getOffset();
                    buf.patch32(mapBranchPatch, static_cast<uint32_t>(mapTarget - (mapBranchPatch + 4)));
                    if (earlyMapJump != 0) {
                        buf.patch32(earlyMapJump, static_cast<uint32_t>(mapTarget - (earlyMapJump + 4)));
                    }
                    if (directMapJump != 0) {
                        buf.patch32(directMapJump, static_cast<uint32_t>(mapTarget - (directMapJump + 4)));
                    }
                    std::vector<size_t> mapFastDoneJumps;
                    {
                        X64Reg slotReg = allocateReg();
                        X64Reg tmpReg = allocateReg();
                        X64Reg countReg = allocateReg();
                        std::vector<size_t> mapFallbackJumps;
                        auto mapJcc = [&](uint8_t opcode) {
                            buf.emit8(0x0F); buf.emit8(opcode);
                            mapFallbackJumps.push_back(buf.getOffset());
                            buf.emit32(0);
                        };
                        if (!trustedMapArray) {
                            emitTestReg64Raw(buf, baseReg);
                            mapJcc(0x84);
                            emitLoadDisp32(buf, slotReg, baseReg, -8);
                            emitTestReg64Raw(buf, slotReg);
                            mapJcc(0x88);
                        }
                        emitLoadDisp32(buf, typeReg, baseReg, -16);
                        if (!trustedMapArray) {
                            emitCmpRegImm32Raw(buf, typeReg, 0);
                            mapJcc(0x8E);
                        }
                        emitMovRegRegRaw(buf, countReg, typeReg);
                        emitAddRegImm32Raw(buf, typeReg, -1);
                        emitMovRegRegRaw(buf, slotReg, idxReg);
                        emitAndRegReg64Raw(buf, slotReg, typeReg);
                        size_t probeStart = buf.getOffset();
                        emitImulRegRegImm8Raw(buf, tmpReg, slotReg, 24);
                        emitAddRegReg64Raw(buf, tmpReg, baseReg);
                        emitCmpMemImm32Raw(buf, tmpReg, 16, 0);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t notFoundPatch = buf.getOffset(); buf.emit32(0);
                        emitCmpMemImm32Raw(buf, tmpReg, 16, 1);
                        mapJcc(0x85);
                        emitCmpMemReg64Raw(buf, tmpReg, 0, idxReg);
                        buf.emit8(0x0F); buf.emit8(0x84);
                        size_t foundPatch = buf.getOffset(); buf.emit32(0);
                        emitAddRegImm32Raw(buf, slotReg, 1);
                        emitAndRegReg64Raw(buf, slotReg, typeReg);
                        emitAddRegImm32Raw(buf, countReg, -1);
                        emitTestReg64Raw(buf, countReg);
                        mapJcc(0x84);
                        buf.emit8(0xE9);
                        int32_t backProbe = static_cast<int32_t>(probeStart - (buf.getOffset() + 4));
                        buf.emit32(static_cast<uint32_t>(backProbe));
                        size_t notFound = buf.getOffset();
                        buf.patch32(notFoundPatch, static_cast<uint32_t>(notFound - (notFoundPatch + 4)));
                        emitXorReg(buf, baseReg);
                        emitXorReg(buf, typeReg);
                        buf.emit8(0xE9);
                        mapFastDoneJumps.push_back(buf.getOffset()); buf.emit32(0);
                        size_t found = buf.getOffset();
                        buf.patch32(foundPatch, static_cast<uint32_t>(found - (foundPatch + 4)));
                        emitLoadDisp32(buf, baseReg, tmpReg, 8);
                        emitMovzxMem8Raw(buf, typeReg, tmpReg, 18);
                        buf.emit8(0xE9);
                        mapFastDoneJumps.push_back(buf.getOffset()); buf.emit32(0);
                        size_t mapSlow = buf.getOffset();
                        for (size_t patch : mapFallbackJumps) {
                            buf.patch32(patch, static_cast<uint32_t>(mapSlow - (patch + 4)));
                        }
                        freeReg(slotReg);
                        freeReg(tmpReg);
                        freeReg(countReg);
                        emitStoreDisp32(buf, X64Reg::RBP, slowArrSlot, baseReg);
                        emitStoreDisp32(buf, X64Reg::RBP, slowIdxSlot, idxReg);
                        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                        buf.emit32(static_cast<uint32_t>(slowIdxTypeSlot));
                        buf.emit32(0);
                        JITValue mapRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_map_get_key_typed),
                                                         {slowArrSlot, slowIdxSlot, slowIdxTypeSlot}, -1);
                        emitMovRegRegRaw(buf, baseReg, mapRes.valueReg);
                        emitMovRegRegRaw(buf, typeReg, mapRes.typeReg);
                        freeReg(mapRes.valueReg);
                        freeReg(mapRes.typeReg);
                        size_t mapDone = buf.getOffset();
                        for (size_t p : mapFastDoneJumps) {
                            buf.patch32(p, static_cast<uint32_t>(mapDone - (p + 4)));
                        }
                    }
                    for (int32_t slot = slotMark + 16; slot <= nextStackSlot; slot += 16) {
                        emitStoreDisp32ImmZero(buf, -slot);
                    }
                    nextStackSlot = slotMark;
                    size_t allDone = buf.getOffset();
                    buf.patch32(fastDoneJump, static_cast<uint32_t>(allDone - (fastDoneJump + 4)));
                    buf.patch32(arrayDoneJump, static_cast<uint32_t>(allDone - (arrayDoneJump + 4)));
                    freeReg(idxReg);
                    JITValue fastResult;
                    fastResult.valueReg = baseReg;
                    fastResult.typeReg = typeReg;
                    return fastResult;
                }
            }
            if (!disableOptimizations && node.left != INVALID_NODE && node.right != INVALID_NODE) {
                const ASTNode& fastLeft = ast.get(node.left);
                const ASTNode& rightNode = ast.get(node.right);
                if (fastLeft.type == NodeType::IDENTIFIER && variables.count(fastLeft.name) &&
                    !variables[fastLeft.name].isXMMRegister &&
                    knownMapVars.count(fastLeft.name) > 0 &&
                    rightNode.type == NodeType::IDENTIFIER && !isStaticInt(ast, node.right)) {
                    VarLocation mapLoc = variables[fastLeft.name];
                    JITValue keyVal = compileExpr(ast, node.right);
                    X64Reg keyReg = keyVal.valueReg;
                    X64Reg keyTypeReg = keyVal.typeReg;
                    X64Reg baseReg = allocateReg();
                    X64Reg typeReg = allocateReg();
                    if (mapLoc.isRegister) emitMovRegRegRaw(buf, baseReg, mapLoc.reg);
                    else emitLoadDisp32(buf, baseReg, X64Reg::RBP, mapLoc.stackOffset);
                    emitLoadDisp32(buf, typeReg, X64Reg::RBP, mapLoc.stackOffset + 8);
                    std::vector<size_t> slowJumps;
                    auto getJcc = [&](uint8_t opcode) {
                        buf.emit8(0x0F); buf.emit8(opcode);
                        slowJumps.push_back(buf.getOffset()); buf.emit32(0);
                    };
                    emitCmpRegImm32SignExt(buf, typeReg, 6);
                    getJcc(0x85);
                    emitTestReg64(buf, baseReg);
                    getJcc(0x84);
                    emitCmpRegImm32SignExt(buf, keyTypeReg, 4);
                    getJcc(0x85);
                    emitTestReg64(buf, keyReg);
                    getJcc(0x84);
                    const X64Reg callerSavedRegs[] = {
                        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                    };
                    std::vector<X64Reg> savedOuter;
                    for (X64Reg r : callerSavedRegs) {
                        if (!regInUse[static_cast<int>(r)]) continue;
                        if (r == baseReg || r == typeReg || r == keyReg || r == keyTypeReg) continue;
                        savedOuter.push_back(r);
                    }
                    for (X64Reg r : savedOuter) emitPushRegRaw(buf, r);
                    emitPushRegRaw(buf, keyReg);
                    emitPushRegRaw(buf, baseReg);
                    emitPopRegRaw(buf, X64Reg::RDI);
                    emitPopRegRaw(buf, X64Reg::RSI);
                    buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_map_get_string_fast));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
                    emitPushRegRaw(buf, X64Reg::RDX);
                    emitPushRegRaw(buf, X64Reg::RAX);
                    emitPopRegRaw(buf, baseReg);
                    emitPopRegRaw(buf, typeReg);
                    for (auto it = savedOuter.rbegin(); it != savedOuter.rend(); ++it) {
                        emitPopRegRaw(buf, *it);
                    }
                    buf.emit8(0xE9);
                    size_t fastDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t slowStart = buf.getOffset();
                    for (size_t patch : slowJumps) {
                        buf.patch32(patch, static_cast<uint32_t>(slowStart - (patch + 4)));
                    }
                    int32_t slotMark = nextStackSlot;
                    int32_t argContainer = allocateStackSlot();
                    int32_t argType = allocateStackSlot();
                    int32_t argKey = allocateStackSlot();
                    int32_t argKeyType = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argContainer, baseReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argType, typeReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKey, keyReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argKeyType, keyTypeReg);
                    JITValue slowRes = emitNativeCall(reinterpret_cast<uint64_t>(jit_index_get_typed),
                                                      {argContainer, argType, argKey, argKeyType}, -1, false);
                    emitPushRegRaw(buf, slowRes.typeReg);
                    emitPushRegRaw(buf, slowRes.valueReg);
                    emitPopRegRaw(buf, baseReg);
                    emitPopRegRaw(buf, typeReg);
                    freeReg(slowRes.valueReg);
                    if (slowRes.typeReg != X64Reg::RSP) freeReg(slowRes.typeReg);
                    for (int32_t slot = slotMark + 16; slot <= nextStackSlot; slot += 16) {
                        emitStoreDisp32ImmZero(buf, -slot);
                    }
                    nextStackSlot = slotMark;
                    size_t fastDone = buf.getOffset();
                    buf.patch32(fastDoneJump, static_cast<uint32_t>(fastDone - (fastDoneJump + 4)));
                    freeReg(keyReg);
                    if (keyTypeReg != X64Reg::RSP) freeReg(keyTypeReg);
                    JITValue fastResult;
                    fastResult.valueReg = baseReg;
                    fastResult.typeReg = typeReg;
                    return fastResult;
                }
            }
            bool fastLiteralStringKey = false;
            uint64_t fastKeyPtrValue = 0;
            uint32_t fastKeyHashValue = 0;
            if (node.right != INVALID_NODE) {
                const ASTNode& keyNode = ast.get(node.right);
                if (keyNode.type == NodeType::LITERAL_STRING) {
                    const std::string& keyText = std::get<std::string>(keyNode.literal.data);
                    fastKeyPtrValue = reinterpret_cast<uint64_t>(jit_alloc_immortal_string(keyText));
                    fastKeyHashValue = jitHashBytes32(keyText.data(), keyText.size());
                    fastLiteralStringKey = true;
                }
            }
            int32_t valOffset = allocateStackSlot();
            int32_t typeOffset = allocateStackSlot();
            int32_t arrSlot = allocateStackSlot();
            int32_t arrTypeSlot = allocateStackSlot();
            int32_t idxSlot = allocateStackSlot();
            int32_t idxTypeSlot = allocateStackSlot();

            JITValue arrVal = compileExpr(ast, node.left);
            X64Reg arrReg = arrVal.valueReg;
            X64Reg tReg = arrVal.typeReg;

            // Save arrVal.valueReg to [rbp + arrSlot]
            bool arrHigh = static_cast<uint8_t>(arrReg) >= 8;
            buf.emit8(0x48 | (arrHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(arrReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // Save arrVal.typeReg to [rbp + arrTypeSlot]
            bool tHigh = static_cast<uint8_t>(tReg) >= 8;
            buf.emit8(0x48 | (tHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(tReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));

            freeReg(arrVal.valueReg);
            freeReg(arrVal.typeReg);

            JITValue idxVal = compileExpr(ast, node.right);
            X64Reg idxReg = idxVal.valueReg;

            // Save idxVal.valueReg to [rbp + idxSlot]
            bool idxHigh = static_cast<uint8_t>(idxReg) >= 8;
            buf.emit8(0x48 | (idxHigh ? 0x04 : 0));
            buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(idxReg) & 0x7) << 3));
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

            // Allow ARRAY (5) and STRING (4); reject other non-indexable targets.
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(5);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t arrayOkJump = buf.size();
            buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(static_cast<uint8_t>(ValueType::STRING));
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t strOkJump = buf.size();
            buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_raise_index_access_error));
            size_t arrayOkPos = buf.size();
            buf.patch32(arrayOkJump, static_cast<uint32_t>(arrayOkPos - (arrayOkJump + 4)));
            buf.patch32(strOkJump, static_cast<uint32_t>(arrayOkPos - (strOkJump + 4)));
            
            // --- ARRAY GET ---
            std::vector<size_t> arrayGetFastDoneJumps;
            {
                const X64Reg fastScratch[] = {X64Reg::RAX, X64Reg::RCX, X64Reg::RDX};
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
                jmpSlow(0x85); // jne slow
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
                jmpSlow(0x88); // js slow
                // magic check
                buf.emit8(0x8B); buf.emit8(0x50); buf.emit8(0xE8); // mov edx, [rax - 24]
                buf.emit8(0x81); buf.emit8(0xFA); buf.emit32(0x41525259u); // cmp edx, ARRAY_MAGIC
                jmpSlow(0x85); // jne slow
                // size
                emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RAX, -8);
                buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xD2); // test rdx, rdx
                jmpSlow(0x88); // js slow forwarded
                buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD1); // cmp rcx, rdx
                jmpSlow(0x8D); // jge slow
                // elemType
                buf.emit8(0x8B); buf.emit8(0x50); buf.emit8(0xEC); // mov edx, [rax - 20]
                buf.emit8(0x81); buf.emit8(0xFA); buf.emit32(254u); // cmp edx, PACKED_INT
                buf.emit8(0x0F); buf.emit8(0x84); size_t packedJump = buf.getOffset(); buf.emit32(0);
                buf.emit8(0x85); buf.emit8(0xD2); // test edx, edx
                jmpSlow(0x85); // jne slow
                // generic int64 load
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x04); buf.emit8(0xC8); // mov rax, [rax + rcx*8]
                buf.emit8(0xEB); size_t loadDoneJump1 = buf.getOffset(); buf.emit8(0);
                size_t packedTarget = buf.getOffset();
                buf.patch32(packedJump, static_cast<uint32_t>(packedTarget - (packedJump + 4)));
                buf.emit8(0x48); buf.emit8(0x63); buf.emit8(0x04); buf.emit8(0x88); // movsxd rax, dword [rax + rcx*4]
                size_t loadDone = buf.getOffset();
                buf.patch8(loadDoneJump1, static_cast<uint8_t>(loadDone - (loadDoneJump1 + 1)));
                emitStoreDisp32(buf, X64Reg::RBP, valOffset, X64Reg::RAX);
                emitXorReg(buf, X64Reg::RDX);
                emitStoreDisp32(buf, X64Reg::RBP, typeOffset, X64Reg::RDX);
                for (auto it = savedFast.rbegin(); it != savedFast.rend(); ++it) {
                    bool hi = static_cast<uint8_t>(*it) >= 8;
                    if (hi) buf.emit8(0x41);
                    buf.emit8(static_cast<uint8_t>(0x58 + (static_cast<uint8_t>(*it) & 0x7)));
                }
                buf.emit8(0xE9);
                arrayGetFastDoneJumps.push_back(buf.getOffset());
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
            }
            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
            
            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // RSI = [rbp + idxSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));
            
            // Call jit_array_get or jit_string_index_get depending on receiver type tag
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrTypeSlot));
            buf.emit8(static_cast<uint8_t>(ValueType::STRING));
            buf.emit8(0x74); buf.emit8(12); // je .strGet (mov rax, imm64 [10] + jmp rel8 [2])
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_array_get));
            buf.emit8(0xEB); buf.emit8(10); // jmp .doCall (mov rax, imm64 [10])
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_string_index_get));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save RAX (value) to valOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); 
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            // Save RDX (type) to typeOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            
            buf.emit8(0xE9); // jmp loadResultTarget
            size_t doneJump = buf.size();
            buf.emit32(0);
            
            // --- MAP GET ---
            size_t isMapTarget = buf.size();
            buf.patch32(isMapJump, static_cast<int32_t>(isMapTarget - (isMapJump + 4)));

            size_t fastMapDonePatch = 0;
            if (fastLiteralStringKey) {
                int freePreferred = 0;
                const X64Reg preferredRegs[] = {X64Reg::RAX, X64Reg::RCX, X64Reg::RDX,
                                                X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11};
                for (X64Reg reg : preferredRegs) {
                    if (!regInUse[static_cast<int>(reg)]) ++freePreferred;
                }
                if (freePreferred >= 3) {
                    X64Reg mapReg = allocateReg();
                    X64Reg auxReg = allocateReg();
                    X64Reg keyReg = allocateReg();
                    auto emitTestSelf = [&](X64Reg reg) {
                        uint8_t code = static_cast<uint8_t>(reg);
                        bool high = code >= 8;
                        buf.emit8(0x48 | (high ? 0x05 : 0));
                        buf.emit8(0x85);
                        buf.emit8(0xC0 | ((code & 7) << 3) | (code & 7));
                    };
                    std::vector<size_t> slowPatches;
                    auto emitJcc32 = [&](uint8_t opcode) {
                        buf.emit8(0x0F);
                        buf.emit8(opcode);
                        slowPatches.push_back(buf.size());
                        buf.emit32(0);
                    };
                    emitLoadDisp32(buf, mapReg, X64Reg::RBP, arrSlot);
                    emitTestSelf(mapReg);
                    emitJcc32(0x84); // jz slow
                    emitLoadDisp32(buf, auxReg, mapReg, -8); // map size
                    emitTestSelf(auxReg);
                    emitJcc32(0x88); // js slow (forwarded map)
                    emitLoadDisp32(buf, auxReg, mapReg, -16); // capacity
                    {
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        buf.emit8(0x48 | (auxCode >= 8 ? 0x01 : 0));
                        buf.emit8(0xFF);
                        buf.emit8(0xC8 | (auxCode & 7)); // dec auxReg -> mask
                    }
                    emitMovImm64(buf, keyReg, fastKeyHashValue);
                    {
                        uint8_t keyCode = static_cast<uint8_t>(keyReg);
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        buf.emit8(0x48 | (auxCode >= 8 ? 0x04 : 0) | (keyCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x21); // and keyReg, auxReg
                        buf.emit8(0xC0 | ((auxCode & 7) << 3) | (keyCode & 7));
                    }
                    {
                        uint8_t keyCode = static_cast<uint8_t>(keyReg);
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        bool keyHigh = keyCode >= 8;
                        bool auxHigh = auxCode >= 8;
                        buf.emit8(0x48 | (auxHigh ? 0x04 : 0) |
                                  (keyHigh ? 0x02 : 0) | (keyHigh ? 0x01 : 0));
                        buf.emit8(0x8D); // lea auxReg, [keyReg + keyReg*2]
                        buf.emit8(0x04 | ((auxCode & 7) << 3));
                        buf.emit8(0x40 | ((keyCode & 7) << 3) | (keyCode & 7));
                        buf.emit8(0x48 | (auxHigh ? 0x01 : 0));
                        buf.emit8(0xC1);
                        buf.emit8(0xE0 | (auxCode & 7));
                        buf.emit8(3);
                        uint8_t mapCode = static_cast<uint8_t>(mapReg);
                        buf.emit8(0x48 | (auxHigh ? 0x04 : 0) | (mapCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x01); // add mapReg, auxReg
                        buf.emit8(0xC0 | ((auxCode & 7) << 3) | (mapCode & 7));
                    }
                    emitMovImm64(buf, keyReg, fastKeyPtrValue);
                    {
                        uint8_t mapCode = static_cast<uint8_t>(mapReg);
                        uint8_t keyCode = static_cast<uint8_t>(keyReg);
                        if (mapCode >= 8) buf.emit8(0x41);
                        buf.emit8(0x80);
                        buf.emit8(0x78 | (mapCode & 7));
                        buf.emit8(16);
                        buf.emit8(1);
                        if (mapCode >= 8) buf.emit8(0x41);
                        buf.emit8(0x80);
                        buf.emit8(0x78 | (mapCode & 7));
                        buf.emit8(17);
                        buf.emit8(4);
                        buf.emit8(0x48 | (keyCode >= 8 ? 0x04 : 0) | (mapCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x39); // cmp [mapReg], keyReg
                        buf.emit8((keyCode & 7) << 3 | (mapCode & 7));
                    }
                    emitJcc32(0x85); // jne slow
                    {
                        uint8_t auxCode = static_cast<uint8_t>(auxReg);
                        uint8_t mapCode = static_cast<uint8_t>(mapReg);
                        emitLoadDisp32(buf, auxReg, mapReg, 8);
                        emitStoreDisp32(buf, X64Reg::RBP, valOffset, auxReg);
                        buf.emit8(0x40 | (auxCode >= 8 ? 0x04 : 0) | (mapCode >= 8 ? 0x01 : 0));
                        buf.emit8(0x0F);
                        buf.emit8(0xB6);
                        buf.emit8(0x40 | ((auxCode & 7) << 3) | (mapCode & 7));
                        buf.emit8(18);
                        emitStoreDisp32(buf, X64Reg::RBP, typeOffset, auxReg);
                    }
                    buf.emit8(0xE9);
                    fastMapDonePatch = buf.size();
                    buf.emit32(0);
                    size_t slowStart = buf.size();
                    for (size_t patch : slowPatches) {
                        buf.patch32(patch, static_cast<int32_t>(slowStart - (patch + 4)));
                    }
                    freeReg(mapReg);
                    freeReg(auxReg);
                    freeReg(keyReg);
                }
            }

            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
            buf.emit8(0x56); buf.emit8(0x57); // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
            
            // 16-byte align
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = [rbp + arrSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(arrSlot));

            // RSI = [rbp + idxSlot]; RDX = [rbp + idxTypeSlot]
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
            buf.emit32(static_cast<uint32_t>(idxSlot));
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(idxTypeSlot));
            
            // Call jit_map_get_key_typed (returns value in RAX and type in RDX)
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_map_get_key_typed));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // Restore Stack
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx

            // Save RAX (value) to valOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); 
            buf.emit32(static_cast<uint32_t>(valOffset));
            
            // Save RDX (type) to typeOffset
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
            buf.emit32(static_cast<uint32_t>(typeOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
            buf.emit8(0x5F); buf.emit8(0x5E); // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            
