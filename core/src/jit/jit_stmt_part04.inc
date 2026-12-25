    auto pinScore = [&](const std::string& name, int freq) {
        bool container = knownArrayVars.count(name) || knownIntArrayVars.count(name) ||
                         knownMapVars.count(name) || knownStringVars.count(name);
        return freq * (container ? 4 : 1);
    };
    std::vector<std::pair<std::string, int>> sortedVars(varFreq.begin(), varFreq.end());
    std::sort(sortedVars.begin(), sortedVars.end(), [&](const auto& a, const auto& b) {
        int sa = pinScore(a.first, a.second);
        int sb = pinScore(b.first, b.second);
        if (sa != sb) return sa > sb;
        return a.first < b.first;
    });
    
    X64Reg pinRegs[] = {X64Reg::R14, X64Reg::R15, X64Reg::RBX};
    struct PinnedVar { std::string name; VarLocation oldLoc; X64Reg reg; };
    std::vector<PinnedVar> dynamicPins;
    
    if (!loopHasCalls) {
        const size_t maxDynamicPins = loopHasNestedLoops ? 1u : 5u;
        for (const auto& pair : sortedVars) {
            if (dynamicPins.size() >= maxDynamicPins) break;
            const std::string& varName = pair.first;
            if (!variables.count(varName) || variables[varName].isRegister ||
                variables[varName].isXMMRegister || knownFloatVars.count(varName)) {
                continue;
            }
            X64Reg targetReg = findFreePinRegister();
            if (targetReg == X64Reg::RSP) break;
            PinnedVar pv = {varName, variables[varName], targetReg};
            dynamicPins.push_back(pv);

            VarLocation newLoc = pv.oldLoc;
            newLoc.isRegister = true;
            newLoc.reg = targetReg;
            variables[varName] = newLoc;
            regInUse[static_cast<int>(targetReg)] = true;
            regPinned[static_cast<int>(targetReg)] = true;
            emitLoadDisp32(buf, targetReg, X64Reg::RBP, pv.oldLoc.stackOffset);
        }
    }

    // XMM Register Pinning for float variables (only if loop contains no function calls)
    struct XMMPinnedVar { std::string name; VarLocation oldLoc; X64Reg xmmReg; };
    std::vector<XMMPinnedVar> xmmPins;

    if (!loopHasCalls && !loopHasInlinePushCall) {
        for (const auto& pair : sortedVars) {
            const std::string& varName = pair.first;
            if (variables.count(varName) && !variables[varName].isRegister &&
                !variables[varName].isXMMRegister && knownFloatVars.count(varName) > 0) {
                
                X64Reg xmmTarget = X64Reg::XMM0;
                if (!allocateXMMReg(xmmTarget)) break;

                XMMPinnedVar xpv = {varName, variables[varName], xmmTarget};
                xmmPins.push_back(xpv);

                VarLocation newLoc = xpv.oldLoc;
                newLoc.isXMMRegister = true;
                newLoc.isRegister = false;
                newLoc.reg = xmmTarget;
                variables[varName] = newLoc;

                int32_t offset = xpv.oldLoc.stackOffset;
                uint8_t xmmIdx = static_cast<uint8_t>(xmmTarget) - static_cast<uint8_t>(X64Reg::XMM0);

                // movsd xmmN, [rbp + offset]
                buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x10);
                buf.emit8(0x85 | (xmmIdx << 3));
                buf.emit32(static_cast<uint32_t>(offset));
            }
        }
    }

    bool packedFloatCandidate = false;
    std::string packedFloatVarName;
    uint64_t packedFloatConstBits = 0;
    if (counterPinned && limitPinned && !loopHasCalls && !loopHasNestedLoops &&
        !loopHasInlinePushCall && !disableOptimizations && allowFloatReassociation &&
        xmmPins.size() == 1 &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& lc = ast.get(cond.left);
        const ASTNode& rc = ast.get(cond.right);
        const ASTNode& bodyNode = ast.get(node.right);
        bool condShape = lc.type == NodeType::IDENTIFIER && rc.type == NodeType::IDENTIFIER &&
            knownIntVars.count(lc.name) > 0 && knownIntVars.count(rc.name) > 0 &&
            variables.count(lc.name) && variables[lc.name].isRegister &&
            variables.count(rc.name) && variables[rc.name].isRegister;
        if (condShape && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            std::string floatVar;
            bool foundCounter = false;
            bool foundFloat = false;
            uint64_t floatBits = 0;
            for (NodeIndex ch : bodyNode.children) {
                const ASTNode& stmt = ast.get(ch);
                if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) continue;
                const ASTNode& rhs = ast.get(stmt.left);
                if (rhs.type != NodeType::BINARY_OP || rhs.binaryOp != BinaryOp::ADD) continue;
                if (stmt.name == pinnedCounter) {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    auto isOne = [&](const ASTNode& n) {
                        return n.type == NodeType::LITERAL_INT &&
                               std::get<int64_t>(n.literal.data) == 1;
                    };
                    if ((a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                        (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a))) {
                        foundCounter = true;
                    }
                } else {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    if (a.type == NodeType::IDENTIFIER && a.name == stmt.name &&
                        b.type == NodeType::LITERAL_FLOAT && knownFloatVars.count(stmt.name) > 0) {
                        floatVar = stmt.name;
                        double cv = std::get<double>(b.literal.data);
                        std::memcpy(&floatBits, &cv, sizeof(floatBits));
                        foundFloat = true;
                    }
                }
            }
            if (foundCounter && foundFloat && !floatVar.empty() &&
                xmmPins.front().name == floatVar) {
                packedFloatCandidate = true;
                packedFloatVarName = floatVar;
                packedFloatConstBits = floatBits;
            }
        }
    }

    // Float Constant Hoisting - scan loop body for accumulator patterns
    // Detects `var = var + <float_literal>` and hoists the constant to an XMM register
    auto prevHoistedConstants = hoistedFloatConstants;
    hoistedFloatConstants.clear();
    if (!loopHasCalls && !loopHasInlinePushCall && node.right != INVALID_NODE) {
        std::function<void(NodeIndex)> scanConstants = [&](NodeIndex scanIdx) {
            if (scanIdx == INVALID_NODE) return;
            const ASTNode& scanNode = ast.get(scanIdx);
            
            if (scanNode.type == NodeType::VAR_ASSIGN && scanNode.left != INVALID_NODE) {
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

                                // Load constant bits into RAX, then movq xmmN, rax
                                buf.emit8(0x48); buf.emit8(0xB8);
                                buf.emit64(bits);
                                // movq xmmN, rax
                                buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x6E);
                                buf.emit8(0xC0 | (xmmIdx << 3));
                            }
                        }
                    }
                }
            }
            
            // Recurse into block children
            for (NodeIndex child : scanNode.children) {
                scanConstants(child);
            }
            scanConstants(scanNode.left);
            scanConstants(scanNode.right);
        };
        scanConstants(node.right);
    }

    struct PackedFloatState {
        bool active = false;
        std::string varName;
        X64Reg primaryXMM = X64Reg::XMM0;
        X64Reg constXMM = X64Reg::XMM0;
        std::vector<X64Reg> pairs;
    };
    PackedFloatState packedFloat;
    if (packedFloatCandidate) {
        std::string key = nevaarize::formatDecimal(packedFloatConstBits);
        auto hcIt = hoistedFloatConstants.find(key);
        if (hcIt != hoistedFloatConstants.end() && hcIt->second != X64Reg::XMM0) {
            packedFloat.active = true;
            packedFloat.varName = packedFloatVarName;
            packedFloat.primaryXMM = xmmPins.front().xmmReg;
            packedFloat.constXMM = hcIt->second;
            uint8_t cIdx = static_cast<uint8_t>(packedFloat.constXMM) - static_cast<uint8_t>(X64Reg::XMM0);
            // Broadcast scalar constant into both packed lanes.
            buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x6C);
            buf.emit8(0xC0 | (cIdx << 3) | cIdx);
            for (int s = 0; s < 4; ++s) {
                X64Reg pairXMM = X64Reg::XMM0;
                if (!allocateXMMReg(pairXMM)) break;
                packedFloat.pairs.push_back(pairXMM);
                uint8_t pIdx = static_cast<uint8_t>(pairXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0xEF);
                buf.emit8(0xC0 | (pIdx << 3) | pIdx);
            }
            if (packedFloat.pairs.empty()) packedFloat.active = false;
        }
    }

    // Multi-accumulator state for breaking float dependency chains.
    // Must be initialized once before the loop entry; re-zeroing inside the loop loses prior sums.
    struct ShadowAccum { std::string varName; X64Reg primaryXMM; std::vector<X64Reg> shadows; };
    std::vector<ShadowAccum> shadowAccums;
    bool pinnedCondShape = false;
    if (cond.type == NodeType::BINARY_OP &&
        (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT ||
         cond.binaryOp == BinaryOp::LTE || cond.binaryOp == BinaryOp::GTE)) {
        const ASTNode& lc = ast.get(cond.left);
        const ASTNode& rc = ast.get(cond.right);
        pinnedCondShape =
            lc.type == NodeType::IDENTIFIER && rc.type == NodeType::IDENTIFIER &&
            knownIntVars.count(lc.name) > 0 && knownIntVars.count(rc.name) > 0 &&
            variables.count(lc.name) && variables[lc.name].isRegister &&
            variables.count(rc.name) && variables[rc.name].isRegister;
    }
    if (pinnedCondShape && counterPinned && limitPinned && !loopHasNestedLoops &&
        allowFloatReassociation && !packedFloat.active) {
        for (const auto& xpv : xmmPins) {
            if (!isPureAdditiveFloatAccum(ast, node.right, xpv.name)) continue;
            ShadowAccum sa;
            sa.varName = xpv.name;
            sa.primaryXMM = xpv.xmmReg;
            for (int s = 0; s < 4; ++s) {
                X64Reg shadowXMM = X64Reg::XMM0;
                if (!allocateXMMReg(shadowXMM)) break;
                sa.shadows.push_back(shadowXMM);
                uint8_t sIdx = static_cast<uint8_t>(shadowXMM) - static_cast<uint8_t>(X64Reg::XMM0);
                buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x57);
                buf.emit8(0xC0 | (sIdx << 3) | sIdx);
            }
            shadowAccums.push_back(std::move(sa));
        }
    }

    auto selectAccumulatorRegs = [&](int iterationIndex) {
        for (const auto& sa : shadowAccums) {
            auto it = variables.find(sa.varName);
            if (it == variables.end() || !it->second.isXMMRegister) continue;
            size_t chainCount = 1 + sa.shadows.size();
            size_t chain = static_cast<size_t>(iterationIndex) % chainCount;
            it->second.reg = (chain == 0) ? sa.primaryXMM : sa.shadows[chain - 1];
        }
    };

    auto emitSyncPinnedVars = [&]() {
        if (counterPinned) {
            emitStoreDisp32(buf, X64Reg::RBP, oldCounterLoc.stackOffset, counterPinReg);
        }
        if (limitPinned) {
            emitStoreDisp32(buf, X64Reg::RBP, oldLimitLoc.stackOffset, limitPinReg);
        }
        for (const auto& pv : dynamicPins) {
            emitStoreDisp32(buf, X64Reg::RBP, pv.oldLoc.stackOffset, pv.reg);
        }
        for (const auto& xpv : xmmPins) {
            uint8_t xmmIdx = static_cast<uint8_t>(xpv.xmmReg) - static_cast<uint8_t>(X64Reg::XMM0);
            buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x11);
            buf.emit8(0x85 | (xmmIdx << 3));
            buf.emit32(static_cast<uint32_t>(xpv.oldLoc.stackOffset));
        }
    };

    std::function<void()> previousPinnedSync = activePinnedSync;
    activePinnedSync = emitSyncPinnedVars;

    bool fastArrayPushLoop = false;
    bool fastArrayPushExprLoop = false;
    bool fastArrayPushLiteral = false;
    int64_t fastArrayPushLiteralValue = 0;
    bool fastArrayPushFitsI32 = false;
    NodeIndex fastArrayPushArg = INVALID_NODE;
    VarLocation fastPushRecvLoc{};
    std::function<bool(NodeIndex)> exprGuaranteedI32 = [&](NodeIndex rootIdx) -> bool {
        if (rootIdx == INVALID_NODE) return false;
        const ASTNode& en = ast.get(rootIdx);
        if (en.type == NodeType::LITERAL_INT) {
            int64_t v = std::get<int64_t>(en.literal.data);
            return v >= INT32_MIN && v <= INT32_MAX;
        }
        if (en.type == NodeType::BINARY_OP && en.binaryOp == BinaryOp::MOD &&
            en.right != INVALID_NODE) {
            const ASTNode& rhs = ast.get(en.right);
            if (rhs.type == NodeType::LITERAL_INT) {
                int64_t d = std::get<int64_t>(rhs.literal.data);
                return d > 0 && d <= INT32_MAX && isStaticInt(ast, en.left);
            }
        }
        return false;
    };
    auto astContainsCall = [&](NodeIndex rootIdx) {
        if (rootIdx == INVALID_NODE) return false;
        std::vector<NodeIndex> stack{rootIdx};
        while (!stack.empty()) {
            NodeIndex cur = stack.back();
            stack.pop_back();
            if (cur == INVALID_NODE) continue;
            const ASTNode& cn = ast.get(cur);
            if (cn.type == NodeType::CALL) return true;
            if (cn.left != INVALID_NODE) stack.push_back(cn.left);
            if (cn.right != INVALID_NODE) stack.push_back(cn.right);
            if (cn.extra != INVALID_NODE) stack.push_back(cn.extra);
            for (NodeIndex child : cn.children) stack.push_back(child);
        }
        return false;
    };
    if (counterPinned && limitPinned && !loopHasNestedLoops && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        if (condPinnedInts) {
            const ASTNode& bodyNode = ast.get(node.right);
            if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                NodeIndex pushIdx = INVALID_NODE;
                NodeIndex incIdx = INVALID_NODE;
                size_t pushPos = 0;
                size_t incPos = 0;
                for (size_t childPos = 0; childPos < bodyNode.children.size(); ++childPos) {
                    NodeIndex ch = bodyNode.children[childPos];
                    const ASTNode& cn = ast.get(ch);
                    if (cn.type == NodeType::VAR_ASSIGN && cn.name == pinnedCounter) {
                        incIdx = ch;
                        incPos = childPos;
                    } else if (cn.type == NodeType::EXPR_STMT && cn.left != INVALID_NODE) {
                        const ASTNode& maybeCall = ast.get(cn.left);
                        if (maybeCall.type == NodeType::CALL) {
                            pushIdx = ch;
                            pushPos = childPos;
                        }
                    }
                }
                bool incOk = false;
                if (incIdx != INVALID_NODE) {
                    const ASTNode& incNode = ast.get(incIdx);
                    if (incNode.left != INVALID_NODE) {
                        const ASTNode& rhs = ast.get(incNode.left);
                        if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                            const ASTNode& a = ast.get(rhs.left);
                            const ASTNode& b = ast.get(rhs.right);
                            auto isOne = [&](const ASTNode& n) {
                                return n.type == NodeType::LITERAL_INT &&
                                       std::get<int64_t>(n.literal.data) == 1;
                            };
                            incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                    (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                        }
                    }
                }
                if (incOk && pushIdx != INVALID_NODE && pushIdx != incIdx && pushPos < incPos) {
                    const ASTNode& stmtNode = ast.get(pushIdx);
                    const ASTNode& callNode = ast.get(stmtNode.left);
                    if (callNode.left != INVALID_NODE && callNode.children.size() == 1) {
                        const ASTNode& calleeNode = ast.get(callNode.left);
                        if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.name == "push" &&
                            calleeNode.left != INVALID_NODE) {
                            const ASTNode& recvNode = ast.get(calleeNode.left);
                            const ASTNode& argNode = ast.get(callNode.children[0]);
                            if (recvNode.type == NodeType::IDENTIFIER && variables.count(recvNode.name) &&
                                !variables[recvNode.name].isXMMRegister &&
                                recvNode.name != pinnedCounter) {
                                const X64Reg scratchCheck[] = {
                                    X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RDI,
                                    X64Reg::R8, X64Reg::R9, X64Reg::R10
                                };
                                bool scratchFree = true;
                                for (X64Reg r : scratchCheck) {
                                    if (regInUse[static_cast<int>(r)]) {
                                        scratchFree = false;
                                        break;
                                    }
                                }
                                bool canonicalArg = argNode.type == NodeType::IDENTIFIER &&
                                                    argNode.name == pinnedCounter;
                                if (scratchFree && canonicalArg) {
                                    fastArrayPushLoop = true;
                                    fastPushRecvLoc = variables[recvNode.name];
                                } else if (scratchFree && !canonicalArg &&
                                           isStaticInt(ast, callNode.children[0]) &&
                                           !astContainsCall(callNode.children[0])) {
                                    fastArrayPushExprLoop = true;
                                    fastPushRecvLoc = variables[recvNode.name];
                                    fastArrayPushArg = callNode.children[0];
                                    fastArrayPushFitsI32 = exprGuaranteedI32(callNode.children[0]);
                                    if (argNode.type == NodeType::LITERAL_INT) {
                                        int64_t lv = std::get<int64_t>(argNode.literal.data);
                                        if (lv >= INT32_MIN && lv <= INT32_MAX) {
                                            fastArrayPushLiteral = true;
                                            fastArrayPushLiteralValue = lv;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastArraySumLoop = false;
    std::string fastArraySumAccName;
    std::string fastArraySumArrName;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        if (condPinnedInts) {
            const ASTNode& bodyNode = ast.get(node.right);
            if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                const ASTNode& incNode = ast.get(bodyNode.children[1]);
                bool incOk = false;
                if (incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                    incNode.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(incNode.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT &&
                                   std::get<int64_t>(n.literal.data) == 1;
                        };
                        incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                const ASTNode& stmt = ast.get(bodyNode.children[0]);
                if (incOk && stmt.type == NodeType::VAR_ASSIGN && stmt.left != INVALID_NODE &&
                    stmt.name != pinnedCounter &&
                    variables.count(stmt.name) && !variables[stmt.name].isXMMRegister) {
                    const ASTNode& rhs = ast.get(stmt.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        NodeIndex other = INVALID_NODE;
                        const ASTNode& l = ast.get(rhs.left);
                        const ASTNode& r = ast.get(rhs.right);
                        if (l.type == NodeType::IDENTIFIER && l.name == stmt.name) other = rhs.right;
                        else if (r.type == NodeType::IDENTIFIER && r.name == stmt.name) other = rhs.left;
                        if (other != INVALID_NODE && ast.get(other).type == NodeType::INDEX_ACCESS &&
                            ast.get(other).left != INVALID_NODE && ast.get(other).right != INVALID_NODE) {
                            const ASTNode& idxTarget = ast.get(other);
                            const ASTNode& arrNode = ast.get(idxTarget.left);
                            const ASTNode& keyNode = ast.get(idxTarget.right);
                            if (arrNode.type == NodeType::IDENTIFIER && variables.count(arrNode.name) &&
                                !variables[arrNode.name].isXMMRegister &&
                                keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter &&
                                arrNode.name != stmt.name && arrNode.name != pinnedCounter &&
                                arrNode.name != pinnedLimit) {
                                fastArraySumLoop = true;
                                fastArraySumAccName = stmt.name;
                                fastArraySumArrName = arrNode.name;
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastStringSumLoop = false;
    std::string fastStringSumAccName;
    std::string fastStringSumArgName;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        if (condPinnedInts) {
            const ASTNode& bodyNode = ast.get(node.right);
            if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
                const ASTNode& incNode = ast.get(bodyNode.children[1]);
                bool incOk = false;
                if (incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                    incNode.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(incNode.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(rhs.left);
                        const ASTNode& b = ast.get(rhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT &&
                                   std::get<int64_t>(n.literal.data) == 1;
                        };
                        incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                const ASTNode& stmt = ast.get(bodyNode.children[0]);
                if (incOk && stmt.type == NodeType::VAR_ASSIGN && stmt.left != INVALID_NODE &&
                    stmt.name != pinnedCounter && variables.count(stmt.name) &&
                    !variables[stmt.name].isXMMRegister) {
                    const ASTNode& rhs = ast.get(stmt.left);
                    if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                        NodeIndex other = INVALID_NODE;
                        const ASTNode& l = ast.get(rhs.left);
                        const ASTNode& r = ast.get(rhs.right);
                        if (l.type == NodeType::IDENTIFIER && l.name == stmt.name) other = rhs.right;
                        else if (r.type == NodeType::IDENTIFIER && r.name == stmt.name) other = rhs.left;
                        if (other != INVALID_NODE && ast.get(other).type == NodeType::CALL &&
                            ast.get(other).left != INVALID_NODE) {
                            const ASTNode& callNode = ast.get(other);
                            const ASTNode& calleeNode = ast.get(callNode.left);
                            if (calleeNode.type == NodeType::MEMBER_ACCESS &&
                                (calleeNode.name == "charCodeAt" || calleeNode.name == "CharCodeAt") &&
                                calleeNode.left != INVALID_NODE && callNode.children.size() >= 2) {
                                const ASTNode& aliasNode = ast.get(calleeNode.left);
                                const ASTNode& argNameNode = ast.get(callNode.children[0]);
                                const ASTNode& idxNode = ast.get(callNode.children[1]);
                                auto aliasIt = aliasNode.type == NodeType::IDENTIFIER ? stdlibAliases.find(aliasNode.name) : stdlibAliases.end();
                                if (aliasIt != stdlibAliases.end() && aliasIt->second == "string" &&
                                    argNameNode.type == NodeType::IDENTIFIER && variables.count(argNameNode.name) &&
                                    !variables[argNameNode.name].isXMMRegister &&
                                    idxNode.type == NodeType::IDENTIFIER && idxNode.name == pinnedCounter &&
                                    argNameNode.name != stmt.name) {
                                    fastStringSumLoop = true;
                                    fastStringSumAccName = stmt.name;
                                    fastStringSumArgName = argNameNode.name;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastKnapsackLoop = false;
    std::string fastKnapsackArrName;
    std::string fastKnapsackWeightName;
    std::string fastKnapsackValueName;
    std::string fastKnapsackCandName;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !loopHasCalls && !disableOptimizations) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::GT &&
            cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit;
        const ASTNode& bodyNode = node.right != INVALID_NODE ? ast.get(node.right) : ASTNode();
        if (condPinnedInts && node.right != INVALID_NODE &&
            bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 3) {
            const ASTNode& candStmt = ast.get(bodyNode.children[0]);
            const ASTNode& ifStmt = ast.get(bodyNode.children[1]);
            const ASTNode& decStmt = ast.get(bodyNode.children[2]);
            bool candOk = false;
            std::string dpName, weightName, valueName, candName;
            if (candStmt.type == NodeType::VAR_ASSIGN && candStmt.left != INVALID_NODE && !candStmt.name.empty()) {
                candName = candStmt.name;
                const ASTNode& rhs = ast.get(candStmt.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD &&
                    rhs.left != INVALID_NODE && rhs.right != INVALID_NODE) {
                    NodeIndex idxExpr = INVALID_NODE;
                    std::string valName;
                    const ASTNode& l = ast.get(rhs.left);
                    const ASTNode& r = ast.get(rhs.right);
                    if (l.type == NodeType::INDEX_ACCESS && r.type == NodeType::IDENTIFIER) {
                        idxExpr = rhs.left; valName = r.name;
                    } else if (r.type == NodeType::INDEX_ACCESS && l.type == NodeType::IDENTIFIER) {
                        idxExpr = rhs.right; valName = l.name;
                    }
                    if (idxExpr != INVALID_NODE) {
                        const ASTNode& idxNode = ast.get(idxExpr);
                        if (idxNode.left != INVALID_NODE && idxNode.right != INVALID_NODE) {
                            const ASTNode& arrNode = ast.get(idxNode.left);
                            const ASTNode& subNode = ast.get(idxNode.right);
                            if (arrNode.type == NodeType::IDENTIFIER &&
                                subNode.type == NodeType::BINARY_OP && subNode.binaryOp == BinaryOp::SUB &&
                                subNode.left != INVALID_NODE && subNode.right != INVALID_NODE) {
                                const ASTNode& sl = ast.get(subNode.left);
                                const ASTNode& sr = ast.get(subNode.right);
                                if (sl.type == NodeType::IDENTIFIER && sl.name == pinnedCounter &&
                                    sr.type == NodeType::IDENTIFIER && variables.count(sr.name) &&
                                    variables.count(valName) && variables.count(arrNode.name) &&
                                    knownIntArrayVars.count(arrNode.name) > 0 &&
                                    candName != arrNode.name && candName != pinnedCounter &&
                                    candName != pinnedLimit) {
                                    dpName = arrNode.name;
                                    weightName = sr.name;
                                    valueName = valName;
                                    candOk = true;
                                }
                            }
                        }
                    }
                }
            }
            bool ifOk = false;
            if (candOk && ifStmt.type == NodeType::IF_STMT && ifStmt.left != INVALID_NODE &&
                ifStmt.right != INVALID_NODE && ifStmt.extra == INVALID_NODE) {
                const ASTNode& condNode = ast.get(ifStmt.left);
                if (condNode.type == NodeType::BINARY_OP && condNode.binaryOp == BinaryOp::GT &&
                    condNode.left != INVALID_NODE && condNode.right != INVALID_NODE) {
                    const ASTNode& gl = ast.get(condNode.left);
                    const ASTNode& gr = ast.get(condNode.right);
                    bool condShape = false;
                    if (gl.type == NodeType::IDENTIFIER && gl.name == candName &&
                        gr.type == NodeType::INDEX_ACCESS && gr.left != INVALID_NODE && gr.right != INVALID_NODE) {
                        const ASTNode& arrNode = ast.get(gr.left);
                        const ASTNode& keyNode = ast.get(gr.right);
                        condShape = arrNode.type == NodeType::IDENTIFIER && arrNode.name == dpName &&
                            keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter;
                    } else if (gr.type == NodeType::IDENTIFIER && gr.name == candName &&
                               gl.type == NodeType::INDEX_ACCESS && gl.left != INVALID_NODE && gl.right != INVALID_NODE) {
                        const ASTNode& arrNode = ast.get(gl.left);
                        const ASTNode& keyNode = ast.get(gl.right);
                        condShape = arrNode.type == NodeType::IDENTIFIER && arrNode.name == dpName &&
                            keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter;
                    }
                    if (condShape) {
                        NodeIndex thenIdx = ifStmt.right;
                        const ASTNode* thenPtr = &ast.get(thenIdx);
                        if (thenPtr->type == NodeType::BLOCK) {
                            if (thenPtr->children.size() != 1) thenPtr = nullptr;
                            else thenPtr = &ast.get(thenPtr->children[0]);
                        }
                        if (thenPtr && thenPtr->type == NodeType::INDEX_ASSIGN && thenPtr->left != INVALID_NODE &&
                            thenPtr->right != INVALID_NODE && thenPtr->extra != INVALID_NODE) {
                            const ASTNode& tarr = ast.get(thenPtr->left);
                            const ASTNode& tkey = ast.get(thenPtr->right);
                            const ASTNode& tval = ast.get(thenPtr->extra);
                            ifOk = tarr.type == NodeType::IDENTIFIER && tarr.name == dpName &&
                                tkey.type == NodeType::IDENTIFIER && tkey.name == pinnedCounter &&
                                tval.type == NodeType::IDENTIFIER && tval.name == candName;
                        }
                    }
                }
            }
            bool decOk = false;
            if (ifOk && decStmt.type == NodeType::VAR_ASSIGN && decStmt.name == pinnedCounter &&
                decStmt.left != INVALID_NODE) {
                const ASTNode& rhs = ast.get(decStmt.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::SUB &&
                    rhs.left != INVALID_NODE && rhs.right != INVALID_NODE) {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    if (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter &&
                        b.type == NodeType::LITERAL_INT && std::get<int64_t>(b.literal.data) == 1) {
                        decOk = true;
                    }
                }
            }
            if (decOk) {
                fastKnapsackLoop = true;
                fastKnapsackArrName = dpName;
                fastKnapsackWeightName = weightName;
                fastKnapsackValueName = valueName;
                fastKnapsackCandName = candName;
            }
        }
    }

