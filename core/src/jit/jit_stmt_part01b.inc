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

        case NodeType::DEREF_ASSIGN: {
            CodeBuffer& buf = codegen.getCode();
            JITValue ptrVal = compileExpr(ast, node.left);
            int32_t ptrSlot = allocateStackSlot();
            emitStoreDisp32(buf, X64Reg::RBP, ptrSlot, ptrVal.valueReg);
            freeReg(ptrVal.valueReg);
            freeReg(ptrVal.typeReg);
            JITValue rhsVal = compileExpr(ast, node.right);
            X64Reg pReg = allocateReg();
            emitLoadDisp32(buf, pReg, X64Reg::RBP, ptrSlot);
            uint8_t pc = static_cast<uint8_t>(pReg);
            uint8_t vc = static_cast<uint8_t>(rhsVal.valueReg);
            uint8_t tc = static_cast<uint8_t>(rhsVal.typeReg);
            bool pHi = pc >= 8;
            bool vHi = vc >= 8;
            bool tHi = tc >= 8;
            // mov [pReg], rhsVal.valueReg
            buf.emit8(0x48 | (vHi ? 0x04 : 0) | (pHi ? 0x01 : 0));
            buf.emit8(0x89);
            if ((pc & 7) == 5) {
                buf.emit8(static_cast<uint8_t>(0x40 | ((vc & 7) << 3) | 5));
                buf.emit8(0);
            } else if ((pc & 7) == 4) {
                buf.emit8(static_cast<uint8_t>(((vc & 7) << 3) | 4));
                buf.emit8(0x24);
            } else {
                buf.emit8(static_cast<uint8_t>(((vc & 7) << 3) | (pc & 7)));
            }
            // mov [pReg + 8], rhsVal.typeReg
            buf.emit8(0x48 | (tHi ? 0x04 : 0) | (pHi ? 0x01 : 0));
            buf.emit8(0x89);
            if ((pc & 7) == 4) {
                buf.emit8(static_cast<uint8_t>(0x44 | ((tc & 7) << 3)));
                buf.emit8(0x24);
                buf.emit8(8);
            } else {
                buf.emit8(static_cast<uint8_t>(0x40 | ((tc & 7) << 3) | (pc & 7)));
                buf.emit8(8);
            }
            freeReg(pReg);
            freeReg(rhsVal.valueReg);
            freeReg(rhsVal.typeReg);
            break;
        }
            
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

