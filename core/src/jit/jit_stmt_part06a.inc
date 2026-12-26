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
    bool fastFloatAccum = false;
    uint64_t fastFloatConstBits = 0;
    bool genericBlockUnroll = false;
    bool genericDescending = false;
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
            if (xmmPins.size() == 1 && cond.type == NodeType::BINARY_OP &&
                cond.binaryOp == BinaryOp::LT && node.right != INVALID_NODE) {
                const ASTNode& bodyNode = ast.get(node.right);
                if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                    for (NodeIndex ch : bodyNode.children) {
                        const ASTNode& stmt = ast.get(ch);
                        if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) continue;
                        if (stmt.name != xmmPins.front().name) continue;
                        const ASTNode& rhs = ast.get(stmt.left);
                        if (rhs.type != NodeType::BINARY_OP || rhs.binaryOp != BinaryOp::ADD) continue;
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        if (a.type == NodeType::IDENTIFIER && a.name == stmt.name &&
                            b.type == NodeType::LITERAL_FLOAT) {
                            fastFloatAccum = true;
                            double cv = std::get<double>(b.literal.data);
                            std::memcpy(&fastFloatConstBits, &cv, sizeof(fastFloatConstBits));
                        }
                    }
                }
            }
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

    if (inlineCondition && counterPinned && limitPinned && !loopHasNestedLoops &&
        !disableOptimizations && cond.type == NodeType::BINARY_OP && node.right != INVALID_NODE &&
        (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT)) {
        bool leftIsCounter = cond.left != INVALID_NODE && ast.get(cond.left).type == NodeType::IDENTIFIER &&
            ast.get(cond.left).name == pinnedCounter;
        bool rightIsLimit = cond.right != INVALID_NODE && ast.get(cond.right).type == NodeType::IDENTIFIER &&
            ast.get(cond.right).name == pinnedLimit;
        if (leftIsCounter && rightIsLimit) {
            int delta = 0;
            int counterWrites = 0;
            bool unsupported = false;
            std::function<void(NodeIndex)> scanGeneric = [&](NodeIndex bIdx) {
                if (bIdx == INVALID_NODE || unsupported) return;
                const ASTNode& bn = ast.get(bIdx);
                if (bn.type == NodeType::BREAK_STMT || bn.type == NodeType::CONTINUE_STMT ||
                    bn.type == NodeType::RETURN_STMT || bn.type == NodeType::WHILE_STMT ||
                    bn.type == NodeType::FOR_STMT || bn.type == NodeType::TRY_STMT ||
                    bn.type == NodeType::THROW_STMT || bn.type == NodeType::AWAIT_EXPR ||
                    bn.type == NodeType::CALL) {
                    unsupported = true;
                    return;
                }
                if (bn.type == NodeType::VAR_ASSIGN && bn.name == pinnedCounter) {
                    counterWrites++;
                    int thisDelta = 0;
                    if (bn.left != INVALID_NODE) {
                        const ASTNode& rhs = ast.get(bn.left);
                        if (rhs.type == NodeType::BINARY_OP &&
                            (rhs.binaryOp == BinaryOp::ADD || rhs.binaryOp == BinaryOp::SUB) &&
                            rhs.left != INVALID_NODE && rhs.right != INVALID_NODE) {
                            const ASTNode& a = ast.get(rhs.left);
                            const ASTNode& b = ast.get(rhs.right);
                            auto isOne = [&](const ASTNode& n) {
                                return n.type == NodeType::LITERAL_INT &&
                                       std::get<int64_t>(n.literal.data) == 1;
                            };
                            if (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) {
                                thisDelta = rhs.binaryOp == BinaryOp::ADD ? 1 : -1;
                            }
                        }
                    }
                    delta = thisDelta;
                    return;
                }
                if (bn.left != INVALID_NODE) scanGeneric(bn.left);
                if (bn.right != INVALID_NODE) scanGeneric(bn.right);
                if (bn.extra != INVALID_NODE) scanGeneric(bn.extra);
                for (NodeIndex ch : bn.children) scanGeneric(ch);
            };
            scanGeneric(node.right);
            if (!unsupported && counterWrites == 1 &&
                ((cond.binaryOp == BinaryOp::LT && delta == 1) ||
                 (cond.binaryOp == BinaryOp::GT && delta == -1))) {
                genericBlockUnroll = true;
                genericDescending = delta == -1;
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
