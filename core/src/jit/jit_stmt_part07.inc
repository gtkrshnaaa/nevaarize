                    buf.emit32(static_cast<uint32_t>(genericBack));
                    size_t genericCounterDone = buf.getOffset();
                    buf.patch32(packedCounterDoneJump, static_cast<uint32_t>(genericCounterDone - (packedCounterDoneJump + 4)));
                }
                emitMovRegReg(lReg, X64Reg::RSI);
                buf.emit8(0xE9);
                int32_t counterOut = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(counterOut));
                size_t strideFallbackCounter = buf.getOffset();
                for (size_t patch : failJumps) {
                    buf.patch32(patch, static_cast<uint32_t>(strideFallbackCounter - (patch + 4)));
                }
                emitSyncPinnedVars();
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            } else {
            emitMovImm64(buf, X64Reg::R9, static_cast<uint64_t>(fastStrideFillValue));
            // Pointer and byte-stride setup for an unrolled packed store loop.
            emitMovRegReg(X64Reg::R10, X64Reg::RSI);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(2); // shl r10,2
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
            emitMovRegReg(X64Reg::R8, X64Reg::RCX);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE0); buf.emit8(2); // shl r8,2
            auto emitPackStore32 = [&](X64Reg basePtr, X64Reg src) {
                bool sh = static_cast<uint8_t>(src) >= 8;
                bool bh = static_cast<uint8_t>(basePtr) >= 8;
                if (sh || bh) buf.emit8(0x40 | (sh ? 0x04 : 0) | (bh ? 0x01 : 0));
                buf.emit8(0x89);
                buf.emit8(0x40 | ((static_cast<uint8_t>(src) & 0x7) << 3) |
                           (static_cast<uint8_t>(basePtr) & 0x7));
                buf.emit8(0);
            };
            size_t packedQuadStart = buf.getOffset();
            emitMovRegReg(X64Reg::RAX, X64Reg::RCX);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RAX);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RSI);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8D);
            size_t packedQuadExitPatch = buf.getOffset(); buf.emit32(0);
            for (int u = 0; u < 4; ++u) {
                emitPackStore32(X64Reg::R10, X64Reg::R9);
                if (u != 3) emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::R8);
            }
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::R8);
            emitMovRegReg(X64Reg::RAX, X64Reg::RCX);
            buf.emit8(0x48); buf.emit8(0xC1); buf.emit8(0xE0); buf.emit8(2); // shl rax,2
            emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RAX);
            buf.emit8(0xE9);
            int32_t packedQuadBack = static_cast<int32_t>(packedQuadStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(packedQuadBack));
            size_t packedQuadExit = buf.getOffset();
            buf.patch32(packedQuadExitPatch, static_cast<uint32_t>(packedQuadExit - (packedQuadExitPatch + 4)));
            emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8D);
            size_t packedSkipPatch = buf.getOffset(); buf.emit32(0);
            size_t packedLoopStart = buf.getOffset();
            emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::R9);
            emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
            emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8C);
            int32_t packedBack = static_cast<int32_t>(packedLoopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(packedBack));
            size_t packedDone = buf.getOffset();
            buf.patch32(packedSkipPatch, static_cast<uint32_t>(packedDone - (packedSkipPatch + 4)));
            if (!trustedPackedStride) {
                buf.emit8(0xE9);
                size_t packedJumpDone = buf.getOffset(); buf.emit32(0);
                size_t notPackedStart = buf.getOffset();
                buf.patch32(notPackedJump, static_cast<uint32_t>(notPackedStart - (notPackedJump + 4)));
                emitTestReg64Raw(buf, X64Reg::RAX);
                strideJcc(0x85);
                emitMovImm64(buf, X64Reg::R9, static_cast<uint64_t>(fastStrideFillValue));
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8D);
                size_t genericSkipPatch = buf.getOffset(); buf.emit32(0);
                size_t genericLoopStart = buf.getOffset();
                emitStoreIndexed64Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::R9);
                emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8C);
                int32_t genericBack = static_cast<int32_t>(genericLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(genericBack));
                size_t genericDone = buf.getOffset();
                buf.patch32(genericSkipPatch, static_cast<uint32_t>(genericDone - (genericSkipPatch + 4)));
                size_t strideDone = buf.getOffset();
                buf.patch32(packedJumpDone, static_cast<uint32_t>(strideDone - (packedJumpDone + 4)));
            }
            emitMovRegReg(lReg, X64Reg::RSI);
            buf.emit8(0xE9);
            int32_t strideBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(strideBack));
            size_t strideFallback = buf.getOffset();
            for (size_t patch : failJumps) {
                buf.patch32(patch, static_cast<uint32_t>(strideFallback - (patch + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
            }
        } else if (fastStringHashLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation strLoc = variables[fastStringHashStrName];
            VarLocation accLoc = variables[fastStringHashAccName];
            std::vector<size_t> failJumps;
            auto hashJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (strLoc.isRegister) emitMovRegReg(X64Reg::RDI, strLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, strLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            hashJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, strLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 4);
            hashJcc(0x85);
            emitLoadDisp32Raw(buf, X64Reg::RDX, X64Reg::RDI, -8);
            emitTestReg64Raw(buf, X64Reg::RDX);
            hashJcc(0x88);
            emitCmpRegReg64Raw(buf, rReg, X64Reg::RDX);
            hashJcc(0x8F);
            emitTestReg64Raw(buf, lReg);
            hashJcc(0x88);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, accLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 0);
            hashJcc(0x85);
            if (accLoc.isRegister) emitMovRegReg(X64Reg::RCX, accLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, accLoc.stackOffset);
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            emitMovImm64(buf, X64Reg::R8, static_cast<uint64_t>(fastStringHashBase));
            emitMovImm64(buf, X64Reg::R9, static_cast<uint64_t>(fastStringHashMod));
            buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_poly_hash));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
            if (accLoc.isRegister) emitMovRegReg(accLoc.reg, X64Reg::RAX);
            else emitStoreDisp32(buf, X64Reg::RBP, accLoc.stackOffset, X64Reg::RAX);
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(back));
            size_t fallback = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallback - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStringSumLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation strLoc = variables[fastStringSumArgName];
            VarLocation accLoc = variables[fastStringSumAccName];
            std::vector<size_t> failJumps;
            auto strJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (strLoc.isRegister) emitMovRegReg(X64Reg::RDI, strLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, strLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            strJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, strLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RCX, 4);
            strJcc(0x85);
            emitLoadDisp32Raw(buf, X64Reg::RDX, X64Reg::RDI, -8);
            emitCmpRegReg64Raw(buf, rReg, X64Reg::RDX);
            strJcc(0x8F);
            emitTestReg64Raw(buf, lReg);
            strJcc(0x88);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(accLoc.stackOffset + 8));
            buf.emit8(0);
            strJcc(0x85);
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_byte_sum));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
            if (accLoc.isRegister) {
                emitAddRegReg64Raw(buf, accLoc.reg, X64Reg::RAX);
            } else {
                emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, accLoc.stackOffset);
                emitAddRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                emitStoreDisp32(buf, X64Reg::RBP, accLoc.stackOffset, X64Reg::RCX);
            }
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(back));
            size_t fallback = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallback - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastArraySumLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation arrLoc = variables[fastArraySumArrName];
            VarLocation accLoc = variables[fastArraySumAccName];
            std::vector<size_t> failJumps;
            auto sumJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (arrLoc.isRegister) emitMovRegReg(X64Reg::RDI, arrLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, arrLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            sumJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, arrLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RCX, 5);
            sumJcc(0x85);
            emitLoadDisp32Raw(buf, X64Reg::RDX, X64Reg::RDI, -8);
            emitTestReg64Raw(buf, X64Reg::RDX);
            sumJcc(0x88);
            emitCmpRegReg64Raw(buf, rReg, X64Reg::RDX); // rReg - size; jg fail
            sumJcc(0x8F);
            emitTestReg64Raw(buf, lReg);
            sumJcc(0x88);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(accLoc.stackOffset + 8));
            buf.emit8(0);
            sumJcc(0x85);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t packedOk = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::RAX);
            sumJcc(0x85);
            size_t elemOk = buf.getOffset();
            buf.patch32(packedOk, static_cast<uint32_t>(elemOk - (packedOk + 4)));
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_sum_range));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
            if (accLoc.isRegister) {
                emitAddRegReg64Raw(buf, accLoc.reg, X64Reg::RAX);
            } else {
                emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, accLoc.stackOffset);
                emitAddRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                emitStoreDisp32(buf, X64Reg::RBP, accLoc.stackOffset, X64Reg::RCX);
            }
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(back));
            size_t fallback = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallback - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastArrayPushLiteral) {
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            std::vector<size_t> failJumps;
            auto litJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(X64Reg::RAX, rReg);
            emitSubRegRegRaw(buf, X64Reg::RAX, lReg);
            emitTestReg64Raw(buf, X64Reg::RAX);
            buf.emit8(0x0F); buf.emit8(0x8E);
            size_t emptyJumpPatch = buf.getOffset(); buf.emit32(0); // jle -> jump to loop start exit
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            litJcc(0x85);
            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            emitTestReg64Raw(buf, X64Reg::RDI);
            litJcc(0x84);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);
            emitTestReg64Raw(buf, X64Reg::RCX);
            litJcc(0x88);
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16);
            emitMovRegReg(X64Reg::R9, X64Reg::RCX);
            emitAddRegReg64Raw(buf, X64Reg::R9, X64Reg::RAX);
            emitCmpRegReg64Raw(buf, X64Reg::R9, X64Reg::RDX);
            litJcc(0x8F);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t litPackedPathPatch = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::RAX);
            litJcc(0x85);
            // Generic int64 array fill via rep stosq
            emitMovRegReg(X64Reg::R8, X64Reg::R9);
            emitSubRegRegRaw(buf, X64Reg::R8, X64Reg::RCX);
            emitMovRegReg(X64Reg::R10, X64Reg::RCX);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(3); // shl r10,3
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
            emitMovRegReg(X64Reg::R11, X64Reg::RDI);
            emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(fastArrayPushLiteralValue));
            emitMovRegReg(X64Reg::RCX, X64Reg::R8);
            emitMovRegReg(X64Reg::RDI, X64Reg::R10);
            buf.emit8(0xFC); // cld
            buf.emit8(0xF3); buf.emit8(0x48); buf.emit8(0xAB); // rep stosq
            emitMovRegReg(X64Reg::RDI, X64Reg::R11);
            emitStoreDisp32Raw(buf, X64Reg::RDI, -8, X64Reg::R9);
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t litBackGeneric = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(litBackGeneric));
            size_t litPackedPath = buf.getOffset();
            buf.patch32(litPackedPathPatch, static_cast<uint32_t>(litPackedPath - (litPackedPathPatch + 4)));
            emitMovRegReg(X64Reg::R8, X64Reg::R9);
            emitSubRegRegRaw(buf, X64Reg::R8, X64Reg::RCX);
            emitMovRegReg(X64Reg::R10, X64Reg::RCX);
            buf.emit8(0x49); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(2); // shl r10,2
            emitAddRegReg64Raw(buf, X64Reg::R10, X64Reg::RDI);
            emitMovRegReg(X64Reg::R11, X64Reg::RDI);
            buf.emit8(0xB8); // mov eax, imm32
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(fastArrayPushLiteralValue)));
            emitMovRegReg(X64Reg::RCX, X64Reg::R8);
            emitMovRegReg(X64Reg::RDI, X64Reg::R10);
            buf.emit8(0xFC); // cld
            buf.emit8(0xF3); buf.emit8(0xAB); // rep stosd
            emitMovRegReg(X64Reg::RDI, X64Reg::R11);
            emitStoreDisp32Raw(buf, X64Reg::RDI, -8, X64Reg::R9);
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t litBackLoop = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(litBackLoop));
            size_t litSuccessTarget = buf.getOffset();
            buf.patch32(emptyJumpPatch, static_cast<uint32_t>(litSuccessTarget - (emptyJumpPatch + 4)));
            buf.emit8(0xE9);
            int32_t emptyBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(emptyBack));
            size_t litFallback = buf.getOffset();
            for (size_t pt : failJumps) buf.patch32(pt, static_cast<uint32_t>(litFallback - (pt + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastArrayPushExprLoop) {
            constexpr int PUSH_EXPR_BLOCK = 8;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            X64Reg diffReg = allocateReg();
            emitMovRegReg(diffReg, rReg);
            emitSubRegRegRaw(buf, diffReg, lReg);
            emitCmpRegImm32Raw(buf, diffReg, PUSH_EXPR_BLOCK);
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset(); buf.emit32(0);
            freeReg(diffReg);

            const X64Reg baseReg = X64Reg::RDI;
            const X64Reg idxReg = X64Reg::RSI;
            const X64Reg tempReg = X64Reg::R11;
            regInUse[static_cast<int>(baseReg)] = true;
            regInUse[static_cast<int>(idxReg)] = true;
            regInUse[static_cast<int>(tempReg)] = true;
            regPinned[static_cast<int>(baseReg)] = true;
            regPinned[static_cast<int>(idxReg)] = true;
            regPinned[static_cast<int>(tempReg)] = true;
            std::vector<size_t> midSlowJumps;
            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(baseReg, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, baseReg, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            buf.emit8(0x0F); buf.emit8(0x85);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitTestReg64Raw(buf, baseReg);
            buf.emit8(0x0F); buf.emit8(0x84);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32Raw(buf, idxReg, baseReg, -8);
            emitTestReg64Raw(buf, idxReg);
            buf.emit8(0x0F); buf.emit8(0x88);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32Raw(buf, tempReg, baseReg, -16);
            emitAddRegImm32Raw(buf, idxReg, PUSH_EXPR_BLOCK);
            emitCmpRegReg64Raw(buf, idxReg, tempReg);
            buf.emit8(0x0F); buf.emit8(0x8F);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitAddRegImm32Raw(buf, idxReg, -PUSH_EXPR_BLOCK);
            emitLoadDisp8_32Raw(buf, tempReg, baseReg, -20);
            emitCmpRegImm32Raw(buf, tempReg, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            buf.emit8(0x0F); buf.emit8(0x85);
            midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);

            for (int u = 0; u < PUSH_EXPR_BLOCK; ++u) {
                JITValue val = compileExpr(ast, fastArrayPushArg);
                if (!fastArrayPushFitsI32) {
                    emitMovsxdReg32Raw(buf, tempReg, val.valueReg);
                    emitCmpRegReg64Raw(buf, tempReg, val.valueReg);
                    buf.emit8(0x0F); buf.emit8(0x85);
                    midSlowJumps.push_back(buf.getOffset()); buf.emit32(0);
                }
                emitStoreIndexed32Raw(buf, baseReg, idxReg, val.valueReg);
                emitAddRegImm32Raw(buf, idxReg, 1);
                emitAddRegImm32Raw(buf, lReg, 1);
                freeReg(val.valueReg);
                if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
            }
            emitStoreDisp32Raw(buf, baseReg, -8, idxReg);
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

            size_t scalarStartPos = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStartPos - (scalarJumpPatch + 4)));
            for (size_t p : midSlowJumps) {
                buf.patch32(p, static_cast<uint32_t>(scalarStartPos - (p + 4)));
            }
            // Remaining (< PUSH_EXPR_BLOCK) iterations execute in an inline machine loop
            // instead of falling back to runtime push calls.
            std::vector<size_t> eValBails;
            std::vector<size_t> eFitBails;
            auto evJcc = [&](std::vector<size_t>& list, uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                list.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(baseReg, rReg);
            emitSubRegRegRaw(buf, baseReg, lReg);
            buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0); // test rax,rax
            evJcc(eValBails, 0x8E); // jle bail
            emitMovRegReg(X64Reg::RDX, baseReg); // remaining
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            evJcc(eValBails, 0x85);
            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(baseReg, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, baseReg, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            emitTestReg64Raw(buf, baseReg);
            evJcc(eValBails, 0x84);
            emitLoadDisp32(buf, idxReg, baseReg, -8);
            emitTestReg64Raw(buf, idxReg);
            evJcc(eValBails, 0x88);
            emitLoadDisp32(buf, tempReg, baseReg, -16);
            emitMovRegReg(X64Reg::RAX, idxReg);
            emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, tempReg);
            evJcc(eValBails, 0x8F); // jg bail
            emitLoadDisp8_32Raw(buf, tempReg, baseReg, -20);
            emitCmpRegImm32Raw(buf, tempReg, static_cast<int32_t>(JIT_ARRAY_PACKED_INT));
            evJcc(eValBails, 0x85);
            size_t eTailLoop = buf.getOffset();
            JITValue val = compileExpr(ast, fastArrayPushArg);
            if (!fastArrayPushFitsI32) {
                emitMovsxdReg32Raw(buf, tempReg, val.valueReg);
                emitCmpRegReg64Raw(buf, tempReg, val.valueReg);
                evJcc(eFitBails, 0x85);
            }
            emitStoreIndexed32Raw(buf, baseReg, idxReg, val.valueReg);
            emitAddRegImm32Raw(buf, idxReg, 1);
            emitAddRegImm32Raw(buf, lReg, 1);
            freeReg(val.valueReg);
            if (val.typeReg != X64Reg::RSP) freeReg(val.typeReg);
            emitCmpRegReg64Raw(buf, lReg, rReg);
            buf.emit8(0x0F); buf.emit8(0x8C);
            int32_t eBack = static_cast<int32_t>(eTailLoop - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(eBack));
            emitStoreDisp32Raw(buf, baseReg, -8, idxReg);
            buf.emit8(0xE9);
            size_t eTailSuccess = buf.getOffset(); buf.emit32(0);
            size_t eFitBailLabel = buf.getOffset();
            for (size_t pt : eFitBails) buf.patch32(pt, static_cast<uint32_t>(eFitBailLabel - (pt + 4)));
            emitStoreDisp32Raw(buf, baseReg, -8, idxReg);
            buf.emit8(0xE9);
            size_t eFitToFallback = buf.getOffset(); buf.emit32(0);
            size_t eFallbackLabel = buf.getOffset();
            for (size_t pt : eValBails) buf.patch32(pt, static_cast<uint32_t>(eFallbackLabel - (pt + 4)));
            buf.patch32(eFitToFallback, static_cast<uint32_t>(eFallbackLabel - (eFitToFallback + 4)));
            regPinned[static_cast<int>(baseReg)] = false;
            regPinned[static_cast<int>(idxReg)] = false;
            regPinned[static_cast<int>(tempReg)] = false;
            regInUse[static_cast<int>(baseReg)] = false;
            regInUse[static_cast<int>(idxReg)] = false;
            regInUse[static_cast<int>(tempReg)] = false;
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
            size_t eBranchEnd = buf.getOffset();
            buf.patch32(eTailSuccess, static_cast<uint32_t>(eBranchEnd - (eTailSuccess + 4)));
        } else if (fastArrayPushLoop) {
            // Specialized block loop for the canonical counted int-array push pattern:
            // while (k < limit) { arr.push(k); k = k + 1 }
            // Runs ARRAY_PUSH_BLOCK pushes per capacity/type check and updates size once.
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
            buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset();
            buf.emit32(0);
            freeReg(diffReg);


            if (fastPushRecvLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
            }
            // Receiver dynamic type must be ARRAY (5).
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
            buf.emit8(5);
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t typeSlowPatch = buf.getOffset(); buf.emit32(0);

            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x4F); buf.emit8(0xF8); // mov rcx, [rdi-8] size
            buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
            buf.emit8(0x0F); buf.emit8(0x88); // js slow (forwarded alias)
            size_t sizeSlowPatch = buf.getOffset(); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x57); buf.emit8(0xF0); // mov rdx, [rdi-16] capacity
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0x41); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK)); // lea rax,[rcx+64]
            buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD0); // cmp rax, rdx
            buf.emit8(0x0F); buf.emit8(0x8F); // jg slow
            size_t capSlowPatch = buf.getOffset(); buf.emit32(0);

            buf.emit8(0x81); buf.emit8(0x7F); buf.emit8(0xEC);
            buf.emit32(static_cast<uint32_t>(JIT_ARRAY_PACKED_INT)); // cmpl $254, [rdi-20] elemType
            buf.emit8(0x0F); buf.emit8(0x85);
            size_t elemSlowPatch = buf.getOffset(); buf.emit32(0);

            std::vector<size_t> rangeSlowPatches;
            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC0); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK - 1)); // rax = last
            buf.emit8(0x48); buf.emit8(0x3D); buf.emit32(0x7FFFFFFFu); // cmp rax, INT32_MAX
            buf.emit8(0x0F); buf.emit8(0x8F);
            rangeSlowPatches.push_back(buf.getOffset()); buf.emit32(0);
            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x48); buf.emit8(0x3D); buf.emit32(0x80000000u); // cmp rax, -2147483648
            buf.emit8(0x0F); buf.emit8(0x8C);
            rangeSlowPatches.push_back(buf.getOffset()); buf.emit32(0);

            // r9 = data + size*4
            buf.emit8(0x4C); buf.emit8(0x8D); buf.emit8(0x0C); buf.emit8(0x8F);
            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x4C); buf.emit8(0x8D); buf.emit8(0x40); buf.emit8(0x01); // lea r8, [rax+1]
            buf.emit8(0x4C); buf.emit8(0x8D); buf.emit8(0x50); buf.emit8(0x02); // lea r10, [rax+2]
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0x48); buf.emit8(0x03); // lea rcx, [rax+3]
            auto emitStoreR9 = [&](int off, X64Reg src) {
                uint8_t code = static_cast<uint8_t>(src) & 0x7;
                bool hi = static_cast<uint8_t>(src) >= 8;
                buf.emit8(0x41 | (hi ? 0x04 : 0));
                buf.emit8(0x89);
                if (off == 0) {
                    buf.emit8((code << 3) | 0x01);
                } else {
                    buf.emit8(0x40 | (code << 3) | 0x01);
                    buf.emit8(static_cast<uint8_t>(off));
                }
            };
            constexpr int GROUPS = ARRAY_PUSH_BLOCK / 4;
            for (int g = 0; g < GROUPS; ++g) {
                emitStoreR9(0, X64Reg::RAX);
                emitStoreR9(4, X64Reg::R8);
                emitStoreR9(8, X64Reg::R10);
                emitStoreR9(12, X64Reg::RCX);
                if (g + 1 < GROUPS) {
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC0); buf.emit8(0x04); // add rax, 4
                    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC0); buf.emit8(0x04); // add r8, 4
                    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC2); buf.emit8(0x04); // add r10, 4
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC1); buf.emit8(0x04); // add rcx, 4
                    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC1); buf.emit8(0x10); // add r9, 16
                }
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0x47); buf.emit8(0xF8); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK)); // add qword [rdi-8], 64
            bool cHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (cHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7)); buf.emit8(static_cast<uint8_t>(ARRAY_PUSH_BLOCK)); // add counter, 64
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

