            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStart - (scalarJumpPatch + 4)));
            buf.patch32(typeSlowPatch, static_cast<uint32_t>(scalarStart - (typeSlowPatch + 4)));
            buf.patch32(capSlowPatch, static_cast<uint32_t>(scalarStart - (capSlowPatch + 4)));
            buf.patch32(elemSlowPatch, static_cast<uint32_t>(scalarStart - (elemSlowPatch + 4)));
            for (size_t p : rangeSlowPatches) {
                buf.patch32(p, static_cast<uint32_t>(scalarStart - (p + 4)));
            }
            buf.patch32(sizeSlowPatch, static_cast<uint32_t>(scalarStart - (sizeSlowPatch + 4)));
            // Fast inline loop for the remaining (< 64) canonical counter pushes.
            {
                std::vector<size_t> cBails;
                auto cJcc = [&](uint8_t opcode) {
                    buf.emit8(0x0F); buf.emit8(opcode);
                    cBails.push_back(buf.getOffset()); buf.emit32(0);
                };
                emitMovRegReg(X64Reg::R8, rReg);
                emitSubRegRegRaw(buf, X64Reg::R8, lReg);
                emitTestReg64Raw(buf, X64Reg::R8);
                cJcc(0x8E);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
                buf.emit8(5);
                cJcc(0x85);
                if (fastPushRecvLoc.isRegister) {
                    emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
                } else {
                    emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
                }
                emitTestReg64Raw(buf, X64Reg::RDI);
                cJcc(0x84);
                emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);
                emitTestReg64Raw(buf, X64Reg::RCX);
                cJcc(0x88);
                emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16);
                emitMovRegReg(X64Reg::RAX, X64Reg::RCX);
                emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::R8);
                emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
                cJcc(0x8F);
                emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
                cJcc(0x85);
                emitMovImm64(buf, X64Reg::RDX, 0xFFFFFFFF80000000ULL);
                emitCmpRegReg64Raw(buf, lReg, X64Reg::RDX);
                cJcc(0x8C);
                emitMovRegReg(X64Reg::RAX, rReg);
                emitAddRegImm32Raw(buf, X64Reg::RAX, -1);
                buf.emit8(0x48); buf.emit8(0x3D);
                buf.emit32(0x7FFFFFFFu);
                cJcc(0x8F);
                emitMovRegReg(X64Reg::RAX, lReg);
                emitMovRegReg(X64Reg::R10, X64Reg::RCX);
                buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(2); // shl r10,2
                emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
                size_t cLoop = buf.getOffset();
                buf.emit8(0x41); buf.emit8(0x89); buf.emit8(0x02); // mov [r10], eax (value in rax)
                emitAddRegImm32Raw(buf, X64Reg::RAX, 1);
                emitAddRegImm32Raw(buf, X64Reg::R10, 4);
                emitAddRegImm32Raw(buf, X64Reg::R8, -1);
                emitTestReg64Raw(buf, X64Reg::R8);
                buf.emit8(0x0F); buf.emit8(0x85);
                int32_t cBack = static_cast<int32_t>(cLoop - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(cBack));
                emitMovRegReg(X64Reg::RAX, rReg);
                emitSubRegRegRaw(buf, X64Reg::RAX, lReg);
                emitAddRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                emitStoreDisp32Raw(buf, X64Reg::RDI, -8, X64Reg::RCX);
                emitMovRegReg(lReg, rReg);
                buf.emit8(0xE9);
                size_t cSuccess = buf.getOffset(); buf.emit32(0);
                size_t cFallback = buf.getOffset();
                for (size_t pt : cBails) buf.patch32(pt, static_cast<uint32_t>(cFallback - (pt + 4)));
                emitSyncPinnedVars();
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
                size_t cBranchEnd = buf.getOffset();
                buf.patch32(cSuccess, static_cast<uint32_t>(cBranchEnd - (cSuccess + 4)));
            }
        } else if (fastGenericAppendLoop) {
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastGenericFlagSlot));
            buf.emit8(0);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t scalarGenericJump = buf.getOffset(); buf.emit32(0);
            emitSyncPinnedVars();
            JITValue rhsVal = compileExpr(ast, fastGenericRhs);
            int32_t rhsValSlot = allocateStackSlot();
            int32_t rhsTypeSlot = rhsValSlot + 8;
            emitStoreDisp32(buf, X64Reg::RBP, rhsValSlot, rhsVal.valueReg);
            emitStoreDisp32(buf, X64Reg::RBP, rhsTypeSlot, rhsVal.typeReg);
            freeReg(rhsVal.valueReg);
            freeReg(rhsVal.typeReg);
            emitGCSafepoint();
            emitSyncPinnedVars();
            if (fastGenericLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastGenericLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastGenericLoc.stackOffset);
            }
            emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, rhsValSlot);
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RBP, rhsTypeSlot);
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_add_any));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
            if (fastGenericLoc.isRegister) {
                emitMovRegReg(fastGenericLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastGenericLoc.stackOffset, X64Reg::RAX);
            }
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(1);
            buf.emit8(0xE9);
            int32_t genericBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(genericBack));
            size_t scalarGenericStart = buf.getOffset();
            buf.patch32(scalarGenericJump, static_cast<uint32_t>(scalarGenericStart - (scalarGenericJump + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastIntAccumLoop) {
            constexpr int ACC_BLOCK = 8;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(ACC_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarPatch = buf.getOffset(); buf.emit32(0);
            freeReg(diffReg);
            X64Reg accReg = variables[fastIntAccumName].reg;
            X64Reg scratch = X64Reg::RSP;
            if (fastIntAccumMasked) scratch = allocateReg();
            auto emitAddAccumBlock = [&](X64Reg baseReg, X64Reg valueReg) {
                uint8_t a = static_cast<uint8_t>(baseReg);
                uint8_t v = static_cast<uint8_t>(valueReg);
                bool ah = a >= 8;
                bool vh = v >= 8;
                buf.emit8(0x48 | (ah ? 0x04 : 0) | (vh ? 0x02 : 0) | (ah ? 0x01 : 0));
                buf.emit8(0x8D);
                buf.emit8(0x40 | ((a & 0x7) << 3) | 0x04);
                buf.emit8(0xC0 | ((v & 0x7) << 3) | (a & 0x7));
                buf.emit8(static_cast<uint8_t>(ACC_BLOCK * (ACC_BLOCK - 1) / 2));
            };
            auto emitAdvanceCounter = [&]() {
                buf.emit8(0x48 | (lHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
                buf.emit8(static_cast<uint8_t>(ACC_BLOCK));
            };
            bool fastBlockSum = !fastIntAccumMasked ||
                (fastIntAccumMask >= static_cast<uint64_t>(ACC_BLOCK - 1));
            if (fastBlockSum) {
                size_t wrapPatch = 0;
                bool hasWrapCheck = false;
                if (fastIntAccumMasked) {
                    emitMovRegReg(scratch, lReg);
                    bool sh = static_cast<uint8_t>(scratch) >= 8;
                    buf.emit8(0x48 | (sh ? 0x01 : 0));
                    buf.emit8(0x81);
                    buf.emit8(0xE0 | (static_cast<uint8_t>(scratch) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastIntAccumMask));
                    buf.emit8(0x48 | (sh ? 0x01 : 0));
                    buf.emit8(0x81);
                    buf.emit8(0xF8 | (static_cast<uint8_t>(scratch) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastIntAccumMask - (ACC_BLOCK - 1)));
                    buf.emit8(0x0F); buf.emit8(0x87);
                    wrapPatch = buf.getOffset(); buf.emit32(0);
                    hasWrapCheck = true;
                    emitAddAccumBlock(accReg, scratch);
                } else {
                    emitAddAccumBlock(accReg, lReg);
                }
                emitAdvanceCounter();
                buf.emit8(0xE9);
                int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(fastBack));
                size_t scalarStart = buf.getOffset();
                buf.patch32(scalarPatch, static_cast<uint32_t>(scalarStart - (scalarPatch + 4)));
                if (hasWrapCheck) {
                    buf.patch32(wrapPatch, static_cast<uint32_t>(scalarStart - (wrapPatch + 4)));
                }
                if (fastIntAccumMasked) freeReg(scratch);
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            } else {
                for (int u = 0; u < ACC_BLOCK; ++u) {
                    emitMovRegReg(scratch, lReg);
                    bool sh = static_cast<uint8_t>(scratch) >= 8;
                    buf.emit8(0x48 | (sh ? 0x01 : 0));
                    buf.emit8(0x81);
                    buf.emit8(0xE0 | (static_cast<uint8_t>(scratch) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastIntAccumMask));
                    bool dh = static_cast<uint8_t>(accReg) >= 8;
                    buf.emit8(0x48 | (sh ? 0x04 : 0) | (dh ? 0x01 : 0));
                    buf.emit8(0x01);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(scratch) & 0x7) << 3) |
                                      (static_cast<uint8_t>(accReg) & 0x7));
                    buf.emit8(0x48 | (lHigh ? 0x01 : 0));
                    buf.emit8(0xFF);
                    buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
                }
                freeReg(scratch);
                buf.emit8(0xE9);
                int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(fastBack));
                size_t scalarStart = buf.getOffset();
                buf.patch32(scalarPatch, static_cast<uint32_t>(scalarStart - (scalarPatch + 4)));
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            }
        } else if (fastStructAccumLoop) {
            constexpr int ACC_BLOCK = 8;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(ACC_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarPatch = buf.getOffset(); buf.emit32(0);
            freeReg(diffReg);
            X64Reg objReg = variables[fastStructAccumObjName].reg;
            X64Reg totalReg = variables[fastStructAccumTotalName].reg;
            X64Reg scratch = allocateReg();
            buf.emit8(0x48); buf.emit8(0x83);
            buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStructAccumObjLoc.stackOffset + 8));
            buf.emit8(7);
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t typeBadPatch = buf.getOffset(); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83);
            buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStructAccumTotalLoc.stackOffset + 8));
            buf.emit8(0);
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t totalTypeBadPatch = buf.getOffset(); buf.emit32(0);
            emitXorReg(buf, scratch);
            emitStoreDisp32(buf, objReg, fastStructAccumFieldOffset + 8, scratch);
            for (int u = 0; u < ACC_BLOCK; ++u) {
                X64Reg valueReg = lReg;
                if (fastStructAccumMul != 1) {
                    bool sh = static_cast<uint8_t>(scratch) >= 8;
                    buf.emit8(0x48 | (sh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
                    buf.emit8(0x69);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(scratch) & 0x7) << 3) |
                                      (static_cast<uint8_t>(lReg) & 0x7));
                    buf.emit32(static_cast<uint32_t>(fastStructAccumMul));
                    valueReg = scratch;
                }
                emitStoreDisp32(buf, objReg, fastStructAccumFieldOffset, valueReg);
                bool vh = static_cast<uint8_t>(valueReg) >= 8;
                bool th = static_cast<uint8_t>(totalReg) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0) | (th ? 0x01 : 0));
                buf.emit8(0x01);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3) |
                                  (static_cast<uint8_t>(totalReg) & 0x7));
                buf.emit8(0x48 | (lHigh ? 0x01 : 0));
                buf.emit8(0xFF);
                buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            }
            freeReg(scratch);
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));
            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarPatch, static_cast<uint32_t>(scalarStart - (scalarPatch + 4)));
            buf.patch32(typeBadPatch, static_cast<uint32_t>(scalarStart - (typeBadPatch + 4)));
            buf.patch32(totalTypeBadPatch, static_cast<uint32_t>(scalarStart - (totalTypeBadPatch + 4)));
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastBlockLoop) {
            // Block-counted fast loop: one distance check per block iteration.
            constexpr int PACKED_FLOAT_BLOCK = 64;
            const int blockFactor = packedFloat.active ? PACKED_FLOAT_BLOCK
                : (fastFloatAccum ? 32 : FAST_BLOCK_FACTOR);
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            // mov diffReg, limitReg
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            // sub diffReg, counterReg
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | (static_cast<uint8_t>(diffReg) & 0x7));
            // cmp diffReg, blockFactor
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83);
            buf.emit8(0xF8 | (static_cast<uint8_t>(diffReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(blockFactor));
            // jl scalar tail
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset();
            buf.emit32(0);
            freeReg(diffReg);

            if (packedFloat.active) {
                uint8_t cIdx = static_cast<uint8_t>(packedFloat.constXMM) -
                               static_cast<uint8_t>(X64Reg::XMM0);
                for (int u = 0; u < blockFactor / 2; ++u) {
                    X64Reg pairXMM = packedFloat.pairs[static_cast<size_t>(u) % packedFloat.pairs.size()];
                    uint8_t pIdx = static_cast<uint8_t>(pairXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                    buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x58); // addpd pair, const
                    buf.emit8(0xC0 | (pIdx << 3) | cIdx);
                }
                bool cHigh = static_cast<uint8_t>(lReg) >= 8;
                buf.emit8(0x48 | (cHigh ? 0x01 : 0));
                buf.emit8(0x83);
                buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
                buf.emit8(static_cast<uint8_t>(blockFactor));
            } else {
                bool emittedFastFloat = false;
                if (fastFloatAccum && skipCounterInFastBlock && xmmPins.size() == 1) {
                    std::string constKey = nevaarize::formatDecimal(fastFloatConstBits);
                    auto constIt = hoistedFloatConstants.find(constKey);
                    if (constIt != hoistedFloatConstants.end()) {
                        X64Reg valXmm = xmmPins.front().xmmReg;
                        X64Reg constXmm = constIt->second;
                        uint8_t vIdx = static_cast<uint8_t>(valXmm) - static_cast<uint8_t>(X64Reg::XMM0);
                        uint8_t cIdx = static_cast<uint8_t>(constXmm) - static_cast<uint8_t>(X64Reg::XMM0);
                        uint8_t rex = 0x40;
                        if (vIdx >= 8) rex |= 0x04;
                        if (cIdx >= 8) rex |= 0x01;
                        for (int u = 0; u < blockFactor; ++u) {
                            if (rex != 0x40) buf.emit8(rex);
                            buf.emit8(0xF2);
                            buf.emit8(0x0F); buf.emit8(0x58);
                            buf.emit8(0xC0 | ((vIdx & 7) << 3) | (cIdx & 7));
                        }
                        X64Reg cReg = variables[ast.get(cond.left).name].reg;
                        bool cHigh = static_cast<uint8_t>(cReg) >= 8;
                        buf.emit8(0x48 | (cHigh ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(cReg) & 0x7));
                        buf.emit8(static_cast<uint8_t>(blockFactor));
                        emittedFastFloat = true;
                    }
                }
                if (!emittedFastFloat) {
                    for (int u = 0; u < blockFactor; ++u) {
                        selectAccumulatorRegs(u);
                        if (!(skipCounterInFastBlock && bodyOnlyCounterIncrement)) {
                            emitFastBodyIteration();
                        }
                    }
                    if (skipCounterInFastBlock) {
                        X64Reg cReg = variables[ast.get(cond.left).name].reg;
                        bool cHigh = static_cast<uint8_t>(cReg) >= 8;
                        buf.emit8(0x48 | (cHigh ? 0x01 : 0));
                        buf.emit8(0x83);
                        buf.emit8(0xC0 | (static_cast<uint8_t>(cReg) & 0x7));
                        buf.emit8(static_cast<uint8_t>(blockFactor));
                    }
                }
                selectAccumulatorRegs(0);
            }
            // jmp fast loop start
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStart - (scalarJumpPatch + 4)));
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (genericBlockUnroll) {
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            bool dHigh = static_cast<uint8_t>(diffReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            uint8_t dCode = static_cast<uint8_t>(diffReg) & 7;
            uint8_t rCode = static_cast<uint8_t>(rReg) & 7;
            uint8_t lCode = static_cast<uint8_t>(lReg) & 7;
            // diff = counter - limit (descending) or limit - counter (ascending)
            buf.emit8(0x48 | (lHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x89);
            buf.emit8(0xC0 | (lCode << 3) | dCode);
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (dHigh ? 0x01 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | (rCode << 3) | dCode);
            if (!genericDescending) {
                // The copy above computes counter - limit; invert with neg for ascending.
                buf.emit8(0x48 | (dHigh ? 0x01 : 0));
                buf.emit8(0xF7); buf.emit8(0xD8 | dCode);
            }
            buf.emit8(0x48 | (dHigh ? 0x01 : 0));
            buf.emit8(0x83); buf.emit8(0xF8 | dCode);
            constexpr int GENERIC_BLOCK_FACTOR = 8;
            buf.emit8(static_cast<uint8_t>(GENERIC_BLOCK_FACTOR));
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset();
            buf.emit32(0);
            freeReg(diffReg);
            for (int u = 0; u < GENERIC_BLOCK_FACTOR; ++u) {
                compileStatement(ast, node.right);
            }
            buf.emit8(0xE9);
            int32_t blockBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(blockBack));
            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStart - (scalarJumpPatch + 4)));
            compileStatement(ast, node.right);
        } else if (allowGenericUnroll) {
            // Unrolled loop body with accumulator interleaving
            for (int u = 0; u < UNROLL_FACTOR; ++u) {
                selectAccumulatorRegs(u);
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
                
                // After each unrolled body except the last, check if we've exceeded limit
                if (u < UNROLL_FACTOR - 1) {
                    X64Reg lReg = variables[ast.get(cond.left).name].reg;
                    X64Reg rReg = variables[ast.get(cond.right).name].reg;
                    bool lHigh = static_cast<uint8_t>(lReg) >= 8;
                    bool rHigh = static_cast<uint8_t>(rReg) >= 8;
                    
                    buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
                    buf.emit8(0x39);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(lReg) & 0x7));
                    
                    uint8_t jccOpcode2 = 0;
                    switch (cond.binaryOp) {
                        case BinaryOp::LT:  jccOpcode2 = 0x8D; break;
                        case BinaryOp::GT:  jccOpcode2 = 0x8E; break;
                        case BinaryOp::LTE: jccOpcode2 = 0x8F; break;
                        case BinaryOp::GTE: jccOpcode2 = 0x8C; break;
                        default: break;
                    }
                    
                    buf.emit8(0x0F);
                    buf.emit8(jccOpcode2);
                    size_t earlyExitPatch = buf.getOffset();
                    buf.emit32(0);
                    unrollExitPatches.push_back(earlyExitPatch);
                }
            }
            selectAccumulatorRegs(0);
        } else {
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        }
    } else {
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }
    }

    LoopContext finishedWhileCtx = std::move(loopStack.back());
    loopStack.pop_back();

    for (size_t patchOffset : finishedWhileCtx.continuePatches) {
        buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopStart - (patchOffset + 4))));
    }
    
    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));
    
    // loop_end: patch the jz
    size_t loopEnd = buf.getOffset();
    int32_t jzOffset = static_cast<int32_t>(loopEnd - (jzPatch + 4));
    buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));

    // Patch early exit points from unrolled loop iterations
    for (size_t patchOffset : unrollExitPatches) {
        int32_t earlyExitOffset = static_cast<int32_t>(loopEnd - (patchOffset + 4));
        buf.patch32(patchOffset, static_cast<uint32_t>(earlyExitOffset));
    }

    for (size_t patchOffset : finishedWhileCtx.breakPatches) {
        buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopEnd - (patchOffset + 4))));
    }

    if (packedFloat.active) {
        uint8_t pIdx = static_cast<uint8_t>(packedFloat.primaryXMM) -
                       static_cast<uint8_t>(X64Reg::XMM0);
        for (X64Reg pairXMM : packedFloat.pairs) {
            uint8_t pairIdx = static_cast<uint8_t>(pairXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            // addsd primary, pair (low lane)
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
            buf.emit8(0xC0 | (pIdx << 3) | pairIdx);
            // movhlps xmm0, pair (high lane into low scratch)
            buf.emit8(0x0F); buf.emit8(0x12); buf.emit8(0xC0 | pairIdx);
            // addsd primary, xmm0
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
            buf.emit8(0xC0 | (pIdx << 3));
            freeXMMReg(pairXMM);
        }
    }

    // Merge shadow accumulators into primary: addsd primary, shadow
    for (const auto& sa : shadowAccums) {
        uint8_t pIdx = static_cast<uint8_t>(sa.primaryXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        for (X64Reg shadowXMM : sa.shadows) {
            uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
            buf.emit8(0xC0 | (pIdx << 3) | sIdx);
            freeXMMReg(shadowXMM);
        }
    }

    activePinnedSync = previousPinnedSync;

    // Restore Pinned Variables and Store back to stack
    if (counterPinned && counterNewPin) {
        emitStoreDisp32(buf, X64Reg::RBP, oldCounterLoc.stackOffset, counterPinReg);
        variables[pinnedCounter] = oldCounterLoc;
        regInUse[static_cast<int>(counterPinReg)] = false;
        regPinned[static_cast<int>(counterPinReg)] = false;
    }
    if (limitPinned && limitNewPin) {
        emitStoreDisp32(buf, X64Reg::RBP, oldLimitLoc.stackOffset, limitPinReg);
        variables[pinnedLimit] = oldLimitLoc;
        regInUse[static_cast<int>(limitPinReg)] = false;
        regPinned[static_cast<int>(limitPinReg)] = false;
    }

    // Restore dynamically pinned variables to stack context
    for (const auto& pv : dynamicPins) {
        bool regHigh = static_cast<uint8_t>(pv.reg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(pv.reg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));
        variables[pv.name] = pv.oldLoc;
        regInUse[static_cast<int>(pv.reg)] = false;
        regPinned[static_cast<int>(pv.reg)] = false;
    }

    // Callee-saved registers restored in emitEpilogue

    // Restore XMM-pinned float variables to stack
    for (const auto& xpv : xmmPins) {
        uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
        int32_t offset = xpv.oldLoc.stackOffset;

        // movsd [rbp + offset], xmmN
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
        buf.emit8(0x85 | (xmmIdx << 3));
        buf.emit32(static_cast<uint32_t>(offset));

        variables[xpv.name] = xpv.oldLoc;
        freeXMMReg(xpv.xmmReg);
    }

    // Release hoisted float constant XMM registers
    for (const auto& hc : hoistedFloatConstants) {
        freeXMMReg(hc.second);
    }
    hoistedFloatConstants = prevHoistedConstants;

    // Intersect post-loop static types with loop-entry invariant types (loop may run 0 times)
    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };
    intersectSet(knownIntVars, loopEntryInt);
    intersectSet(knownNonNegVars, loopEntryNonNeg);
    intersectSet(knownPositiveVars, loopEntryPositive);
    intersectSet(knownFloatVars, loopEntryFloat);
    intersectSet(knownStringVars, loopEntryStr);
    intersectSet(knownIntArrayVars, loopEntryIntArr);
    intersectSet(knownPackedIntArrayVars, loopEntryPackedArr);
}

// Compile for loop (supports Range iteration) - fully optimized with register pinning,
// dynamic variable allocation, inline condition, and loop unrolling.
void JIT::compileFor(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    const std::string& iterName = node.name;

    if (node.left == INVALID_NODE) return;

    invalidateLoopStaticTypes(ast, node.right);
    knownPackedIntArrayVars.clear();
    auto loopEntryInt = knownIntVars;
    auto loopEntryNonNeg = knownNonNegVars;
    auto loopEntryPositive = knownPositiveVars;
    auto loopEntryFloat = knownFloatVars;
    auto loopEntryStr = knownStringVars;
    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };

    const ASTNode& iterable = ast.get(node.left);

    // Check if iterable is Range() call
    bool isRange = false;
    if (iterable.type == NodeType::CALL && iterable.left != INVALID_NODE) {
        const ASTNode& callee = ast.get(iterable.left);
        if (callee.type == NodeType::IDENTIFIER && callee.name == "Range" && iterable.children.size() >= 2) {
            isRange = true;
        }
    }

    if (!isRange) {
        CodeBuffer& buf = codegen.getCode();
        
        // Evaluate collection expression
        JITValue collVal = compileExpr(ast, node.left);
        
        int32_t collSlot = allocateStackSlot();
        int32_t collTypeSlot = allocateStackSlot();
        int32_t idxSlot = allocateStackSlot();
        int32_t limitSlot = allocateStackSlot();
        int32_t iterSlot = allocateStackSlot();
        
        // Save collVal to [rbp + collSlot] and [rbp + collTypeSlot]
        bool collValHigh = static_cast<uint8_t>(collVal.valueReg) >= 8;
        buf.emit8(0x48 | (collValHigh ? 0x04 : 0));
        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(collVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        bool collTypeHigh = static_cast<uint8_t>(collVal.typeReg) >= 8;
        buf.emit8(0x48 | (collTypeHigh ? 0x04 : 0));
        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(collVal.typeReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        
        freeReg(collVal.valueReg);
        freeReg(collVal.typeReg);
        
        // Check if coll is MAP (type tag == 6). If so, convert to keys array via jit_map_keys
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        buf.emit8(6);
        buf.emit8(0x75); // jne not_map
        size_t notMapPatch = buf.getOffset();
        buf.emit8(0);
        
        // Save scratch
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // call jit_map_keys
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_map_keys));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // mov [rbp + collSlot], rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // mov qword ptr [rbp + collTypeSlot], 5
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        buf.emit32(5);
        
        size_t notMapTarget = buf.getOffset();
        buf.patch8(notMapPatch, static_cast<uint8_t>(notMapTarget - (notMapPatch + 1)));
        
        // Query length: jit_len([rbp + collSlot], [rbp + collTypeSlot])
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // mov rsi, [rbp + collTypeSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(collTypeSlot));
        
        // call jit_len
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_len));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // mov [rbp + limitSlot], rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(limitSlot));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // Initialize idx = 0: mov qword ptr [rbp + idxSlot], 0
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        buf.emit32(0);
        
        // Setup iteration variable
        VarLocation iterLoc;
        iterLoc.stackOffset = iterSlot;
        iterLoc.isRegister = false;
        
        auto savedIter = variables.find(iterName);
        bool hadIter = (savedIter != variables.end());
        VarLocation oldIterLoc = hadIter ? savedIter->second : iterLoc;
        variables[iterName] = iterLoc;
        
        // Loop start alignment
        while (buf.getOffset() % 16 != 0) {
            buf.emit8(0x90);
        }
        size_t loopStart = buf.getOffset();
        
        // Loop condition: cmp idx, limit; jge loopEnd
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85); // mov rax, [rbp + idxSlot]
        buf.emit32(static_cast<uint32_t>(idxSlot));
        buf.emit8(0x48); buf.emit8(0x3B); buf.emit8(0x85); // cmp rax, [rbp + limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D); // jge rel32
        size_t jgePatch = buf.getOffset();
        buf.emit32(0);
        
        // Fetch element: jit_array_get([rbp + collSlot], [rbp + idxSlot])
        buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
        buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
        buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
        
        // 16-byte stack align
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        
