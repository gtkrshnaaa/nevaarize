        // mov rdi, [rbp + collSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(collSlot));
        
        // mov rsi, [rbp + idxSlot]
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        
        // call jit_array_get
        buf.emit8(0x48); buf.emit8(0xB8);
        buf.emit64(reinterpret_cast<uint64_t>(jit_array_get));
        buf.emit8(0xFF); buf.emit8(0xD0);
        
        // Restore stack
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        
        // Store element value to [rbp + iterSlot]
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(iterSlot));
        
        // Store element type to [rbp + iterSlot + 8]
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(iterSlot + 8));
        
        // Restore scratch
        buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
        buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
        buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
        
        // Collection iterator elements can have arbitrary runtime types
        knownIntVars.erase(iterName);
        knownNonNegVars.erase(iterName);
        knownPositiveVars.erase(iterName);
        knownFloatVars.erase(iterName);
        knownStringVars.erase(iterName);

        LoopContext collLoopCtx;
        collLoopCtx.finallyDepth = activeFinallyBlocks.size();
        collLoopCtx.tryDepth = tryFrameDepth;
        loopStack.push_back(std::move(collLoopCtx));

        // Compile loop body
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }

        LoopContext finishedCollCtx = std::move(loopStack.back());
        loopStack.pop_back();

        size_t continueTarget = buf.getOffset();
        for (size_t patchOffset : finishedCollCtx.continuePatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(continueTarget - (patchOffset + 4))));
        }
        
        // Increment idx: inc qword ptr [rbp + idxSlot]
        buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(idxSlot));
        
        // jmp loopStart
        buf.emit8(0xE9);
        int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
        buf.emit32(static_cast<uint32_t>(jumpBack));
        
        // Patch loop exit
        size_t loopEnd = buf.getOffset();
        buf.patch32(jgePatch, static_cast<int32_t>(loopEnd - (jgePatch + 4)));
        for (size_t patchOffset : finishedCollCtx.breakPatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(loopEnd - (patchOffset + 4))));
        }
        
        // Cleanup iterator variable and restore loop-invariant static types
        intersectSet(knownIntVars, loopEntryInt);
        intersectSet(knownFloatVars, loopEntryFloat);
        intersectSet(knownStringVars, loopEntryStr);
        if (hadIter) {
            variables[iterName] = oldIterLoc;
        } else {
            variables.erase(iterName);
            knownIntVars.erase(iterName);
            knownNonNegVars.erase(iterName);
            knownPositiveVars.erase(iterName);
        knownPositiveVars.erase(iterName);
            knownFloatVars.erase(iterName);
            knownStringVars.erase(iterName);
        }
        
        return;
    }

    CodeBuffer& buf = codegen.getCode();

    // --- Phase 1: Iterator and Limit Setup ---

    // Allocate stack slot for iterator (needed for type tag and post-loop restore)
    VarLocation iterLoc;
    iterLoc.stackOffset = allocateStackSlot();
    iterLoc.isRegister = false;

    // Compile start value and spill to iterLoc before evaluating end value
    // so arbitrary function calls inside endVal never clobber startVal
    JITValue startVal = compileExpr(ast, iterable.children[0]);
    {
        bool regHigh = static_cast<uint8_t>(startVal.valueReg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(startVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    }
    freeReg(startVal.valueReg);
    freeReg(startVal.typeReg);

    JITValue endVal = compileExpr(ast, iterable.children[1]);

    // Store iterator type tag (INT = 0)
    // mov qword [rbp + offset + 8], 0
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset + 8));
    buf.emit32(0);

    // --- Call Detection and Variable Frequency Analysis ---
    std::unordered_map<std::string, int> varFreq;
    bool loopHasCalls = false;
    bool loopHasNestedLoops = false;
    std::function<void(NodeIndex)> scanAST = [&](NodeIndex currIdx) {
        if (currIdx == INVALID_NODE) return;
        const ASTNode& currNode = ast.get(currIdx);
        if (currNode.type == NodeType::CALL ||
            currNode.type == NodeType::INDEX_ACCESS ||
            currNode.type == NodeType::INDEX_ASSIGN ||
            currNode.type == NodeType::MEMBER_ACCESS ||
            currNode.type == NodeType::ARRAY_LITERAL ||
            currNode.type == NodeType::MAP_LITERAL ||
            currNode.type == NodeType::STRUCT_INIT ||
            currNode.type == NodeType::THROW_STMT ||
            currNode.type == NodeType::TRY_STMT ||
            currNode.type == NodeType::RETURN_STMT ||
            currNode.type == NodeType::AWAIT_EXPR ||
            (currNode.type == NodeType::BINARY_OP &&
             (currNode.binaryOp == BinaryOp::DIV || currNode.binaryOp == BinaryOp::MOD))) {
            loopHasCalls = true;
        }
        if (currNode.type == NodeType::WHILE_STMT || currNode.type == NodeType::FOR_STMT ||
            currNode.type == NodeType::BREAK_STMT || currNode.type == NodeType::CONTINUE_STMT) {
            loopHasNestedLoops = true;
        }
        if (currNode.type == NodeType::IDENTIFIER || currNode.type == NodeType::VAR_ASSIGN) {
            varFreq[currNode.name]++;
        }
        scanAST(currNode.left);
        scanAST(currNode.right);
        scanAST(currNode.extra);
        for (NodeIndex child : currNode.children) { scanAST(child); }
    };
    scanAST(node.right);
    varFreq.erase(iterName);
    if (disableOptimizations) {
        loopHasCalls = true;
    }

    // --- Phase 2: Pin Iterator to R12, Limit to R13 (only if no function calls) ---
    bool iterPinned  = false;
    bool limitPinned = false;
    VarLocation oldIterLoc = iterLoc;

    if (!loopHasCalls && !regInUse[static_cast<int>(X64Reg::R12)]) {
        // mov r12, [rbp + iterLoc.stackOffset]
        buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0xA5);
        buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));

        iterLoc.isRegister = true;
        iterLoc.reg = X64Reg::R12;
        regInUse[static_cast<int>(X64Reg::R12)] = true;
        regPinned[static_cast<int>(X64Reg::R12)] = true;
        iterPinned = true;
    }
    variables[iterName] = iterLoc;
    knownIntVars.insert(iterName);
    knownNonNegVars.erase(iterName);
    knownFloatVars.erase(iterName);
    knownStringVars.erase(iterName);

    int32_t limitSlot = 0;
    if (!loopHasCalls && !regInUse[static_cast<int>(X64Reg::R13)]) {
        bool srcHigh = static_cast<uint8_t>(endVal.valueReg) >= 8;
        buf.emit8(0x49 | (srcHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC5 | ((static_cast<uint8_t>(endVal.valueReg) & 0x7) << 3));

        regInUse[static_cast<int>(X64Reg::R13)] = true;
        regPinned[static_cast<int>(X64Reg::R13)] = true;
        limitPinned = true;
    } else {
        limitSlot = allocateStackSlot();
        bool regHigh = static_cast<uint8_t>(endVal.valueReg) >= 8;
        buf.emit8(0x48 | (regHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0x85 | ((static_cast<uint8_t>(endVal.valueReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(limitSlot));
    }
    freeReg(endVal.valueReg);
    freeReg(endVal.typeReg);

    // --- Phase 3: Dynamic Frequency-Based Variable Pinning ---
    std::vector<std::pair<std::string, int>> sortedVars(varFreq.begin(), varFreq.end());
    std::sort(sortedVars.begin(), sortedVars.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });

    X64Reg pinRegs[] = {X64Reg::R14, X64Reg::R15, X64Reg::RBX};
    struct PinnedVar { std::string name; VarLocation oldLoc; X64Reg reg; };
    std::vector<PinnedVar> dynamicPins;

    if (!loopHasCalls) {
        size_t regIdx = 0;
        for (const auto& pair : sortedVars) {
            if (regIdx >= 3) break;
            const std::string& varName = pair.first;
            if (variables.count(varName) && !variables[varName].isRegister &&
                !variables[varName].isXMMRegister &&
                !regInUse[static_cast<int>(pinRegs[regIdx])] &&
                knownIntVars.count(varName) > 0) {

                X64Reg targetReg = pinRegs[regIdx];
                PinnedVar pv = {varName, variables[varName], targetReg};
                dynamicPins.push_back(pv);

                VarLocation newLoc = pv.oldLoc;
                newLoc.isRegister = true;
                newLoc.reg = targetReg;
                variables[varName] = newLoc;
                regInUse[static_cast<int>(targetReg)] = true;
                regPinned[static_cast<int>(targetReg)] = true;

                bool regHigh = static_cast<uint8_t>(targetReg) >= 8;
                buf.emit8(0x48 | (regHigh ? 0x04 : 0));
                buf.emit8(0x8B);
                buf.emit8(0x85 | ((static_cast<uint8_t>(targetReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(pv.oldLoc.stackOffset));

                regIdx++;
            }
        }
    }

    // --- Phase 4: XMM Float Variable Pinning ---

    struct XMMPin { std::string name; VarLocation oldLoc; X64Reg xmmReg; };
    std::vector<XMMPin> xmmPins;

    if (!loopHasCalls) {
        for (const auto& pair : sortedVars) {
            const std::string& varName = pair.first;
            if (knownFloatVars.count(varName) && variables.count(varName) &&
                !variables[varName].isXMMRegister) {
                X64Reg xmmReg = X64Reg::XMM0;
                if (!allocateXMMReg(xmmReg)) break;

                XMMPin xpv = {varName, variables[varName], xmmReg};
                xmmPins.push_back(xpv);

                VarLocation newLoc = xpv.oldLoc;
                newLoc.isXMMRegister = true;
                newLoc.reg = xmmReg;
                variables[varName] = newLoc;

                uint8_t xmmIdx = static_cast<uint8_t>(xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
                int32_t offset = xpv.oldLoc.stackOffset;

                // movsd xmmN, [rbp + offset]
                buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                buf.emit8(0x85 | (xmmIdx << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            }
        }
    }

    // --- Phase 5: Float Constant Hoisting ---
    auto prevHoistedConstants = hoistedFloatConstants;
    hoistedFloatConstants.clear();
    if (!loopHasCalls) {
        std::function<void(NodeIndex)> scanConstants = [&](NodeIndex cIdx) {
            if (cIdx == INVALID_NODE) return;
            const ASTNode& scanNode = ast.get(cIdx);
            if (scanNode.type == NodeType::VAR_ASSIGN) {
                if (scanNode.left != INVALID_NODE) {
                    const ASTNode& expr = ast.get(scanNode.left);
                    if (expr.type == NodeType::BINARY_OP &&
                        (expr.binaryOp == BinaryOp::ADD || expr.binaryOp == BinaryOp::SUB ||
                         expr.binaryOp == BinaryOp::MUL || expr.binaryOp == BinaryOp::DIV)) {
                        const ASTNode& lOp = ast.get(expr.left);
                        const ASTNode& rOp = ast.get(expr.right);
                        if (lOp.type == NodeType::IDENTIFIER && lOp.name == scanNode.name &&
                            rOp.type == NodeType::LITERAL_FLOAT) {
                            double constVal = std::get<double>(rOp.literal.data);
                            uint64_t bits;
                            std::memcpy(&bits, &constVal, sizeof(bits));
                            std::string key = nevaarize::formatDecimal(bits);

                            if (hoistedFloatConstants.find(key) == hoistedFloatConstants.end()) {
                                X64Reg constXMM = X64Reg::XMM0;
                                if (allocateXMMReg(constXMM)) {
                                    hoistedFloatConstants[key] = constXMM;
                                    uint8_t xmmIdx = static_cast<uint8_t>(constXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                                    buf.emit8(0x48); buf.emit8(0xB8);
                                    buf.emit64(bits);
                                    buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                                    buf.emit8(0xC0 | (xmmIdx << 3));
                                }
                            }
                        }
                    }
                }
            }
            for (NodeIndex child : scanNode.children) { scanConstants(child); }
            scanConstants(scanNode.left);
            scanConstants(scanNode.right);
        };
        scanConstants(node.right);
    }

    // --- Phase 6: Loop Header (16-byte aligned) ---

    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90);
    }

    size_t loopStart = buf.getOffset();
    size_t jgePatch = 0;

    if (iterPinned && limitPinned) {
        // Inline: cmp r12, r13; jge loop_end
        buf.emit8(0x4D); buf.emit8(0x39); buf.emit8(0xEC); // cmp r12, r13
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else if (!iterPinned && limitPinned) {
        buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xAD); // cmp [rbp+off], r13
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else if (iterPinned && !limitPinned) {
        buf.emit8(0x4C); buf.emit8(0x3B); buf.emit8(0xA5); // cmp r12, [rbp+limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    } else {
        // Both in memory
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85); // mov rax, [rbp+oldIterLoc.stackOffset]
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        buf.emit8(0x48); buf.emit8(0x3B); buf.emit8(0x85); // cmp rax, [rbp+limitSlot]
        buf.emit32(static_cast<uint32_t>(limitSlot));
        buf.emit8(0x0F); buf.emit8(0x8D);
        jgePatch = buf.getOffset();
        buf.emit32(0);
    }

    // --- Phase 7: Loop Body (with optional 4x unrolling) ---

    constexpr int UNROLL_FACTOR = 4;

    struct ShadowAccum { std::string varName; X64Reg primaryXMM; X64Reg shadowXMM; };
    std::vector<ShadowAccum> shadowAccums;
    std::vector<size_t> unrollExitPatches;

    LoopContext rangeLoopCtx;
    rangeLoopCtx.finallyDepth = activeFinallyBlocks.size();
    rangeLoopCtx.tryDepth = tryFrameDepth;
    loopStack.push_back(std::move(rangeLoopCtx));

    if (iterPinned && limitPinned && !loopHasNestedLoops && allowFloatReassociation) {
        // Allocate shadow accumulators ONLY for pure additive XMM-pinned float variables
        for (const auto& xpv : xmmPins) {
            if (!isPureAdditiveFloatAccum(ast, node.right, xpv.name)) continue;
            X64Reg shadowXMM = X64Reg::XMM0;
            if (!allocateXMMReg(shadowXMM)) break;
            shadowAccums.push_back({xpv.name, xpv.xmmReg, shadowXMM});
            uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            // xorpd shadow, shadow (initialize to 0.0)
            buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x57);
            buf.emit8(0xC0 | (sIdx << 3) | sIdx);
        }

        // 4x unrolled loop body
        for (int u = 0; u < UNROLL_FACTOR; ++u) {
            // Alternate between primary and shadow XMM for float dependency breaking
            if (u % 2 == 1) {
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.shadowXMM;
                    }
                }
            } else if (u > 0) {
                for (const auto& sa : shadowAccums) {
                    auto it = variables.find(sa.varName);
                    if (it != variables.end() && it->second.isXMMRegister) {
                        it->second.reg = sa.primaryXMM;
                    }
                }
            }

            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }

            // Increment iterator: inc r12
            buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC4);

            // Early exit check between unrolled bodies (except after last)
            if (u < UNROLL_FACTOR - 1) {
                buf.emit8(0x4D); buf.emit8(0x39); buf.emit8(0xEC); // cmp r12, r13
                buf.emit8(0x0F); buf.emit8(0x8D);
                size_t earlyExitPatch = buf.getOffset();
                buf.emit32(0);
                unrollExitPatches.push_back(earlyExitPatch);
            }
        }

        // Restore primary XMM after unrolled block
        for (const auto& sa : shadowAccums) {
            auto it = variables.find(sa.varName);
            if (it != variables.end() && it->second.isXMMRegister) {
                it->second.reg = sa.primaryXMM;
            }
        }
        LoopContext finishedRangeCtx = std::move(loopStack.back());
        loopStack.pop_back();
    } else {
        // Non-unrolled fallback
        if (node.right != INVALID_NODE) {
            compileStatement(ast, node.right);
        }

        LoopContext finishedRangeCtx = std::move(loopStack.back());
        loopStack.pop_back();

        size_t continueTarget = buf.getOffset();
        for (size_t patchOffset : finishedRangeCtx.continuePatches) {
            buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(continueTarget - (patchOffset + 4))));
        }

        // Increment iterator
        if (iterPinned) {
            buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC4); // inc r12
        } else {
            buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0x85); // inc [rbp+offset]
            buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        }

        for (size_t patchOffset : finishedRangeCtx.breakPatches) {
            unrollExitPatches.push_back(patchOffset);
        }
    }

    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));

    // --- Phase 8: Loop End + Cleanup ---

    size_t loopEnd = buf.getOffset();
    buf.patch32(jgePatch, static_cast<int32_t>(loopEnd - (jgePatch + 4)));

    // Patch early exit points from unrolled iterations
    for (size_t patchOffset : unrollExitPatches) {
        buf.patch32(patchOffset, static_cast<int32_t>(loopEnd - (patchOffset + 4)));
    }

    // Merge shadow accumulators: addsd primary, shadow
    for (const auto& sa : shadowAccums) {
        uint8_t pIdx = static_cast<uint8_t>(sa.primaryXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        uint8_t sIdx = static_cast<uint8_t>(sa.shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x58);
        buf.emit8(0xC0 | (pIdx << 3) | sIdx);
        freeXMMReg(sa.shadowXMM);
    }

    // Restore iterator register to stack
    if (iterPinned) {
        buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xA5); // mov [rbp+off], r12
        buf.emit32(static_cast<uint32_t>(oldIterLoc.stackOffset));
        variables[iterName] = oldIterLoc;
        regInUse[static_cast<int>(X64Reg::R12)] = false;
        regPinned[static_cast<int>(X64Reg::R12)] = false;
    }

    // Restore limit register
    if (limitPinned) {
        regInUse[static_cast<int>(X64Reg::R13)] = false;
        regPinned[static_cast<int>(X64Reg::R13)] = false;
    }

    // Restore dynamically pinned variables to stack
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

    // Restore XMM-pinned float variables to stack
    for (const auto& xpv : xmmPins) {
        uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
        buf.emit8(0x85 | (xmmIdx << 3));
        buf.emit32(static_cast<uint32_t>(xpv.oldLoc.stackOffset));
        variables[xpv.name] = xpv.oldLoc;
        freeXMMReg(xpv.xmmReg);
    }

    // Release hoisted float constant XMM registers
    for (const auto& hc : hoistedFloatConstants) {
        freeXMMReg(hc.second);
    }
    hoistedFloatConstants = prevHoistedConstants;

    intersectSet(knownIntVars, loopEntryInt);
    intersectSet(knownNonNegVars, loopEntryNonNeg);
    intersectSet(knownPositiveVars, loopEntryPositive);
    intersectSet(knownFloatVars, loopEntryFloat);
    intersectSet(knownStringVars, loopEntryStr);
}

void JIT::compileTryCatch(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    bool hasFinally = (!node.children.empty() && node.children[0] != INVALID_NODE);

    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };

    auto emitPushFrame = [&](size_t& catchRipPatch) {
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(48); // sub rsp, 48
        buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0x15); // lea rdx, [rip + disp32]
        catchRipPatch = buf.getOffset();
        buf.emit32(0);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x54); buf.emit8(0x24); buf.emit8(0x08); // mov [rsp+8], rdx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x6C); buf.emit8(0x24); buf.emit8(0x10); // mov [rsp+16], rbp
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x64); buf.emit8(0x24); buf.emit8(0x18); // mov [rsp+24], rsp

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_push_exception_frame)); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
    };

    auto emitPopFrame = [&]() {
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_pop_exception_frame)); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48
    };

    auto emitLoadException = [&](int32_t valSlot, int32_t typeSlot) {
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_get_current_exception)); // call rax -> {RAX=val, RDX=type}
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(valSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(typeSlot));
    };

    // Pre-allocate error variable slot before exception frame setup
    VarLocation errLoc;
    if (!node.name.empty()) {
        errLoc.stackOffset = allocateStackSlot();
        errLoc.isRegister = false;
        variables[node.name] = errLoc;
    }

    int32_t hasPendingExSlot = 0;
    int32_t pendingValSlot = 0;
    int32_t pendingTypeSlot = 0;
    size_t finallyCatchRipPatch = 0;
    NodeIndex finallyNode = INVALID_NODE;

    if (hasFinally) {
        finallyNode = node.children[0];
        hasPendingExSlot = allocateStackSlot();
        pendingValSlot = allocateStackSlot();
        pendingTypeSlot = allocateStackSlot();

        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit32(0);

        emitPushFrame(finallyCatchRipPatch);
        tryFrameDepth++;
        activeFinallyBlocks.push_back(finallyNode);
    }

    // Invalidate static types that may change inside try before saving pre-catch invariant sets
    if (node.left != INVALID_NODE) {
        invalidateLoopStaticTypes(ast, node.left);
    }
    auto preInt = knownIntVars;
    auto preNonNeg = knownNonNegVars;
    auto prePositive = knownPositiveVars;
    auto preFloat = knownFloatVars;
    auto preStr = knownStringVars;
    auto preIntArr = knownIntArrayVars;
    auto prePackedArr = knownPackedIntArrayVars;

    if (node.right != INVALID_NODE) {
        size_t catchRipPatch = 0;
        emitPushFrame(catchRipPatch);
        tryFrameDepth++;

        if (node.left != INVALID_NODE) {
            compileStatement(ast, node.left);
        }

        tryFrameDepth--;
        emitPopFrame();

        buf.emit8(0xE9);
        size_t endTryPatch = buf.getOffset();
        buf.emit32(0);

        // catch_label:
        size_t catchTarget = buf.getOffset();
        buf.patch32(catchRipPatch, static_cast<int32_t>(catchTarget - (catchRipPatch + 4)));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48

        if (!node.name.empty()) {
            emitLoadException(errLoc.stackOffset, errLoc.stackOffset + 8);
        }

        auto tryInt = std::move(knownIntVars);
        auto tryNonNeg = std::move(knownNonNegVars);
        auto tryPositive = std::move(knownPositiveVars);
        auto tryFloat = std::move(knownFloatVars);
        auto tryStr = std::move(knownStringVars);
        auto tryIntArr = std::move(knownIntArrayVars);
        auto tryPackedArr = std::move(knownPackedIntArrayVars);
        knownIntVars = preInt;
        knownNonNegVars = preNonNeg;
        knownPositiveVars = prePositive;
        knownPositiveVars = prePositive;
        knownFloatVars = preFloat;
        knownStringVars = preStr;
        knownIntArrayVars = preIntArr;
        knownPackedIntArrayVars = prePackedArr;
        if (!node.name.empty()) {
            knownIntVars.erase(node.name);
            knownNonNegVars.erase(node.name);
            knownPositiveVars.erase(node.name);
            knownFloatVars.erase(node.name);
            knownStringVars.erase(node.name);
        }

        compileStatement(ast, node.right);

        intersectSet(knownIntVars, tryInt);
        intersectSet(knownNonNegVars, tryNonNeg);
        intersectSet(knownPositiveVars, tryPositive);
        intersectSet(knownFloatVars, tryFloat);
        intersectSet(knownStringVars, tryStr);
        intersectSet(knownIntArrayVars, tryIntArr);
        intersectSet(knownPackedIntArrayVars, tryPackedArr);

        size_t endTarget = buf.getOffset();
        buf.patch32(endTryPatch, static_cast<int32_t>(endTarget - (endTryPatch + 4)));
    } else {
        if (node.left != INVALID_NODE) {
            compileStatement(ast, node.left);
        }
    }

    if (hasFinally) {
        activeFinallyBlocks.pop_back();
        tryFrameDepth--;

        // Normal completion: pop finally frame and jump to finally block
        emitPopFrame();
        buf.emit8(0xE9);
        size_t runFinallyPatch = buf.getOffset();
        buf.emit32(0);

        // Exception unwound past catch or uncaught from try: save exception and run finally
        size_t finallyCatchTarget = buf.getOffset();
        buf.patch32(finallyCatchRipPatch, static_cast<int32_t>(finallyCatchTarget - (finallyCatchRipPatch + 4)));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48

        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit32(1);
        emitLoadException(pendingValSlot, pendingTypeSlot);

        size_t runFinallyTarget = buf.getOffset();
        buf.patch32(runFinallyPatch, static_cast<int32_t>(runFinallyTarget - (runFinallyPatch + 4)));

        compileStatement(ast, finallyNode);

