    if (fastStringAppendLoop) {
        fastStringFlagSlot = allocateStackSlot();
        fastStringPatternSlot = allocateStackSlot();
        emitXorReg(buf, X64Reg::RAX);
        emitStoreDisp32(buf, X64Reg::RBP, fastStringFlagSlot, X64Reg::RAX);
        uint64_t pattern = 0;
        for (int b = 0; b < 8; ++b) {
            pattern |= static_cast<uint64_t>(fastStringChar) << (b * 8);
        }
        emitMovImm64(buf, X64Reg::RAX, pattern);
        emitStoreDisp32(buf, X64Reg::RBP, fastStringPatternSlot, X64Reg::RAX);

        X64Reg counterReg = variables[ast.get(cond.left).name].reg;
        X64Reg limitReg = variables[ast.get(cond.right).name].reg;
        bool cHigh = static_cast<uint8_t>(counterReg) >= 8;
        emitMovRegReg(X64Reg::RAX, limitReg);
        buf.emit8(0x48 | (cHigh ? 0x04 : 0)); buf.emit8(0x29);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(counterReg) & 0x7) << 3)); // sub rax, counter
        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0); // test rax, rax
        buf.emit8(0x0F); buf.emit8(0x8E);
        size_t skipReserve1 = buf.getOffset(); buf.emit32(0); // jle skip
        buf.emit8(0x48); buf.emit8(0x3D); buf.emit32(1u << 24); // cmp rax, 16M
        buf.emit8(0x0F); buf.emit8(0x8F);
        size_t skipReserve2 = buf.getOffset(); buf.emit32(0); // jg skip
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(fastStringLoc.stackOffset + 8));
        buf.emit8(4);
        buf.emit8(0x0F); buf.emit8(0x85);
        size_t skipReserve3 = buf.getOffset(); buf.emit32(0); // jne skip
        emitGCSafepoint();
        if (fastStringLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastStringLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastStringLoc.stackOffset);
        }
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xC6); // mov rsi, rax
        buf.emit8(0x53);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_reserve_append));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
        buf.emit8(0x5B);
        if (fastStringLoc.isRegister) {
            emitMovRegReg(fastStringLoc.reg, X64Reg::RAX);
        } else {
            emitStoreDisp32(buf, X64Reg::RBP, fastStringLoc.stackOffset, X64Reg::RAX);
        }
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
        buf.emit32(1);
        size_t skipReserveTarget = buf.getOffset();
        buf.patch32(skipReserve1, static_cast<uint32_t>(skipReserveTarget - (skipReserve1 + 4)));
        buf.patch32(skipReserve2, static_cast<uint32_t>(skipReserveTarget - (skipReserve2 + 4)));
        buf.patch32(skipReserve3, static_cast<uint32_t>(skipReserveTarget - (skipReserve3 + 4)));
    }

    if (fastGenericAppendLoop) {
        fastGenericFlagSlot = allocateStackSlot();
        emitXorReg(buf, X64Reg::RAX);
        emitStoreDisp32(buf, X64Reg::RBP, fastGenericFlagSlot, X64Reg::RAX);
        X64Reg counterReg = variables[ast.get(cond.left).name].reg;
        X64Reg limitReg = variables[ast.get(cond.right).name].reg;
        bool cHigh = static_cast<uint8_t>(counterReg) >= 8;
        emitMovRegReg(X64Reg::RAX, limitReg);
        buf.emit8(0x48 | (cHigh ? 0x04 : 0)); buf.emit8(0x29);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(counterReg) & 0x7) << 3));
        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0);
        buf.emit8(0x0F); buf.emit8(0x8E);
        size_t skipGenericReserve1 = buf.getOffset(); buf.emit32(0);
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(fastGenericLoc.stackOffset + 8));
        buf.emit8(4);
        buf.emit8(0x0F); buf.emit8(0x85);
        size_t skipGenericReserve2 = buf.getOffset(); buf.emit32(0);
        emitGCSafepoint();
        emitSyncPinnedVars();
        if (fastGenericLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastGenericLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastGenericLoc.stackOffset);
        }
        emitMovImm64(buf, X64Reg::RSI, 16);
        buf.emit8(0x53);
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_reserve_append));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
        buf.emit8(0x5B);
        if (fastGenericLoc.isRegister) {
            emitMovRegReg(fastGenericLoc.reg, X64Reg::RAX);
        } else {
            emitStoreDisp32(buf, X64Reg::RBP, fastGenericLoc.stackOffset, X64Reg::RAX);
        }
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(fastGenericFlagSlot));
        buf.emit32(1);
        size_t skipGenericTarget = buf.getOffset();
        buf.patch32(skipGenericReserve1, static_cast<uint32_t>(skipGenericTarget - (skipGenericReserve1 + 4)));
        buf.patch32(skipGenericReserve2, static_cast<uint32_t>(skipGenericTarget - (skipGenericReserve2 + 4)));
    }

    // Align loop start
    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90); // NOP
    }
    
    // loop_start:
    size_t loopStart = buf.getOffset();
    
    // Inline condition fast path: direct CMP + conditional jump for register-pinned comparisons
    bool inlineCondition = false;
    size_t jzPatch = 0;
    
    if (cond.type == NodeType::BINARY_OP && 
        (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT ||
         cond.binaryOp == BinaryOp::LTE || cond.binaryOp == BinaryOp::GTE)) {
        const ASTNode& leftCond = ast.get(cond.left);
        const ASTNode& rightCond = ast.get(cond.right);
        
        bool leftPinned = leftCond.type == NodeType::IDENTIFIER && knownIntVars.count(leftCond.name) > 0 &&
                          variables.count(leftCond.name) && variables[leftCond.name].isRegister;
        bool rightPinned = rightCond.type == NodeType::IDENTIFIER && knownIntVars.count(rightCond.name) > 0 &&
                           variables.count(rightCond.name) && variables[rightCond.name].isRegister;
        
        if (leftPinned && rightPinned) {
            X64Reg lReg = variables[leftCond.name].reg;
            X64Reg rReg = variables[rightCond.name].reg;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            bool rHigh = static_cast<uint8_t>(rReg) >= 8;
            
            // CMP lReg, rReg
            buf.emit8(0x48 | (rHigh ? 0x04 : 0) | (lHigh ? 0x01 : 0));
            buf.emit8(0x39);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(rReg) & 0x7) << 3) | (static_cast<uint8_t>(lReg) & 0x7));
            
            // Conditional jump (inverted condition: exit when condition is FALSE)
            // LT  -> exit on JGE (0x8D)
            // GT  -> exit on JLE (0x8E)
            // LTE -> exit on JG  (0x8F)
            // GTE -> exit on JL  (0x8C)
            uint8_t jccOpcode = 0;
            switch (cond.binaryOp) {
                case BinaryOp::LT:  jccOpcode = 0x8D; break; // jge
                case BinaryOp::GT:  jccOpcode = 0x8E; break; // jle
                case BinaryOp::LTE: jccOpcode = 0x8F; break; // jg
                case BinaryOp::GTE: jccOpcode = 0x8C; break; // jl
                default: break;
            }
            
            buf.emit8(0x0F);
            buf.emit8(jccOpcode);
            jzPatch = buf.getOffset();
            buf.emit32(0); // Placeholder
            
            inlineCondition = true;
        }
    }
    
    if (!inlineCondition) {
        // Generic condition evaluation path
        JITValue cv = compileExpr(ast, node.left);
        X64Reg condReg = cv.valueReg;
        bool condHigh = static_cast<uint8_t>(condReg) >= 8;

        if (!isStaticInt(ast, node.left)) {
            bool condTypeHigh = static_cast<uint8_t>(cv.typeReg) >= 8;
            buf.emit8(0x48 | (condTypeHigh ? 0x01 : 0));
            buf.emit8(0x83); buf.emit8(0xF8 | (static_cast<uint8_t>(cv.typeReg) & 0x7)); buf.emit8(1);
            buf.emit8(0x75); size_t notFloatCond = buf.getOffset(); buf.emit8(0);
            buf.emit8(0x48 | (condHigh ? 0x01 : 0));
            buf.emit8(0xD1); buf.emit8(0xE0 | (static_cast<uint8_t>(condReg) & 0x7));
            buf.patch8(notFloatCond, static_cast<uint8_t>(buf.getOffset() - (notFloatCond + 1)));
        }
        
        // test condReg, condReg
        buf.emit8(0x48 | (condHigh ? 0x05 : 0));
        buf.emit8(0x85);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(condReg) & 0x7) << 3) | (static_cast<uint8_t>(condReg) & 0x7));
        
        freeReg(cv.valueReg);
        freeReg(cv.typeReg);
        
        // jz loop_end (exit if condition is false)
        buf.emit8(0x0F);
        buf.emit8(0x84);
        jzPatch = buf.getOffset();
        buf.emit32(0); // Placeholder
    }
    
    // Compile loop body (with optional unrolling)
    constexpr int UNROLL_FACTOR = 4;
    constexpr int FAST_BLOCK_FACTOR = 8;
    constexpr int ARRAY_PUSH_BLOCK = 64;

    bool fastBlockLoop = false;
    NodeIndex counterIncrementNode = INVALID_NODE;
    bool bodyReadsCounter = false;
    bool bodyOnlyCounterIncrement = false;
    bool canSkipCounterInFastBlock = false;
    if (inlineCondition && counterPinned && limitPinned && !loopHasNestedLoops &&
        !disableOptimizations && cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT) {
        bool bodyHasControl = false;
        bool counterIncrementGood = false;
        int counterWrites = 0;
        std::function<void(NodeIndex)> analyzeBody = [&](NodeIndex bIdx) {
            if (bIdx == INVALID_NODE || bodyHasControl) return;
            const ASTNode& bn = ast.get(bIdx);
            if (bn.type == NodeType::IF_STMT || bn.type == NodeType::WHILE_STMT ||
                bn.type == NodeType::FOR_STMT || bn.type == NodeType::TRY_STMT ||
                bn.type == NodeType::THROW_STMT || bn.type == NodeType::RETURN_STMT ||
                bn.type == NodeType::BREAK_STMT || bn.type == NodeType::CONTINUE_STMT ||
                bn.type == NodeType::AWAIT_EXPR) {
                bodyHasControl = true;
                return;
            }
            if (bn.type == NodeType::CALL && bn.left != INVALID_NODE) {
                const ASTNode& calleeNode = ast.get(bn.left);
                bool allowedInline = calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.name == "push";
                if (!allowedInline && calleeNode.type == NodeType::IDENTIFIER) {
                    std::string resolvedName = resolveUserFunctionName(calleeNode.name);
                    if (resolvedName.empty()) resolvedName = calleeNode.name;
                    std::unordered_set<std::string> inlineVisiting;
                    if (!disableOptimizations && isPureInlineFunction(resolvedName, inlineVisiting)) {
                        allowedInline = true;
                    }
                }
                if (!allowedInline) {
                    bodyHasControl = true;
                    return;
                }
            }
            if (bn.type == NodeType::VAR_ASSIGN && bn.name == pinnedCounter) {
                counterWrites++;
                counterIncrementNode = bIdx;
                bool ok = false;
                if (bn.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(bn.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT && std::get<int64_t>(n.literal.data) == 1;
                        };
                        ok = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                             (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                counterIncrementGood = ok;
                return;
            }
            if (bn.type == NodeType::IDENTIFIER && bn.name == pinnedCounter) {
                bodyReadsCounter = true;
            }
            if (bn.left != INVALID_NODE) analyzeBody(bn.left);
            if (bn.right != INVALID_NODE) analyzeBody(bn.right);
            if (bn.extra != INVALID_NODE) analyzeBody(bn.extra);
            for (NodeIndex ch : bn.children) analyzeBody(ch);
        };
        if (node.right != INVALID_NODE) analyzeBody(node.right);
        if (counterWrites == 1 && counterIncrementGood && !bodyHasControl) {
            fastBlockLoop = true;
            if (node.right != INVALID_NODE) {
                if (node.right == counterIncrementNode) {
                    canSkipCounterInFastBlock = true;
                    bodyOnlyCounterIncrement = true;
                } else {
                    const ASTNode& bodyNode = ast.get(node.right);
                    if (bodyNode.type == NodeType::BLOCK) {
                        int incChildren = 0;
                        for (NodeIndex ch : bodyNode.children) {
                            if (ch == counterIncrementNode) incChildren++;
                        }
                        if (incChildren == 1) {
                            canSkipCounterInFastBlock = true;
                            if (bodyNode.children.size() == 1) bodyOnlyCounterIncrement = true;
                        }
                    }
                }
            }
        }
    }

    std::vector<size_t> unrollExitPatches;
    LoopContext loopCtx;
    loopCtx.finallyDepth = activeFinallyBlocks.size();
    loopCtx.tryDepth = tryFrameDepth;
    loopStack.push_back(std::move(loopCtx));

    int unrollBodyNodes = 0;
    {
        std::function<void(NodeIndex)> countNodes = [&](NodeIndex ni) {
            if (ni == INVALID_NODE || unrollBodyNodes > 64) return;
            ++unrollBodyNodes;
            const ASTNode& n = ast.get(ni);
            if (n.left != INVALID_NODE) countNodes(n.left);
            if (n.right != INVALID_NODE) countNodes(n.right);
            if (n.extra != INVALID_NODE) countNodes(n.extra);
            for (NodeIndex ch : n.children) countNodes(ch);
        };
        countNodes(node.right);
    }
    const bool allowGenericUnroll = unrollBodyNodes <= 64;

    if (inlineCondition && counterPinned && limitPinned && !loopHasNestedLoops) {
        bool skipCounterInFastBlock = canSkipCounterInFastBlock && !bodyReadsCounter;
        auto emitFastBodyIteration = [&]() {
            if (node.right == INVALID_NODE) return;
            if (skipCounterInFastBlock) {
                if (bodyOnlyCounterIncrement || node.right == counterIncrementNode) return;
                const ASTNode& bodyNode = ast.get(node.right);
                if (bodyNode.type == NodeType::BLOCK) {
                    for (NodeIndex ch : bodyNode.children) {
                        if (ch != counterIncrementNode) compileStatement(ast, ch);
                    }
                    return;
                }
            }
            compileStatement(ast, node.right);
        };

        if (fastStringAppendLoop) {
            constexpr int STRING_BLOCK = 120;
            std::vector<size_t> scalarTypePatches;
            std::vector<size_t> helperPatches;
            std::vector<size_t> tailPatches;
            std::vector<size_t> tailHelperPatches;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg limitReg = variables[ast.get(cond.right).name].reg;
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;

            emitMovRegReg(X64Reg::RAX, limitReg);
            buf.emit8(0x48 | (lHigh ? 0x04 : 0)); buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3)); // sub rax, counter
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF8);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C); // jl tail path
            tailPatches.push_back(buf.getOffset()); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringLoc.stackOffset + 8));
            buf.emit8(4); // string type
            buf.emit8(0x0F); buf.emit8(0x85);
            scalarTypePatches.push_back(buf.getOffset()); buf.emit32(0);

            if (fastStringLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastStringLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastStringLoc.stackOffset);
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
            buf.emit8(0); // cmp qword flag, 0
            buf.emit8(0x0F); buf.emit8(0x84); // je helper path (first block allocates fresh buffer)
            helperPatches.push_back(buf.getOffset()); buf.emit32(0);

            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);  // length
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16); // capacity
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD0);  // mov rax, rdx
            buf.emit8(0x48); buf.emit8(0x29); buf.emit8(0xC8);  // sub rax, rcx
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF8);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0x0F); buf.emit8(0x8C); // jl helper path (grow)
            helperPatches.push_back(buf.getOffset()); buf.emit32(0);

            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, fastStringPatternSlot);
            emitMovRegReg(X64Reg::R8, X64Reg::RDI);
            buf.emit8(0x49); buf.emit8(0x01); buf.emit8(0xC8); // add r8, rcx
            for (int u = 0; u < STRING_BLOCK / 8; ++u) {
                int off = u * 8;
                buf.emit8(0x49); buf.emit8(0x89);
                if (off == 0) {
                    buf.emit8(0x00);
                } else {
                    buf.emit8(0x40);
                    buf.emit8(static_cast<uint8_t>(off));
                }
            }
            buf.emit8(0x41); buf.emit8(0xC6); buf.emit8(0x40);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK)); buf.emit8(0);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0x47); buf.emit8(0xF8);
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));

            size_t helperStart = buf.getOffset();
            for (size_t p : helperPatches) {
                buf.patch32(p, static_cast<uint32_t>(helperStart - (p + 4)));
            }
            buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
            buf.emit32(1);
            emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(STRING_BLOCK));
            emitMovImm64(buf, X64Reg::RDX, static_cast<uint64_t>(fastStringChar));
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
            emitSyncPinnedVars();
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_add_char_block));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx
            if (fastStringLoc.isRegister) {
                emitMovRegReg(fastStringLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastStringLoc.stackOffset, X64Reg::RAX);
            }
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(STRING_BLOCK));
            buf.emit8(0xE9);
            int32_t helperBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(helperBack));

            size_t tailStart = buf.getOffset();
            for (size_t p : tailPatches) {
                buf.patch32(p, static_cast<uint32_t>(tailStart - (p + 4)));
            }
            // RAX holds remaining iterations (1..63)
            emitMovRegReg(X64Reg::R8, X64Reg::RAX);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringLoc.stackOffset + 8));
            buf.emit8(4);
            buf.emit8(0x0F); buf.emit8(0x85);
            scalarTypePatches.push_back(buf.getOffset()); buf.emit32(0);
            if (fastStringLoc.isRegister) {
                emitMovRegReg(X64Reg::RDI, fastStringLoc.reg);
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastStringLoc.stackOffset);
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
            buf.emit32(static_cast<uint32_t>(fastStringFlagSlot));
            buf.emit8(0);
            buf.emit8(0x0F); buf.emit8(0x84);
            tailHelperPatches.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);  // old length
            emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16); // capacity
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD0);  // mov rax, rdx
            buf.emit8(0x48); buf.emit8(0x29); buf.emit8(0xC8);  // sub rax, rcx
            buf.emit8(0x4C); buf.emit8(0x39); buf.emit8(0xC0);  // cmp rax, r8
            buf.emit8(0x0F); buf.emit8(0x8C); // jl tail helper
            tailHelperPatches.push_back(buf.getOffset()); buf.emit32(0);
            // add qword [rdi-8], r8 (length += remaining)
            buf.emit8(0x4C); buf.emit8(0x01); buf.emit8(0x47); buf.emit8(0xF8);
            // mov rsi, rdi; add rsi, rcx; mov rdi, rsi
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xFE);
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xCE);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xF7);
            // mov rcx, r8; mov al, ch; cld; rep stosb; mov byte [rdi], 0
            buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xC1);
            buf.emit8(0xB0); buf.emit8(fastStringChar);
            buf.emit8(0xFC); buf.emit8(0xF3); buf.emit8(0xAA);
            buf.emit8(0xC6); buf.emit8(0x07); buf.emit8(0);
            emitMovRegReg(lReg, limitReg);
            buf.emit8(0xE9);
            int32_t tailBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(tailBack));

            size_t tailHelperStart = buf.getOffset();
            for (size_t p : tailHelperPatches) {
                buf.patch32(p, static_cast<uint32_t>(tailHelperStart - (p + 4)));
            }
            emitSyncPinnedVars();
            emitMovRegReg(X64Reg::RSI, X64Reg::R8);
            emitMovImm64(buf, X64Reg::RDX, static_cast<uint64_t>(fastStringChar));
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_string_add_char_block));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
            if (fastStringLoc.isRegister) {
                emitMovRegReg(fastStringLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastStringLoc.stackOffset, X64Reg::RAX);
            }
            emitMovRegReg(lReg, limitReg);
            buf.emit8(0xE9);
            int32_t tailHelperBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(tailHelperBack));

            size_t scalarStart = buf.getOffset();
            for (size_t p : scalarTypePatches) {
                buf.patch32(p, static_cast<uint32_t>(scalarStart - (p + 4)));
            }
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStructLoop) {
            constexpr int STRUCT_BLOCK = 64;
            X64Reg lReg = variables[ast.get(cond.left).name].reg;
            X64Reg rReg = variables[ast.get(cond.right).name].reg;
            emitMovRegReg(X64Reg::RCX, rReg);
            bool lHigh = static_cast<uint8_t>(lReg) >= 8;
            buf.emit8(0x48 | (lHigh ? 0x04 : 0));
            buf.emit8(0x29);
            buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3) | 0x01); // sub rcx, counter
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xF9);
            buf.emit8(static_cast<uint8_t>(STRUCT_BLOCK)); // cmp rcx, 64
            buf.emit8(0x0F); buf.emit8(0x8C);
            size_t scalarJumpPatch = buf.getOffset(); buf.emit32(0);

            emitMovRegReg(X64Reg::RAX, lReg);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC0);
            buf.emit8(static_cast<uint8_t>(STRUCT_BLOCK - 1)); // rax = last iteration value
            buf.emit8(0x48 | (lHigh ? 0x01 : 0)); buf.emit8(0x83);
            buf.emit8(0xC0 | (static_cast<uint8_t>(lReg) & 0x7));
            buf.emit8(static_cast<uint8_t>(STRUCT_BLOCK)); // add counter, 64

            X64Reg objReg = fastStructObjLoc.reg;
            if (!fastStructObjLoc.isRegister) {
                objReg = X64Reg::RDI;
                emitLoadDisp32(buf, objReg, X64Reg::RBP, fastStructObjLoc.stackOffset);
            }
            emitStoreDisp32(buf, objReg, fastStructFieldOffset, X64Reg::RAX);
            buf.emit8(0x31); buf.emit8(0xC9); // xor ecx, ecx
            emitStoreDisp32(buf, objReg, fastStructFieldOffset + 8, X64Reg::RCX);
            if (fastStructXLoc.isRegister) {
                emitMovRegReg(fastStructXLoc.reg, X64Reg::RAX);
            } else {
                emitStoreDisp32(buf, X64Reg::RBP, fastStructXLoc.stackOffset, X64Reg::RAX);
            }
            emitStoreDisp32(buf, X64Reg::RBP, fastStructXLoc.stackOffset + 8, X64Reg::RCX);

            buf.emit8(0xE9);
            int32_t fastBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(fastBack));
            size_t scalarStart = buf.getOffset();
            buf.patch32(scalarJumpPatch, static_cast<uint32_t>(scalarStart - (scalarJumpPatch + 4)));
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastKnapsackLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation arrLoc = variables[fastKnapsackArrName];
            VarLocation weightLoc = variables[fastKnapsackWeightName];
            VarLocation valueLoc = variables[fastKnapsackValueName];
            std::vector<size_t> failJumps;
            std::vector<size_t> bailJumps;
            auto ksJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            auto ksBail = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                bailJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(X64Reg::RSI, lReg);
            emitMovRegReg(X64Reg::RDX, rReg);
            if (weightLoc.isRegister) emitMovRegReg(X64Reg::RCX, weightLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, weightLoc.stackOffset);
            if (valueLoc.isRegister) emitMovRegReg(X64Reg::R8, valueLoc.reg);
            else emitLoadDisp32(buf, X64Reg::R8, X64Reg::RBP, valueLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RCX);
            ksJcc(0x8E);
            emitTestReg64Raw(buf, X64Reg::RSI);
            ksJcc(0x88);
            emitTestReg64Raw(buf, X64Reg::RDX);
            ksJcc(0x88);
            emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
            ksJcc(0x8E);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, arrLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
            ksJcc(0x85);
            if (arrLoc.isRegister) emitMovRegReg(X64Reg::RDI, arrLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, arrLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            ksJcc(0x84);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -24);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
            ksJcc(0x85);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, -8);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RSI);
            ksJcc(0x8E);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, -16);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RSI);
            ksJcc(0x8E);
            emitLoadDisp8_32Raw(buf, X64Reg::R10, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::R10, 254);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t packedOkPatch = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::R10);
            ksJcc(0x85);
            size_t elemOk = buf.getOffset();
            buf.patch32(packedOkPatch, static_cast<uint32_t>(elemOk - (packedOkPatch + 4)));
            auto emitKnapsackLoop = [&](bool packed) {
                int scale = packed ? 2 : 3;
                emitMovRegReg(X64Reg::RAX, X64Reg::RSI);
                emitSubRegRegRaw(buf, X64Reg::RAX, X64Reg::RDX);
                emitTestReg64Raw(buf, X64Reg::RAX);
                buf.emit8(0x0F); buf.emit8(0x8E);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
                emitMovRegReg(X64Reg::R9, X64Reg::RAX);
                auto emitSubImm8 = [&](X64Reg reg, int8_t imm) {
                    bool high = static_cast<uint8_t>(reg) >= 8;
                    buf.emit8(0x48 | (high ? 0x01 : 0));
                    buf.emit8(0x83);
                    buf.emit8(0xE8 | (static_cast<uint8_t>(reg) & 7));
                    buf.emit8(static_cast<uint8_t>(imm));
                };
                auto emitDec = [&](X64Reg reg) {
                    bool high = static_cast<uint8_t>(reg) >= 8;
                    buf.emit8(0x48 | (high ? 0x01 : 0));
                    buf.emit8(0xFF);
                    buf.emit8(0xC8 | (static_cast<uint8_t>(reg) & 7));
                };
                auto emitUpdate = [&]() {
                    emitMovRegReg(X64Reg::R11, X64Reg::RSI);
                    emitSubRegRegRaw(buf, X64Reg::R11, X64Reg::RCX);
                    emitLoadIndexedSizedRaw(buf, X64Reg::RAX, X64Reg::RDI, X64Reg::R11, scale, packed);
                    emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::R8);
                    emitLoadIndexedSizedRaw(buf, X64Reg::R10, X64Reg::RDI, X64Reg::RSI, scale, packed);
                    emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::R10);
                    buf.emit8(0x49); buf.emit8(0x0F); buf.emit8(0x4E); buf.emit8(0xC2); // cmovle rax, r10
                    if (packed) {
                        emitMovsxdReg32Raw(buf, X64Reg::R11, X64Reg::RAX);
                        emitCmpRegReg64Raw(buf, X64Reg::R11, X64Reg::RAX);
                        ksBail(0x85);
                        emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RAX);
                    } else {
                        emitStoreIndexed64Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RAX);
                    }
                    emitDec(X64Reg::RSI);
                };
                emitCmpRegImm32Raw(buf, X64Reg::R9, 16);
                buf.emit8(0x0F); buf.emit8(0x8C);
                size_t tailCheckJump = buf.getOffset(); buf.emit32(0);
                size_t ksLoop8Start = buf.getOffset();
                for (int u = 0; u < 16; ++u) emitUpdate();
                emitSubImm8(X64Reg::R9, 16);
                emitCmpRegImm32Raw(buf, X64Reg::R9, 16);
                buf.emit8(0x0F); buf.emit8(0x8D);
                int32_t back8 = static_cast<int32_t>(ksLoop8Start - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(back8));
                size_t tailCheck = buf.getOffset();
                buf.patch32(tailCheckJump, static_cast<uint32_t>(tailCheck - (tailCheckJump + 4)));
                emitTestReg64Raw(buf, X64Reg::R9);
                buf.emit8(0x0F); buf.emit8(0x8E);
                size_t doneJump = buf.getOffset(); buf.emit32(0);
                size_t ksLoopStart = buf.getOffset();
                emitUpdate();
                emitDec(X64Reg::R9);
                emitTestReg64Raw(buf, X64Reg::R9);
                buf.emit8(0x0F); buf.emit8(0x85);
                int32_t back = static_cast<int32_t>(ksLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(back));
                size_t ksDone = buf.getOffset();
                buf.patch32(doneJump, static_cast<uint32_t>(ksDone - (doneJump + 4)));
                emitMovRegReg(lReg, X64Reg::RSI);
                buf.emit8(0xE9);
                int32_t backCond = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(backCond));
            };
            emitTestReg64Raw(buf, X64Reg::R10);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t toGenericJump = buf.getOffset(); buf.emit32(0);
            emitKnapsackLoop(true);
            size_t genericStart = buf.getOffset();
            buf.patch32(toGenericJump, static_cast<uint32_t>(genericStart - (toGenericJump + 4)));
            emitKnapsackLoop(false);
            size_t bailLabel = buf.getOffset();
            for (size_t p : bailJumps) {
                buf.patch32(p, static_cast<uint32_t>(bailLabel - (p + 4)));
            }
            emitMovRegReg(lReg, X64Reg::RSI);
            buf.emit8(0xE9);
            size_t bailJump = buf.getOffset(); buf.emit32(0);
            size_t fallbackLabel = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallbackLabel - (p + 4)));
            }
            buf.patch32(bailJump, static_cast<uint32_t>(fallbackLabel - (bailJump + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStencil3Loop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation srcLoc = variables[fastStencilSrcName];
            VarLocation dstLoc = variables[fastStencilDstName];
            std::vector<size_t> failJumps;
            std::vector<size_t> bailJumps;
            auto stJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            auto stBail = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                bailJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            emitMovRegReg(X64Reg::R9, lReg);
            emitTestReg64Raw(buf, X64Reg::R9);
            stJcc(0x88);
            emitMovRegReg(X64Reg::RDX, rReg);
            emitCmpRegReg64Raw(buf, X64Reg::R9, X64Reg::RDX);
            stJcc(0x8D);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, srcLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
            stJcc(0x85);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, dstLoc.stackOffset + 8);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
            stJcc(0x85);
            if (srcLoc.isRegister) emitMovRegReg(X64Reg::RDI, srcLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, srcLoc.stackOffset);
            if (dstLoc.isRegister) emitMovRegReg(X64Reg::R8, dstLoc.reg);
            else emitLoadDisp32(buf, X64Reg::R8, X64Reg::RBP, dstLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            stJcc(0x84);
            emitTestReg64Raw(buf, X64Reg::R8);
            stJcc(0x84);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -24);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
            stJcc(0x85);
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::R8, -24);
            emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
            stJcc(0x85);
            emitLoadDisp8_32Raw(buf, X64Reg::R10, X64Reg::RDI, -20);
            emitCmpRegImm32Raw(buf, X64Reg::R10, 254);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t srcPackedOkPatch = buf.getOffset(); buf.emit32(0);
            emitTestReg64Raw(buf, X64Reg::R10);
            stJcc(0x85);
            size_t srcElemOk = buf.getOffset();
            buf.patch32(srcPackedOkPatch, static_cast<uint32_t>(srcElemOk - (srcPackedOkPatch + 4)));
            emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::R8, -20);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::R10);
            stJcc(0x85);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, -8);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            buf.emit8(0x0F); buf.emit8(0x8E);
            failJumps.push_back(buf.getOffset()); buf.emit32(0);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::R8, -8);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            stJcc(0x8C);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::R8, -16);
            emitCmpRegReg64Raw(buf, X64Reg::RAX, X64Reg::RDX);
            stJcc(0x8C);
            size_t packBit = 0;
            auto emitStencilBody = [&](int elemSize, bool packed) {
                emitMovRegReg(X64Reg::RAX, X64Reg::RDX);
                emitSubRegRegRaw(buf, X64Reg::RAX, X64Reg::R9);
                emitTestReg64Raw(buf, X64Reg::RAX);
                buf.emit8(0x0F); buf.emit8(0x8E);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
                emitImulRegRegImm8Raw(buf, X64Reg::RAX, X64Reg::R9, static_cast<int8_t>(elemSize));
                emitAddRegReg64Raw(buf, X64Reg::RDI, X64Reg::RAX);
                emitAddRegReg64Raw(buf, X64Reg::R8, X64Reg::RAX);
                emitMovRegReg(X64Reg::RDX, X64Reg::RDX);
                emitSubRegRegRaw(buf, X64Reg::RDX, X64Reg::R9);
                size_t loopStart = buf.getOffset();
                auto loadSigned = [&](X64Reg dst, int32_t disp) {
                    if (packed) {
                        emitLoadDisp8_32Raw(buf, dst, X64Reg::RDI, static_cast<int8_t>(disp));
                        emitMovsxdReg32Raw(buf, dst, dst);
                    } else {
                        emitLoadDisp32(buf, dst, X64Reg::RDI, disp);
                    }
                };
                loadSigned(X64Reg::RAX, -elemSize);
                loadSigned(X64Reg::RCX, 0);
                emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
                loadSigned(X64Reg::RCX, elemSize);
                emitAddRegReg64Raw(buf, X64Reg::RAX, X64Reg::RCX);
                if (packed) {
                    emitMovsxdReg32Raw(buf, X64Reg::RCX, X64Reg::RAX);
                    emitCmpRegReg64Raw(buf, X64Reg::RCX, X64Reg::RAX);
                    stBail(0x85);
                    buf.emit8(0x41); buf.emit8(0x89); buf.emit8(0x00);
                } else {
                    buf.emit8(0x49); buf.emit8(0x89); buf.emit8(0x00);
                }
                emitAddRegImm32Raw(buf, X64Reg::RDI, elemSize);
                emitAddRegImm32Raw(buf, X64Reg::R8, elemSize);
                emitAddRegImm32Raw(buf, X64Reg::R9, 1);
                emitAddRegImm32Raw(buf, X64Reg::RDX, -1);
                emitTestReg64Raw(buf, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x85);
                int32_t back = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(back));
                buf.emit8(0xE9);
                size_t doneJump = buf.getOffset(); buf.emit32(0);
                return doneJump;
            };
            emitTestReg64Raw(buf, X64Reg::R10);
            buf.emit8(0x0F); buf.emit8(0x84);
            size_t toGenericJump = buf.getOffset(); buf.emit32(0);
            size_t packedDoneJump = emitStencilBody(4, true);
            size_t genericStart = buf.getOffset();
            buf.patch32(toGenericJump, static_cast<uint32_t>(genericStart - (toGenericJump + 4)));
            size_t genericDoneJump = emitStencilBody(8, false);
            size_t fastDone = buf.getOffset();
            buf.patch32(packedDoneJump, static_cast<uint32_t>(fastDone - (packedDoneJump + 4)));
            buf.patch32(genericDoneJump, static_cast<uint32_t>(fastDone - (genericDoneJump + 4)));
            emitMovRegReg(lReg, rReg);
            buf.emit8(0xE9);
            int32_t backToCond = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
            buf.emit32(static_cast<uint32_t>(backToCond));
            size_t bailLabel = buf.getOffset();
            for (size_t p : bailJumps) {
                buf.patch32(p, static_cast<uint32_t>(bailLabel - (p + 4)));
            }
            emitMovRegReg(lReg, X64Reg::R9);
            buf.emit8(0xE9);
            size_t bailToFallback = buf.getOffset(); buf.emit32(0);
            size_t fallbackLabel = buf.getOffset();
            for (size_t p : failJumps) {
                buf.patch32(p, static_cast<uint32_t>(fallbackLabel - (p + 4)));
            }
            buf.patch32(bailToFallback, static_cast<uint32_t>(fallbackLabel - (bailToFallback + 4)));
            emitSyncPinnedVars();
            if (node.right != INVALID_NODE) {
                compileStatement(ast, node.right);
            }
        } else if (fastStrideArrayFillLoop) {
            X64Reg lReg = variables[pinnedCounter].reg;
            X64Reg rReg = variables[pinnedLimit].reg;
            VarLocation arrLoc = variables[fastStrideArrName];
            std::vector<size_t> failJumps;
            auto strideJcc = [&](uint8_t opcode) {
                buf.emit8(0x0F); buf.emit8(opcode);
                failJumps.push_back(buf.getOffset()); buf.emit32(0);
            };
            if (fastStrideStepIsLiteral) {
                emitMovImm64(buf, X64Reg::RCX, static_cast<uint64_t>(fastStrideStepValue));
            } else {
                VarLocation stepLoc = variables[fastStrideStepName];
                if (stepLoc.isRegister) emitMovRegReg(X64Reg::RCX, stepLoc.reg);
                else emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RBP, stepLoc.stackOffset);
            }
            bool trustedPackedStride = knownPackedIntArrayVars.count(fastStrideArrName) > 0 &&
                                       knownIntArrayVars.count(fastStrideArrName) > 0;
            bool stepKnownPositive = fastStrideStepIsLiteral
                ? (fastStrideStepValue > 0)
                : (knownPositiveVars.count(fastStrideStepName) > 0 &&
                   knownIntVars.count(fastStrideStepName) > 0);
            if (!stepKnownPositive) {
                emitTestReg64Raw(buf, X64Reg::RCX);
                strideJcc(0x8E);
            }
            emitMovRegReg(X64Reg::RSI, lReg);
            if (knownNonNegVars.count(pinnedCounter) == 0) {
                emitTestReg64Raw(buf, X64Reg::RSI);
                strideJcc(0x88);
            }
            emitMovRegReg(X64Reg::RDX, rReg);
            if (!trustedPackedStride) {
                emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, arrLoc.stackOffset + 8);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, 5);
                strideJcc(0x85);
            }
            if (arrLoc.isRegister) emitMovRegReg(X64Reg::RDI, arrLoc.reg);
            else emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, arrLoc.stackOffset);
            emitTestReg64Raw(buf, X64Reg::RDI);
            strideJcc(0x84);
            size_t notPackedJump = 0;
            if (!trustedPackedStride) {
                emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -24);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, static_cast<int32_t>(0x41525259u));
                strideJcc(0x85);
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RDI, -8);
                emitTestReg64Raw(buf, X64Reg::R8);
                strideJcc(0x88);
                emitCmpRegReg64Raw(buf, X64Reg::RDX, X64Reg::R8);
                strideJcc(0x8F);
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RDI, -16);
                emitCmpRegReg64Raw(buf, X64Reg::RDX, X64Reg::R8);
                strideJcc(0x8F);
                emitCmpRegReg64Raw(buf, X64Reg::RCX, X64Reg::RDX);
                strideJcc(0x8F);
                emitLoadDisp8_32Raw(buf, X64Reg::RAX, X64Reg::RDI, -20);
                emitCmpRegImm32Raw(buf, X64Reg::RAX, 254);
                buf.emit8(0x0F); buf.emit8(0x85);
                notPackedJump = buf.getOffset(); buf.emit32(0);
            } else {
                emitLoadDisp32(buf, X64Reg::R8, X64Reg::RDI, -8);
                emitTestReg64Raw(buf, X64Reg::R8);
                strideJcc(0x88);
                emitCmpRegReg64Raw(buf, X64Reg::RDX, X64Reg::R8);
                strideJcc(0x8F);
                emitCmpRegReg64Raw(buf, X64Reg::RCX, X64Reg::RDX);
                strideJcc(0x8F);
            }
            if (fastStrideLinearFill) {
                X64Reg baseReg = X64Reg::RAX;
                VarLocation baseLoc = variables[fastStrideLinearBase];
                if (baseLoc.isRegister) emitMovRegReg(X64Reg::RAX, baseLoc.reg);
                else emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RBP, baseLoc.stackOffset);
                auto imulRR = [&](X64Reg dst, X64Reg src) {
                    bool dh = static_cast<uint8_t>(dst) >= 8;
                    bool sh = static_cast<uint8_t>(src) >= 8;
                    buf.emit8(0x48 | (dh ? 0x04 : 0) | (sh ? 0x01 : 0));
                    buf.emit8(0x0F); buf.emit8(0xAF);
                    buf.emit8(0xC0 | ((static_cast<uint8_t>(dst) & 7) << 3) |
                                      (static_cast<uint8_t>(src) & 7));
                };
                emitMovRegReg(X64Reg::R9, X64Reg::RSI);
                imulRR(X64Reg::R9, baseReg);
                if (fastStrideLinearAdd != 0) {
                    emitAddRegImm32Raw(buf, X64Reg::R9, static_cast<int32_t>(fastStrideLinearAdd));
                }
                emitMovRegReg(X64Reg::R11, baseReg);
                imulRR(X64Reg::R11, X64Reg::RCX);
                size_t linearLoopStart = buf.getOffset();
                emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::R9);
                emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                emitAddRegReg64Raw(buf, X64Reg::R9, X64Reg::R11);
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8C);
                int32_t linearBack = static_cast<int32_t>(linearLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(linearBack));
                emitMovRegReg(lReg, X64Reg::RSI);
                buf.emit8(0xE9);
                int32_t linearOut = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(linearOut));
                size_t strideFallbackLinear = buf.getOffset();
                for (size_t patch : failJumps) {
                    buf.patch32(patch, static_cast<uint32_t>(strideFallbackLinear - (patch + 4)));
                }
                if (notPackedJump != 0) {
                    buf.patch32(notPackedJump, static_cast<uint32_t>(strideFallbackLinear - (notPackedJump + 4)));
                }
                emitSyncPinnedVars();
                if (node.right != INVALID_NODE) {
                    compileStatement(ast, node.right);
                }
            } else if (fastStrideFillCounter) {
                size_t counterLoopStart = buf.getOffset();
                emitStoreIndexed32Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RSI);
                emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                buf.emit8(0x0F); buf.emit8(0x8C);
                int32_t counterBack = static_cast<int32_t>(counterLoopStart - (buf.getOffset() + 4));
                buf.emit32(static_cast<uint32_t>(counterBack));
                if (!trustedPackedStride) {
                    buf.emit8(0xE9);
                    size_t packedCounterDoneJump = buf.getOffset(); buf.emit32(0);
                    size_t notPackedCounter = buf.getOffset();
                    buf.patch32(notPackedJump, static_cast<uint32_t>(notPackedCounter - (notPackedJump + 4)));
                    emitTestReg64Raw(buf, X64Reg::RAX);
                    strideJcc(0x85);
                    size_t genericCounterStart = buf.getOffset();
                    emitStoreIndexed64Raw(buf, X64Reg::RDI, X64Reg::RSI, X64Reg::RSI);
                    emitAddRegReg64Raw(buf, X64Reg::RSI, X64Reg::RCX);
                    emitCmpRegReg64Raw(buf, X64Reg::RSI, X64Reg::RDX);
                    buf.emit8(0x0F); buf.emit8(0x8C);
                    int32_t genericBack = static_cast<int32_t>(genericCounterStart - (buf.getOffset() + 4));
