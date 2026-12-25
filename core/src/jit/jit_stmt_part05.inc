    bool fastStencil3Loop = false;
    std::string fastStencilSrcName;
    std::string fastStencilDstName;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            const ASTNode& storeNode = ast.get(bodyNode.children[0]);
            const ASTNode& incNode = ast.get(bodyNode.children[1]);
            bool incOk = false;
            if (incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                incNode.left != INVALID_NODE) {
                const ASTNode& rhs = ast.get(incNode.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD &&
                    rhs.left != INVALID_NODE && rhs.right != INVALID_NODE) {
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
            if (incOk && storeNode.type == NodeType::INDEX_ASSIGN &&
                storeNode.left != INVALID_NODE && storeNode.right != INVALID_NODE &&
                storeNode.extra != INVALID_NODE) {
                const ASTNode& dstNode = ast.get(storeNode.left);
                const ASTNode& keyNode = ast.get(storeNode.right);
                if (dstNode.type == NodeType::IDENTIFIER && variables.count(dstNode.name) &&
                    !variables[dstNode.name].isXMMRegister &&
                    knownIntArrayVars.count(dstNode.name) > 0 &&
                    keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter) {
                    struct StencilTerm { std::string arr; int offset; };
                    std::vector<StencilTerm> terms;
                    bool parseOk = true;
                    std::function<void(NodeIndex)> collectTerms = [&](NodeIndex idx) {
                        if (!parseOk || idx == INVALID_NODE) { parseOk = false; return; }
                        const ASTNode& n = ast.get(idx);
                        if (n.type == NodeType::BINARY_OP && n.binaryOp == BinaryOp::ADD) {
                            collectTerms(n.left);
                            collectTerms(n.right);
                            return;
                        }
                        if (n.type != NodeType::INDEX_ACCESS || n.left == INVALID_NODE || n.right == INVALID_NODE) {
                            parseOk = false;
                            return;
                        }
                        const ASTNode& arrNode = ast.get(n.left);
                        if (arrNode.type != NodeType::IDENTIFIER) { parseOk = false; return; }
                        const ASTNode& offNode = ast.get(n.right);
                        int off = 99;
                        if (offNode.type == NodeType::IDENTIFIER && offNode.name == pinnedCounter) {
                            off = 0;
                        } else if (offNode.type == NodeType::BINARY_OP &&
                                   (offNode.binaryOp == BinaryOp::ADD || offNode.binaryOp == BinaryOp::SUB) &&
                                   offNode.left != INVALID_NODE && offNode.right != INVALID_NODE) {
                            const ASTNode& l = ast.get(offNode.left);
                            const ASTNode& r = ast.get(offNode.right);
                            if (l.type == NodeType::IDENTIFIER && l.name == pinnedCounter &&
                                r.type == NodeType::LITERAL_INT) {
                                int64_t v = std::get<int64_t>(r.literal.data);
                                off = offNode.binaryOp == BinaryOp::ADD ? static_cast<int>(v) : -static_cast<int>(v);
                            } else if (offNode.binaryOp == BinaryOp::ADD &&
                                       r.type == NodeType::IDENTIFIER && r.name == pinnedCounter &&
                                       l.type == NodeType::LITERAL_INT) {
                                off = static_cast<int>(std::get<int64_t>(l.literal.data));
                            }
                        }
                        if (off != -1 && off != 0 && off != 1) { parseOk = false; return; }
                        terms.push_back({arrNode.name, off});
                    };
                    collectTerms(storeNode.extra);
                    if (parseOk && terms.size() == 3 && terms[0].arr == terms[1].arr &&
                        terms[1].arr == terms[2].arr && terms[0].arr != dstNode.name) {
                        const std::string& srcName = terms[0].arr;
                        if (variables.count(srcName) && !variables[srcName].isXMMRegister &&
                            knownIntArrayVars.count(srcName) > 0) {
                            int mask = 0;
                            bool offsOk = true;
                            for (const auto& t : terms) {
                                int bit = t.offset + 1;
                                if (mask & (1 << bit)) { offsOk = false; break; }
                                mask |= (1 << bit);
                            }
                            if (offsOk && mask == 7) {
                                fastStencil3Loop = true;
                                fastStencilSrcName = srcName;
                                fastStencilDstName = dstNode.name;
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastStrideArrayFillLoop = false;
    std::string fastStrideArrName;
    std::string fastStrideStepName;
    bool fastStrideStepIsLiteral = false;
    bool fastStrideFillCounter = false;
    bool fastStrideLinearFill = false;
    std::string fastStrideLinearBase;
    int64_t fastStrideLinearAdd = 0;
    int64_t fastStrideStepValue = 0;
    int64_t fastStrideFillValue = 0;
    if (counterPinned && limitPinned && !loopHasCalls && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            const ASTNode& storeNode = ast.get(bodyNode.children[0]);
            const ASTNode& incNode = ast.get(bodyNode.children[1]);
            if (storeNode.type == NodeType::INDEX_ASSIGN && storeNode.left != INVALID_NODE &&
                storeNode.right != INVALID_NODE && storeNode.extra != INVALID_NODE &&
                incNode.type == NodeType::VAR_ASSIGN && incNode.name == pinnedCounter &&
                incNode.left != INVALID_NODE) {
                const ASTNode& arrNode = ast.get(storeNode.left);
                const ASTNode& keyNode = ast.get(storeNode.right);
                const ASTNode& valNode = ast.get(storeNode.extra);
                const ASTNode& incRhs = ast.get(incNode.left);
                if (arrNode.type == NodeType::IDENTIFIER && variables.count(arrNode.name) &&
                    !variables[arrNode.name].isXMMRegister &&
                    knownArrayVars.count(arrNode.name) > 0 &&
                    keyNode.type == NodeType::IDENTIFIER && keyNode.name == pinnedCounter &&
                    incRhs.type == NodeType::BINARY_OP && incRhs.binaryOp == BinaryOp::ADD &&
                    incRhs.left != INVALID_NODE && incRhs.right != INVALID_NODE) {
                    bool counterMode = valNode.type == NodeType::IDENTIFIER && valNode.name == pinnedCounter &&
                        knownIntArrayVars.count(arrNode.name) > 0;
                    bool linearMode = false;
                    std::string linearBase;
                    int64_t linearAdd = 0;
                    if (valNode.type == NodeType::BINARY_OP && valNode.binaryOp == BinaryOp::ADD &&
                        valNode.left != INVALID_NODE && valNode.right != INVALID_NODE &&
                        ast.get(valNode.left).type == NodeType::BINARY_OP &&
                        ast.get(valNode.left).binaryOp == BinaryOp::MUL &&
                        ast.get(valNode.right).type == NodeType::LITERAL_INT) {
                        const ASTNode& mulNode = ast.get(valNode.left);
                        if (mulNode.left != INVALID_NODE && mulNode.right != INVALID_NODE) {
                            const ASTNode& ml = ast.get(mulNode.left);
                            const ASTNode& mr = ast.get(mulNode.right);
                            const ASTNode* baseNode = nullptr;
                            bool jLeft = ml.type == NodeType::IDENTIFIER && ml.name == pinnedCounter;
                            bool jRight = mr.type == NodeType::IDENTIFIER && mr.name == pinnedCounter;
                            if (jLeft && mr.type == NodeType::IDENTIFIER && knownIntVars.count(mr.name) > 0)
                                baseNode = &mr;
                            else if (jRight && ml.type == NodeType::IDENTIFIER && knownIntVars.count(ml.name) > 0)
                                baseNode = &ml;
                            if (baseNode) {
                                linearMode = true;
                                linearBase = baseNode->name;
                                linearAdd = std::get<int64_t>(ast.get(valNode.right).literal.data);
                            }
                        }
                    }
                    bool fillLiteral = valNode.type == NodeType::LITERAL_INT;
                    int64_t fillVal = fillLiteral ? std::get<int64_t>(valNode.literal.data) : 1;
                    if (linearMode || counterMode || (fillLiteral && fillVal >= INT32_MIN && fillVal <= INT32_MAX)) {
                        const ASTNode& a = ast.get(incRhs.left);
                        const ASTNode& b = ast.get(incRhs.right);
                        NodeIndex stepIdx = INVALID_NODE;
                        if (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter) stepIdx = incRhs.right;
                        else if (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter) stepIdx = incRhs.left;
                        if (stepIdx != INVALID_NODE) {
                            const ASTNode& stepNode = ast.get(stepIdx);
                            bool ok = false;
                            if (stepNode.type == NodeType::LITERAL_INT) {
                                fastStrideStepIsLiteral = true;
                                fastStrideStepValue = std::get<int64_t>(stepNode.literal.data);
                                ok = fastStrideStepValue > 0;
                            } else if (stepNode.type == NodeType::IDENTIFIER &&
                                       variables.count(stepNode.name) &&
                                       knownIntVars.count(stepNode.name) > 0 &&
                                       !variables[stepNode.name].isXMMRegister &&
                                       stepNode.name != pinnedCounter &&
                                       stepNode.name != pinnedLimit) {
                                fastStrideStepName = stepNode.name;
                                ok = true;
                            }
                            if (ok) {
                                fastStrideArrayFillLoop = true;
                                fastStrideArrName = arrNode.name;
                                fastStrideFillValue = fillVal;
                                fastStrideFillCounter = counterMode;
                                fastStrideLinearFill = linearMode;
                                fastStrideLinearBase = linearBase;
                                fastStrideLinearAdd = linearAdd;
                            }
                        }
                    }
                }
            }
        }
    }

    bool fastStringHashLoop = false;
    std::string fastStringHashAccName;
    std::string fastStringHashStrName;
    int64_t fastStringHashBase = 0;
    int64_t fastStringHashMod = 0;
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
                    stmt.name != pinnedCounter && stmt.name != pinnedLimit &&
                    variables.count(stmt.name) && !variables[stmt.name].isXMMRegister) {
                    const ASTNode& modNode = ast.get(stmt.left);
                    if (modNode.type == NodeType::BINARY_OP && modNode.binaryOp == BinaryOp::MOD &&
                        modNode.right != INVALID_NODE && modNode.left != INVALID_NODE) {
                        const ASTNode& modLit = ast.get(modNode.right);
                        const ASTNode& addNode = ast.get(modNode.left);
                        if (modLit.type == NodeType::LITERAL_INT &&
                            addNode.type == NodeType::BINARY_OP && addNode.binaryOp == BinaryOp::ADD &&
                            addNode.left != INVALID_NODE && addNode.right != INVALID_NODE) {
                            int64_t modVal = std::get<int64_t>(modLit.literal.data);
                            int64_t baseVal = 0;
                            NodeIndex callIdx = INVALID_NODE;
                            const ASTNode& al = ast.get(addNode.left);
                            const ASTNode& ar = ast.get(addNode.right);
                            if (al.type == NodeType::BINARY_OP && al.binaryOp == BinaryOp::MUL &&
                                al.left != INVALID_NODE && al.right != INVALID_NODE &&
                                ar.type == NodeType::CALL) {
                                const ASTNode& ml = ast.get(al.left);
                                const ASTNode& mr = ast.get(al.right);
                                if (ml.type == NodeType::IDENTIFIER && ml.name == stmt.name &&
                                    mr.type == NodeType::LITERAL_INT) {
                                    baseVal = std::get<int64_t>(mr.literal.data);
                                    callIdx = addNode.right;
                                }
                            }
                            if (callIdx != INVALID_NODE && baseVal >= 0 && baseVal <= 2147483647LL &&
                                modVal > 0 && modVal <= 2147483647LL) {
                                const ASTNode& callNode = ast.get(callIdx);
                                if (callNode.left != INVALID_NODE && callNode.children.size() >= 2) {
                                    const ASTNode& calleeNode = ast.get(callNode.left);
                                    if (calleeNode.type == NodeType::MEMBER_ACCESS &&
                                        (calleeNode.name == "charCodeAt" || calleeNode.name == "CharCodeAt") &&
                                        calleeNode.left != INVALID_NODE) {
                                        const ASTNode& aliasNode = ast.get(calleeNode.left);
                                        const ASTNode& argNameNode = ast.get(callNode.children[0]);
                                        const ASTNode& idxNode = ast.get(callNode.children[1]);
                                        auto aliasIt = aliasNode.type == NodeType::IDENTIFIER
                                            ? stdlibAliases.find(aliasNode.name) : stdlibAliases.end();
                                        if (aliasIt != stdlibAliases.end() && aliasIt->second == "string" &&
                                            argNameNode.type == NodeType::IDENTIFIER && variables.count(argNameNode.name) &&
                                            !variables[argNameNode.name].isXMMRegister &&
                                            idxNode.type == NodeType::IDENTIFIER && idxNode.name == pinnedCounter &&
                                            argNameNode.name != stmt.name &&
                                            argNameNode.name != pinnedCounter &&
                                            argNameNode.name != pinnedLimit) {
                                            fastStringHashLoop = true;
                                            fastStringHashAccName = stmt.name;
                                            fastStringHashStrName = argNameNode.name;
                                            fastStringHashBase = baseVal;
                                            fastStringHashMod = modVal;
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

    bool fastStructLoop = false;
    std::string fastStructObjName;
    std::string fastStructXName;
    VarLocation fastStructObjLoc{};
    VarLocation fastStructXLoc{};
    int32_t fastStructFieldOffset = 0;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !disableOptimizations &&
        cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 3) {
            const ASTNode& n0 = ast.get(bodyNode.children[0]);
            const ASTNode& n1 = ast.get(bodyNode.children[1]);
            const ASTNode& n2 = ast.get(bodyNode.children[2]);
            bool shapeOk = n0.type == NodeType::MEMBER_ASSIGN && n0.left != INVALID_NODE &&
                n0.right != INVALID_NODE && n1.type == NodeType::VAR_ASSIGN && n1.left != INVALID_NODE &&
                n2.type == NodeType::VAR_ASSIGN && n2.name == pinnedCounter && n2.left != INVALID_NODE;
            if (shapeOk) {
                const ASTNode& objNode = ast.get(n0.left);
                const ASTNode& rhsNode = ast.get(n0.right);
                const ASTNode& readNode = ast.get(n1.left);
                bool rhsIsCounter = rhsNode.type == NodeType::IDENTIFIER && rhsNode.name == pinnedCounter;
                bool readShape = readNode.type == NodeType::MEMBER_ACCESS && readNode.left != INVALID_NODE &&
                    readNode.name == n0.name;
                bool readObjOk = false;
                if (readShape) {
                    const ASTNode& readObj = ast.get(readNode.left);
                    readObjOk = readObj.type == NodeType::IDENTIFIER && objNode.type == NodeType::IDENTIFIER &&
                        readObj.name == objNode.name;
                }
                bool incOk = false;
                if (n2.left != INVALID_NODE) {
                    const ASTNode& incRhs = ast.get(n2.left);
                    if (incRhs.type == NodeType::BINARY_OP && incRhs.binaryOp == BinaryOp::ADD) {
                        const ASTNode& a = ast.get(incRhs.left);
                        const ASTNode& b = ast.get(incRhs.right);
                        auto isOne = [&](const ASTNode& n) {
                            return n.type == NodeType::LITERAL_INT &&
                                   std::get<int64_t>(n.literal.data) == 1;
                        };
                        incOk = (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                                (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
                    }
                }
                if (objNode.type == NodeType::IDENTIFIER && rhsIsCounter && readObjOk && incOk &&
                    n1.name != pinnedCounter && n1.name != n0.name && n1.name != objNode.name &&
                    variables.count(objNode.name) && !variables[objNode.name].isXMMRegister) {
                    std::unordered_set<int32_t> distinctIndices;
                    int32_t uniqueFieldIdx = -1;
                    for (const auto& [name, info] : structs) {
                        for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                            if (info.fieldNames[i] == n0.name) {
                                distinctIndices.insert(static_cast<int32_t>(i));
                                uniqueFieldIdx = static_cast<int32_t>(i);
                                break;
                            }
                        }
                    }
                    bool xKnown = variables.count(n1.name) > 0;
                    bool xVisibleGlobal = isVisibleGlobal(n1.name);
            bool scratchFree = !regInUse[static_cast<int>(X64Reg::RAX)] &&
                                       !regInUse[static_cast<int>(X64Reg::RCX)] &&
                                       !regInUse[static_cast<int>(X64Reg::RDX)] &&
                                       !regInUse[static_cast<int>(X64Reg::RDI)];
                    if (distinctIndices.size() == 1 && uniqueFieldIdx >= 0 && scratchFree &&
                        (xKnown || !xVisibleGlobal)) {
                        if (!xKnown) {
                            VarLocation loc;
                            loc.stackOffset = allocateStackSlot();
                            loc.isRegister = false;
                            variables[n1.name] = loc;
                        }
                        fastStructLoop = true;
                        fastStructObjName = objNode.name;
                        fastStructXName = n1.name;
                        fastStructObjLoc = variables[objNode.name];
                        fastStructXLoc = variables[n1.name];
                        fastStructFieldOffset = uniqueFieldIdx * 16;
                    }
                }
            }
        }
    }

    bool fastIntAccumLoop = false;
    std::string fastIntAccumName;
    bool fastIntAccumMasked = false;
    uint64_t fastIntAccumMask = 0;
    bool fastStructAccumLoop = false;
    std::string fastStructAccumObjName;
    std::string fastStructAccumTotalName;
    VarLocation fastStructAccumObjLoc{};
    VarLocation fastStructAccumTotalLoc{};
    int32_t fastStructAccumFieldOffset = 0;
    int64_t fastStructAccumMul = 1;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !loopHasCalls &&
        !disableOptimizations && cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        auto counterIncrement = [&](NodeIndex idx) -> bool {
            const ASTNode& inc = ast.get(idx);
            if (inc.type != NodeType::VAR_ASSIGN || inc.name != pinnedCounter || inc.left == INVALID_NODE) {
                return false;
            }
            const ASTNode& rhs = ast.get(inc.left);
            if (rhs.type != NodeType::BINARY_OP || rhs.binaryOp != BinaryOp::ADD) return false;
            const ASTNode& a = ast.get(rhs.left);
            const ASTNode& b = ast.get(rhs.right);
            auto isOne = [&](const ASTNode& n) {
                return n.type == NodeType::LITERAL_INT && std::get<int64_t>(n.literal.data) == 1;
            };
            return (a.type == NodeType::IDENTIFIER && a.name == pinnedCounter && isOne(b)) ||
                   (b.type == NodeType::IDENTIFIER && b.name == pinnedCounter && isOne(a));
        };
        const ASTNode& bodyNode = ast.get(node.right);
        if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2 &&
            counterIncrement(bodyNode.children[1])) {
            const ASTNode& assignNode = ast.get(bodyNode.children[0]);
            if (assignNode.type == NodeType::VAR_ASSIGN && assignNode.left != INVALID_NODE &&
                assignNode.name != pinnedCounter && assignNode.name != pinnedLimit &&
                variables.count(assignNode.name) && variables[assignNode.name].isRegister &&
                !variables[assignNode.name].isXMMRegister && knownIntVars.count(assignNode.name) > 0) {
                const ASTNode& rhs = ast.get(assignNode.left);
                if (rhs.type == NodeType::BINARY_OP && rhs.binaryOp == BinaryOp::ADD) {
                    const ASTNode& l = ast.get(rhs.left);
                    const ASTNode& r = ast.get(rhs.right);
                    NodeIndex other = INVALID_NODE;
                    if (l.type == NodeType::IDENTIFIER && l.name == assignNode.name) other = rhs.right;
                    else if (r.type == NodeType::IDENTIFIER && r.name == assignNode.name) other = rhs.left;
                    if (other != INVALID_NODE) {
                        const ASTNode& otherNode = ast.get(other);
                        if (otherNode.type == NodeType::IDENTIFIER && otherNode.name == pinnedCounter) {
                            fastIntAccumLoop = true;
                            fastIntAccumName = assignNode.name;
                            fastIntAccumMasked = false;
                        } else if (otherNode.type == NodeType::BINARY_OP &&
                                   otherNode.binaryOp == BinaryOp::BIT_AND &&
                                   otherNode.left != INVALID_NODE && otherNode.right != INVALID_NODE) {
                            const ASTNode& al = ast.get(otherNode.left);
                            const ASTNode& ar = ast.get(otherNode.right);
                            bool leftCounter = al.type == NodeType::IDENTIFIER && al.name == pinnedCounter &&
                                               ar.type == NodeType::LITERAL_INT;
                            bool rightCounter = ar.type == NodeType::IDENTIFIER && ar.name == pinnedCounter &&
                                                al.type == NodeType::LITERAL_INT;
                            if (leftCounter || rightCounter) {
                                int64_t mask = std::get<int64_t>(
                                    (leftCounter ? ar : al).literal.data);
                                if (mask >= 0 && mask <= 0x7fffffffLL) {
                                    fastIntAccumLoop = true;
                                    fastIntAccumName = assignNode.name;
                                    fastIntAccumMasked = true;
                                    fastIntAccumMask = static_cast<uint64_t>(mask);
                                }
                            }
                        }
                    }
                }
            }
        } else if (bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 3 &&
                   counterIncrement(bodyNode.children[2])) {
            const ASTNode& memberWrite = ast.get(bodyNode.children[0]);
            const ASTNode& totalAssign = ast.get(bodyNode.children[1]);
            if (memberWrite.type == NodeType::MEMBER_ASSIGN && memberWrite.left != INVALID_NODE &&
                memberWrite.right != INVALID_NODE && totalAssign.type == NodeType::VAR_ASSIGN &&
                totalAssign.left != INVALID_NODE && totalAssign.name != pinnedCounter &&
                totalAssign.name != pinnedLimit &&
                variables.count(totalAssign.name) && variables[totalAssign.name].isRegister &&
                !variables[totalAssign.name].isXMMRegister) {
                const ASTNode& objNode = ast.get(memberWrite.left);
                const ASTNode& valueNode = ast.get(memberWrite.right);
                bool valueOk = false;
                int64_t mul = 1;
                if (valueNode.type == NodeType::IDENTIFIER && valueNode.name == pinnedCounter) {
                    valueOk = true;
                } else if (valueNode.type == NodeType::BINARY_OP &&
                           valueNode.binaryOp == BinaryOp::MUL &&
                           valueNode.left != INVALID_NODE && valueNode.right != INVALID_NODE) {
                    const ASTNode& ml = ast.get(valueNode.left);
                    const ASTNode& mr = ast.get(valueNode.right);
                    bool leftCounter = ml.type == NodeType::IDENTIFIER && ml.name == pinnedCounter &&
                                       mr.type == NodeType::LITERAL_INT;
                    bool rightCounter = mr.type == NodeType::IDENTIFIER && mr.name == pinnedCounter &&
                                        ml.type == NodeType::LITERAL_INT;
                    if (leftCounter || rightCounter) {
                        int64_t m = std::get<int64_t>((leftCounter ? mr : ml).literal.data);
                        if (m >= -2147483648LL && m <= 2147483647LL) {
                            valueOk = true;
                            mul = m;
                        }
                    }
                }
                const ASTNode& totalRhs = ast.get(totalAssign.left);
                bool totalOk = false;
                if (totalRhs.type == NodeType::BINARY_OP && totalRhs.binaryOp == BinaryOp::ADD &&
                    totalRhs.left != INVALID_NODE && totalRhs.right != INVALID_NODE) {
                    const ASTNode& tl = ast.get(totalRhs.left);
                    const ASTNode& tr = ast.get(totalRhs.right);
                    auto isRead = [&](const ASTNode& n) -> bool {
                        if (n.type != NodeType::MEMBER_ACCESS || n.left == INVALID_NODE ||
                            n.name != memberWrite.name) return false;
                        const ASTNode& ro = ast.get(n.left);
                        return ro.type == NodeType::IDENTIFIER && objNode.type == NodeType::IDENTIFIER &&
                               ro.name == objNode.name;
                    };
                    totalOk = (tl.type == NodeType::IDENTIFIER && tl.name == totalAssign.name && isRead(tr)) ||
                              (tr.type == NodeType::IDENTIFIER && tr.name == totalAssign.name && isRead(tl));
                }
                if (valueOk && totalOk && objNode.type == NodeType::IDENTIFIER &&
                    objNode.name != pinnedCounter && objNode.name != pinnedLimit &&
                    objNode.name != totalAssign.name && variables.count(objNode.name) &&
                    variables[objNode.name].isRegister && !variables[objNode.name].isXMMRegister) {
                    std::unordered_set<int32_t> distinctIndices;
                    int32_t uniqueFieldIdx = -1;
                    for (const auto& [name, info] : structs) {
                        for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                            if (info.fieldNames[i] == memberWrite.name) {
                                distinctIndices.insert(static_cast<int32_t>(i));
                                uniqueFieldIdx = static_cast<int32_t>(i);
                                break;
                            }
                        }
                    }
                    if (distinctIndices.size() == 1 && uniqueFieldIdx >= 0) {
                        fastStructAccumLoop = true;
                        fastStructAccumObjName = objNode.name;
                        fastStructAccumTotalName = totalAssign.name;
                        fastStructAccumObjLoc = variables[objNode.name];
                        fastStructAccumTotalLoc = variables[totalAssign.name];
                        fastStructAccumFieldOffset = uniqueFieldIdx * 16;
                        fastStructAccumMul = mul;
                    }
                }
            }
        }
    }

    bool fastStringAppendLoop = false;
    std::string fastStringVarName;
    VarLocation fastStringLoc{};
    uint8_t fastStringChar = 0;
    int32_t fastStringFlagSlot = 0;
    int32_t fastStringPatternSlot = 0;
    bool fastGenericAppendLoop = false;
    std::string fastGenericVarName;
    VarLocation fastGenericLoc{};
    NodeIndex fastGenericRhs = INVALID_NODE;
    int32_t fastGenericFlagSlot = 0;
    if (counterPinned && limitPinned && !loopHasNestedLoops && !loopHasCalls &&
        !disableOptimizations && cond.type == NodeType::BINARY_OP && cond.binaryOp == BinaryOp::LT &&
        node.right != INVALID_NODE) {
        const ASTNode& cl = ast.get(cond.left);
        const ASTNode& cr = ast.get(cond.right);
        bool condPinnedInts = cl.type == NodeType::IDENTIFIER && cr.type == NodeType::IDENTIFIER &&
            cl.name == pinnedCounter && cr.name == pinnedLimit &&
            variables.count(cl.name) && variables[cl.name].isRegister &&
            variables.count(cr.name) && variables[cr.name].isRegister;
        const ASTNode& bodyNode = ast.get(node.right);
        if (condPinnedInts && bodyNode.type == NodeType::BLOCK && bodyNode.children.size() == 2) {
            bool foundCounter = false;
            bool foundSingle = false;
            bool foundGeneric = false;
            bool genericReadsCounter = false;
            size_t counterPos = 0;
            size_t genericPos = 0;
            std::string strVar;
            uint8_t strChar = 0;
            std::string genericVar;
            NodeIndex genericRhsIdx = INVALID_NODE;
            for (size_t childPos = 0; childPos < bodyNode.children.size(); ++childPos) {
                NodeIndex ch = bodyNode.children[childPos];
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
                        counterPos = childPos;
                    }
                } else {
                    const ASTNode& a = ast.get(rhs.left);
                    const ASTNode& b = ast.get(rhs.right);
                    if (a.type == NodeType::IDENTIFIER && a.name == stmt.name) {
                        if (b.type == NodeType::LITERAL_STRING) {
                            const std::string& lit = std::get<std::string>(b.literal.data);
                            if (lit.size() == 1) {
                                strVar = stmt.name;
                                strChar = static_cast<uint8_t>(lit[0]);
                                foundSingle = true;
                            } else {
                                genericVar = stmt.name;
                                genericRhsIdx = rhs.right;
                                genericReadsCounter = astNodeReferencesName(ast, rhs.right, pinnedCounter);
                                genericPos = childPos;
                                foundGeneric = true;
                            }
                        } else if (!astNodeReferencesName(ast, rhs.right, stmt.name)) {
                            genericVar = stmt.name;
                            genericRhsIdx = rhs.right;
                            genericReadsCounter = astNodeReferencesName(ast, rhs.right, pinnedCounter);
                            genericPos = childPos;
                            foundGeneric = true;
                        }
                    }
                }
            }
            bool scratchFree = !regInUse[static_cast<int>(X64Reg::RAX)] &&
                               !regInUse[static_cast<int>(X64Reg::RCX)] &&
                               !regInUse[static_cast<int>(X64Reg::RDX)] &&
                               !regInUse[static_cast<int>(X64Reg::RDI)] &&
                               !regInUse[static_cast<int>(X64Reg::RSI)] &&
                               !regInUse[static_cast<int>(X64Reg::R8)];
            if (foundCounter && foundSingle && !strVar.empty() && scratchFree &&
                strVar != pinnedCounter && strVar != pinnedLimit &&
                variables.count(strVar) && !variables[strVar].isXMMRegister) {
                fastStringAppendLoop = true;
                fastStringVarName = strVar;
                fastStringLoc = variables[strVar];
                fastStringChar = strChar;
            } else if (foundCounter && foundGeneric && !genericVar.empty() &&
                       genericRhsIdx != INVALID_NODE && scratchFree &&
                       genericVar != pinnedCounter && genericVar != pinnedLimit &&
                       !knownIntVars.count(genericVar) &&
                       (!genericReadsCounter || genericPos < counterPos) &&
                       variables.count(genericVar) && !variables[genericVar].isXMMRegister) {
                fastGenericAppendLoop = true;
                fastGenericVarName = genericVar;
                fastGenericLoc = variables[genericVar];
                fastGenericRhs = genericRhsIdx;
            }
        }
    }

    if (fastArrayPushLoop || fastArrayPushExprLoop) {
        // Reserve exact append capacity once before entering the hot loop so the
        // block push path never pays repeated growth copies for a counted loop.
        X64Reg lReg = variables[ast.get(cond.left).name].reg;
        X64Reg rReg = variables[ast.get(cond.right).name].reg;
        emitMovRegReg(X64Reg::RAX, rReg);
        bool lHigh = static_cast<uint8_t>(lReg) >= 8;
        buf.emit8(0x48 | (lHigh ? 0x04 : 0));
        buf.emit8(0x29);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(lReg) & 0x7) << 3)); // sub rax, counter
        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0); // test rax, rax
        buf.emit8(0x0F); buf.emit8(0x8E); // jle skip reserve
        size_t skipReservePatch = buf.getOffset(); buf.emit32(0);
        // Inline capacity fast path: skip native reserve when receiver is an array
        // with enough spare capacity.
        if (fastPushRecvLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
        }
        emitTestReg64Raw(buf, X64Reg::RDI);
        auto skipJcc = [&](uint8_t opcode) {
            buf.emit8(0x0F); buf.emit8(opcode);
            size_t patch = buf.getOffset(); buf.emit32(0);
            return patch;
        };
        std::vector<size_t> skipPatches;
        skipPatches.push_back(skipJcc(0x84)); // jz skip
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(fastPushRecvLoc.stackOffset + 8));
        buf.emit8(5);
        skipPatches.push_back(skipJcc(0x85)); // jne skip
        emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8); // size
        emitTestReg64Raw(buf, X64Reg::RCX);
        skipPatches.push_back(skipJcc(0x88)); // js skip
        emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16); // capacity
        emitMovRegReg(X64Reg::R8, X64Reg::RCX);
        emitAddRegReg64Raw(buf, X64Reg::R8, X64Reg::RAX);
        emitCmpRegReg64Raw(buf, X64Reg::R8, X64Reg::RDX);
        skipPatches.push_back(skipJcc(0x8E)); // jle skip reserve call
        emitGCSafepoint();
        if (fastPushRecvLoc.isRegister) {
            emitMovRegReg(X64Reg::RDI, fastPushRecvLoc.reg);
        } else {
            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, fastPushRecvLoc.stackOffset);
        }
        emitMovRegReg(X64Reg::RSI, X64Reg::RAX);
        buf.emit8(0x57); buf.emit8(0x56); // push rdi, rsi
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_reserve_append));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x5E); buf.emit8(0x5F); // pop rsi, rdi
        if (fastPushRecvLoc.isRegister) {
            emitMovRegReg(fastPushRecvLoc.reg, X64Reg::RAX);
        } else {
            emitStoreDisp32(buf, X64Reg::RBP, fastPushRecvLoc.stackOffset, X64Reg::RAX);
        }
        size_t skipReserveTarget = buf.getOffset();
        buf.patch32(skipReservePatch, static_cast<uint32_t>(skipReserveTarget - (skipReservePatch + 4)));
        for (size_t patch : skipPatches) {
            buf.patch32(patch, static_cast<uint32_t>(skipReserveTarget - (patch + 4)));
        }
    }

