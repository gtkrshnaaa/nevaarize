bool JIT::isStaticIntFunction(const std::string& funcName, std::unordered_set<std::string>& visiting) const {
    auto fnIt = userFunctions.find(funcName);
    if (fnIt == userFunctions.end()) return false;
    const FuncInfo& info = fnIt->second;
    if (info.isAsync || info.sourceAST == nullptr || info.bodyIndex == INVALID_NODE) return false;
    if (info.isTyped && info.returnType.isIntegerKind()) return true;
    if (visiting.count(funcName)) return false;
    const AST& astRef = *info.sourceAST;
    std::vector<std::string> allowed(info.paramNames.begin(), info.paramNames.end());
    std::vector<std::pair<std::string, NodeIndex>> assigns;
    NodeIndex retExpr = INVALID_NODE;
    const ASTNode& body = astRef.get(info.bodyIndex);
    if (body.type == NodeType::RETURN_STMT) {
        if (body.left == INVALID_NODE) return false;
        retExpr = body.left;
    } else if (body.type == NodeType::BLOCK && !body.children.empty()) {
        for (size_t i = 0; i + 1 < body.children.size(); ++i) {
            const ASTNode& stmt = astRef.get(body.children[i]);
            if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) return false;
            assigns.push_back({stmt.name, stmt.left});
        }
        const ASTNode& last = astRef.get(body.children.back());
        if (last.type != NodeType::RETURN_STMT || last.left == INVALID_NODE) return false;
        retExpr = last.left;
    } else {
        return false;
    }
    visiting.insert(funcName);
    std::function<bool(NodeIndex, int&)> scanExpr = [&](NodeIndex exprIdx, int& budget) -> bool {
        if (exprIdx == INVALID_NODE || budget <= 0) return false;
        --budget;
        const ASTNode& en = astRef.get(exprIdx);
        switch (en.type) {
            case NodeType::LITERAL_INT:
            case NodeType::LITERAL_BOOL:
                return true;
            case NodeType::IDENTIFIER:
                return std::find(allowed.begin(), allowed.end(), en.name) != allowed.end();
            case NodeType::UNARY_OP:
                return scanExpr(en.left, budget);
            case NodeType::BINARY_OP:
                switch (en.binaryOp) {
                    case BinaryOp::LT: case BinaryOp::GT: case BinaryOp::LTE: case BinaryOp::GTE:
                    case BinaryOp::EQ: case BinaryOp::NEQ: case BinaryOp::AND: case BinaryOp::OR:
                    case BinaryOp::BIT_AND: case BinaryOp::BIT_OR: case BinaryOp::BIT_XOR:
                    case BinaryOp::SHL: case BinaryOp::SHR:
                        return true;
                    case BinaryOp::ADD: case BinaryOp::SUB: case BinaryOp::MUL:
                    case BinaryOp::DIV: case BinaryOp::MOD:
                        return scanExpr(en.left, budget) && scanExpr(en.right, budget);
                    default:
                        return false;
                }
            case NodeType::CALL: {
                if (en.left == INVALID_NODE) return false;
                const ASTNode& callee = astRef.get(en.left);
                if (callee.type != NodeType::IDENTIFIER) return false;
                if (callee.name != "int" && callee.name != "len" && callee.name != "type") {
                    std::string resolved = resolveUserFunctionName(callee.name);
                    if (resolved.empty()) resolved = callee.name;
                    if (userFunctions.find(resolved) == userFunctions.end()) return false;
                    std::unordered_set<std::string> nestedVisiting = visiting;
                    if (!isStaticIntFunction(resolved, nestedVisiting)) return false;
                }
                for (NodeIndex child : en.children) {
                    if (!scanExpr(child, budget)) return false;
                }
                return true;
            }
            default:
                return false;
        }
    };
    int budget = 96;
    bool ok = true;
    for (const auto& [name, rhs] : assigns) {
        if (!scanExpr(rhs, budget)) { ok = false; break; }
        allowed.push_back(name);
    }
    if (ok) ok = scanExpr(retExpr, budget);
    visiting.erase(funcName);
    return ok;
}

bool JIT::isPureInlineFunction(const std::string& funcName, std::unordered_set<std::string>& visiting) {
    auto fnIt = userFunctions.find(funcName);
    if (fnIt == userFunctions.end()) return false;
    const FuncInfo& info = fnIt->second;
    if (info.isAsync || info.sourceAST == nullptr || info.bodyIndex == INVALID_NODE) return false;
    if (visiting.count(funcName)) return false;
    const AST& astRef = *info.sourceAST;
    struct LocalAssign { std::string name; NodeIndex rhs; };
    std::vector<LocalAssign> assigns;
    NodeIndex retExpr = INVALID_NODE;
    const ASTNode& body = astRef.get(info.bodyIndex);
    if (body.type == NodeType::RETURN_STMT) {
        const ASTNode& retNode = body;
        if (retNode.left == INVALID_NODE) return false;
        retExpr = retNode.left;
    } else if (body.type == NodeType::BLOCK && !body.children.empty()) {
        for (size_t i = 0; i + 1 < body.children.size(); ++i) {
            const ASTNode& stmt = astRef.get(body.children[i]);
            if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) return false;
            assigns.push_back({stmt.name, stmt.left});
        }
        const ASTNode& last = astRef.get(body.children.back());
        if (last.type != NodeType::RETURN_STMT || last.left == INVALID_NODE) return false;
        retExpr = last.left;
    } else {
        return false;
    }
    if (info.paramNames.size() > 6 || assigns.size() > 8) return false;
    std::function<bool(NodeIndex, const std::vector<std::string>&, int&)> scanExpr =
        [&](NodeIndex exprIdx, const std::vector<std::string>& allowed, int& budget) -> bool {
        if (exprIdx == INVALID_NODE || budget <= 0) return false;
        budget--;
        const ASTNode& en = astRef.get(exprIdx);
        switch (en.type) {
            case NodeType::LITERAL_INT:
            case NodeType::LITERAL_FLOAT:
            case NodeType::LITERAL_BOOL:
                return true;
            case NodeType::IDENTIFIER:
                return std::find(allowed.begin(), allowed.end(), en.name) != allowed.end();
            case NodeType::UNARY_OP:
                return scanExpr(en.left, allowed, budget);
            case NodeType::MEMBER_ACCESS:
                return scanExpr(en.left, allowed, budget);
            case NodeType::BINARY_OP:
                return scanExpr(en.left, allowed, budget) && scanExpr(en.right, allowed, budget);
            case NodeType::CALL: {
                if (en.left == INVALID_NODE) return false;
                const ASTNode& callee = astRef.get(en.left);
                if (callee.type != NodeType::IDENTIFIER) return false;
                bool builtinOk = callee.name == "int" || callee.name == "float" || callee.name == "type";
                if (!builtinOk) {
                    std::string resolved = resolveUserFunctionName(callee.name);
                    if (resolved.empty()) resolved = callee.name;
                    if (!isPureInlineFunction(resolved, visiting)) return false;
                }
                for (NodeIndex child : en.children) {
                    if (!scanExpr(child, allowed, budget)) return false;
                }
                return true;
            }
            default:
                return false;
        }
    };
    visiting.insert(funcName);
    int budget = 96;
    std::vector<std::string> allowed = info.paramNames;
    bool ok = true;
    for (const LocalAssign& assign : assigns) {
        if (!scanExpr(assign.rhs, allowed, budget)) { ok = false; break; }
        allowed.push_back(assign.name);
    }
    if (ok) ok = scanExpr(retExpr, allowed, budget);
    visiting.erase(funcName);
    return ok;
}

void JIT::compileStandaloneFunction(const std::string& funcName) {
    auto it = userFunctions.find(funcName);
    if (it == userFunctions.end() || it->second.isCompiled) {
        return;
    }

    uint32_t previousDiagnosticFunction = currentDiagnosticFunctionId;
    uint32_t previousInlineContext = currentInlineContextId;
    currentDiagnosticFunctionId = functionDiagnosticId(funcName);
    currentInlineContextId = 0;
    FuncInfo& info = it->second;
    const AST* astPtr = info.sourceAST ? info.sourceAST : currentAST;

    variables.clear();
    visibleGlobalReads.clear();
    knownIntVars.clear();
    jitOwnedPtrVars.clear();
    knownNonNegVars.clear();
    knownPositiveVars.clear();
    knownArrayVars.clear();
    knownIntArrayVars.clear();
    knownPackedIntArrayVars.clear();
    knownInt64ArrayVars.clear();
    knownMapVars.clear();
    knownFloatVars.clear();
    knownStringVars.clear();
    knownStructVars.clear();
    // G005/G006 Phase 4: seed typed parameter guarantees into JIT fast-path tracking sets.
    if (info.isTyped && info.paramTypes.size() == info.paramNames.size()) {
        for (size_t i = 0; i < info.paramNames.size(); ++i) {
            if (info.paramTypes[i].nullable) continue;
            if (info.paramTypes[i].isIntegerKind()) {
                knownIntVars.insert(info.paramNames[i]);
                continue;
            }
            switch (info.paramTypes[i].kind) {
                case TypeKind::ARRAY: knownArrayVars.insert(info.paramNames[i]); break;
                case TypeKind::MAP: knownMapVars.insert(info.paramNames[i]); break;
                case TypeKind::STRING: knownStringVars.insert(info.paramNames[i]); break;
                case TypeKind::STRUCT:
                    if (!info.paramTypes[i].name.empty() && structs.count(info.paramTypes[i].name)) {
                        knownStructVars[info.paramNames[i]] = info.paramTypes[i].name;
                    }
                    break;
                default: break;
            }
        }
    }
    inlineArrays.clear();
    activeFinallyBlocks.clear();
    loopStack.clear();
    tryFrameDepth = 0;
    hoistedFloatConstants.clear();
    stackSize = 0;
    nextStackSlot = 0;
    prologueStackSizePatch = 0;
    prologueFrameRootBytesPatch = 0;
    resetRegAllocator();
    std::memset(xmmInUse, 0, sizeof(xmmInUse));
    inFunctionCall = false;
    compilingStandaloneFn = true;
    activeVisibleGlobals = info.visibleGlobals;
    currentModulePrefix = info.modulePrefix;
    inlineArrays.clear();
    analyzeInlineArrays(*astPtr, info.bodyIndex, info.paramNames);

    std::unordered_set<std::string> scalarVisiting;
    info.scalarOnly = analyzeScalarFunction(funcName, scalarVisiting);

    CodeBuffer& buf = codegen.getCode();
    while (buf.getOffset() % 16 != 0) {
        buf.emit8(0x90);
    }

    info.compiledOffset = buf.getOffset();
    info.isCompiled = true;

    if (!disableOptimizations && !info.isAsync && info.paramNames.size() == 1 && astPtr != nullptr) {
        tryEmitBinaryRecurrenceFastPath(
            buf, *astPtr, funcName, info.paramNames[0], info.bodyIndex,
            [&](const std::string& n) { return resolveUserFunctionName(n); },
            [&](CodeBuffer& b, uint64_t addr) { emitCallAddress(b, addr); });
    }

    emitPrologue(false);

    // Inline bounded call stack depth guard preserving ABI arg registers RDI/RSI.
    const int64_t depthTls = jit_call_depth_tls_offset();
    const int64_t maxDepthTls = jit_dynamic_max_depth_tls_offset();
    const int64_t stackLimitTls = jit_stack_limit_low_tls_offset();
    auto emitTlsLoad = [&](X64Reg reg, int64_t offset) {
        uint8_t regBits = static_cast<uint8_t>(reg) & 0x7;
        buf.emit8(0x64); buf.emit8(0x48); buf.emit8(0x8B);
        buf.emit8(static_cast<uint8_t>(0x04 | (regBits << 3)));
        buf.emit8(0x25);
        buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(offset)));
    };
    auto emitTlsStore = [&](X64Reg reg, int64_t offset) {
        uint8_t regBits = static_cast<uint8_t>(reg) & 0x7;
        buf.emit8(0x64); buf.emit8(0x48); buf.emit8(0x89);
        buf.emit8(static_cast<uint8_t>(0x04 | (regBits << 3)));
        buf.emit8(0x25);
        buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(offset)));
    };
    emitTlsLoad(X64Reg::RAX, depthTls);
    buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0xC0); // inc rax
    emitTlsStore(X64Reg::RAX, depthTls);
    emitTlsLoad(X64Reg::RCX, maxDepthTls);
    buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xC8); // cmp rax, rcx
    buf.emit8(0x0F); buf.emit8(0x8F); // jg slow depth overflow
    size_t depthSlowPatch = buf.getOffset(); buf.emit32(0);
    emitTlsLoad(X64Reg::RCX, stackLimitTls);
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
    buf.emit8(0x0F); buf.emit8(0x84); // jz stack check ok
    size_t stackSkipPatch = buf.getOffset(); buf.emit32(0);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE8); // mov rax, rbp
    buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xC8); // cmp rax, rcx
    buf.emit8(0x0F); buf.emit8(0x8E); // jle slow stack overflow
    size_t stackSlowPatch = buf.getOffset(); buf.emit32(0);
    size_t stackOkOffset = buf.getOffset();
    buf.patch32(stackSkipPatch, static_cast<uint32_t>(stackOkOffset - (stackSkipPatch + 4)));
    buf.emit8(0xE9); // jmp guard complete
    size_t guardDonePatch = buf.getOffset(); buf.emit32(0);
    size_t slowOffset = buf.getOffset();
    buf.patch32(depthSlowPatch, static_cast<uint32_t>(slowOffset - (depthSlowPatch + 4)));
    buf.patch32(stackSlowPatch, static_cast<uint32_t>(slowOffset - (stackSlowPatch + 4)));
    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_call_depth_overflow));
    size_t guardDoneOffset = buf.getOffset();
    buf.patch32(guardDonePatch, static_cast<uint32_t>(guardDoneOffset - (guardDonePatch + 4)));

    // Copy interleaved (val, type) argument buffer [rdi + 16*i] into local parameter slots
    if (!info.paramNames.empty()) {
        std::vector<VarLocation> paramLocs;
        paramLocs.reserve(info.paramNames.size());
        for (const std::string& paramName : info.paramNames) {
            VarLocation pLoc;
            pLoc.stackOffset = allocateStackSlot();
            pLoc.isRegister = false;
            paramLocs.push_back(pLoc);
            variables[paramName] = pLoc;
        }
        emitMovImm64(buf, X64Reg::RAX, static_cast<int64_t>(info.paramNames.size()));
        buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xC6); // cmp rsi, rax
        buf.emit8(0x0F); buf.emit8(0x82); // jb missingArgs
        size_t missingArgsPatch = buf.getOffset(); buf.emit32(0);
        for (size_t i = 0; i < info.paramNames.size(); ++i) {
            int32_t srcDisp = static_cast<int32_t>(i * 16);
            const VarLocation& pLoc = paramLocs[i];
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, srcDisp);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(pLoc.stackOffset));
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, srcDisp + 8);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(pLoc.stackOffset + 8));
        }
        buf.emit8(0xE9);
        size_t argsDonePatch = buf.getOffset(); buf.emit32(0);
        size_t missingArgsOffset = buf.getOffset();
        buf.patch32(missingArgsPatch, static_cast<uint32_t>(missingArgsOffset - (missingArgsPatch + 4)));
        for (size_t i = 0; i < info.paramNames.size(); ++i) {
            const VarLocation& pLoc = paramLocs[i];
            emitMovImm64(buf, X64Reg::RAX, static_cast<int64_t>(i));
            buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xC6); // cmp rsi, rax
            buf.emit8(0x76); // jbe missingArg
            size_t jbePatch = buf.getOffset();
            buf.emit8(0);
            int32_t srcDisp = static_cast<int32_t>(i * 16);
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, srcDisp);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(pLoc.stackOffset));
            emitLoadDisp32(buf, X64Reg::RAX, X64Reg::RDI, srcDisp + 8);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(pLoc.stackOffset + 8));
            buf.emit8(0xEB);
            size_t jmpDonePatch = buf.getOffset(); buf.emit8(0);
            buf.patch8(jbePatch, static_cast<uint8_t>(buf.getOffset() - (jbePatch + 1)));
            buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(pLoc.stackOffset));
            buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(pLoc.stackOffset + 8));
            buf.emit32(3); // nil type for omitted parameter
            buf.patch8(jmpDonePatch, static_cast<uint8_t>(buf.getOffset() - (jmpDonePatch + 1)));
        }
        size_t argsDoneOffset = buf.getOffset();
        buf.patch32(argsDonePatch, static_cast<uint32_t>(argsDoneOffset - (argsDonePatch + 4)));
    }

    if (!info.scalarOnly) {
        // Register precise GC roots after parameters are spilled to their frame slots.
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08); // sub rsp, 8
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xEF); // mov rdi, rbp
        buf.emit8(0xBE); // mov esi, imm32
        prologueFrameRootBytesPatch = static_cast<size_t>(buf.getOffset());
        buf.emit32(0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_gc_frame_push));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08); // add rsp, 8
    }
    bool useAllocationScope = !info.scalarOnly && analyzeScopedAllocation(funcName, info);
    if (useAllocationScope) {
        // Parameters are spilled to their local slots; entering the allocation scope can freely clobber scratch registers.
        emitMovRegReg(X64Reg::RDI, X64Reg::RBP);
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08); // sub rsp, 8
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_gc_scope_enter));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08); // add rsp, 8
    }
    bool previousScalarOnly = currentFunctionScalarOnly;
    bool previousHasTry = currentFunctionHasTry;
    currentFunctionScalarOnly = info.scalarOnly;
    if (info.bodyIndex != INVALID_NODE && astPtr != nullptr) {
        std::vector<char> trySeen(astPtr->size(), 0);
        std::vector<NodeIndex> tryStack;
        tryStack.push_back(info.bodyIndex);
        bool hasTry = false;
        while (!tryStack.empty() && !hasTry) {
            NodeIndex nodeIdx = tryStack.back();
            tryStack.pop_back();
            if (nodeIdx == INVALID_NODE || nodeIdx >= astPtr->size() || trySeen[nodeIdx]) continue;
            trySeen[nodeIdx] = 1;
            const ASTNode& node = astPtr->get(nodeIdx);
            if (node.type == NodeType::TRY_STMT) {
                hasTry = true;
                break;
            }
            if (node.left != INVALID_NODE) tryStack.push_back(node.left);
            if (node.right != INVALID_NODE) tryStack.push_back(node.right);
            if (node.extra != INVALID_NODE) tryStack.push_back(node.extra);
            for (NodeIndex child : node.children) {
                if (child != INVALID_NODE) tryStack.push_back(child);
            }
        }
        currentFunctionHasTry = hasTry;
        compileStatement(*astPtr, info.bodyIndex);
    } else {
        currentFunctionHasTry = false;
    }
    currentFunctionScalarOnly = previousScalarOnly;
    currentFunctionHasTry = previousHasTry;

    // Default implicit return value (0, INT)
    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xC0); // xor rax, rax
    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xD2); // xor rdx, rdx

    // Decrement the inline JIT call-depth counter without a runtime call.
    emitTlsLoad(X64Reg::RCX, depthTls);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE9); buf.emit8(1); // sub rcx, 1
    emitTlsStore(X64Reg::RCX, depthTls);

    emitEpilogue(!info.scalarOnly);

    if (prologueStackSizePatch > 0) {
        uint32_t fnStack = static_cast<uint32_t>(std::max<int32_t>(128, (stackSize + 64 + 15) & ~15));
        buf.patch32(prologueStackSizePatch, fnStack);
        prologueStackSizePatch = 0;
    }
    if (info.scalarOnly) {
        prologueFrameRootBytesPatch = 0;
        resolvedFrameRootScanBytes = 0;
    } else {
        patchFrameRootMetadata(buf, stackSize > nextStackSlot ? stackSize : nextStackSlot);
    }
    currentDiagnosticFunctionId = previousDiagnosticFunction;
    currentInlineContextId = previousInlineContext;
}

// Compile a user function call via standalone native ABI or ThreadPool async dispatch
JITValue JIT::compileUserCall(const AST& ast, NodeIndex idx, const std::string& funcName,
                              bool emitEntrySafepoint) {
    const ASTNode& node = ast.get(idx);
    JITValue defaultRes;
    defaultRes.valueReg = X64Reg::RAX;
    defaultRes.typeReg = X64Reg::RAX;

    std::string targetName = resolveUserFunctionName(funcName);
    if (targetName.empty()) {
        if (userFunctions.count(funcName)) targetName = funcName;
        else return defaultRes;
    }

    auto it = userFunctions.find(targetName);
    if (it == userFunctions.end()) {
        return defaultRes;
    }

    FuncInfo& funcInfo = it->second;

    struct InlineAssign { std::string name; NodeIndex rhs; };
    struct InlineBody { std::vector<InlineAssign> assigns; NodeIndex retExpr = INVALID_NODE; };
    auto extractInlineBody = [](const AST& astRef, NodeIndex bodyIdx, InlineBody& out) -> bool {
        if (bodyIdx == INVALID_NODE) return false;
        const ASTNode& body = astRef.get(bodyIdx);
        NodeIndex retIdx = INVALID_NODE;
        if (body.type == NodeType::RETURN_STMT) {
            retIdx = bodyIdx;
        } else if (body.type == NodeType::BLOCK && !body.children.empty()) {
            for (size_t i = 0; i + 1 < body.children.size(); ++i) {
                NodeIndex stmtIdx = body.children[i];
                const ASTNode& stmt = astRef.get(stmtIdx);
                if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) return false;
                out.assigns.push_back({stmt.name, stmt.left});
            }
            const ASTNode& last = astRef.get(body.children.back());
            if (last.type == NodeType::RETURN_STMT) retIdx = body.children.back();
        }
        if (retIdx == INVALID_NODE) return false;
        const ASTNode& retNode = astRef.get(retIdx);
        if (retNode.left == INVALID_NODE) return false;
        out.retExpr = retNode.left;
        return true;
    };

    std::function<bool(const AST&, NodeIndex, const std::vector<std::string>&,
                       std::unordered_set<std::string>&, int&)> scanPureScalarExpr;
    std::function<bool(const std::string&, std::unordered_set<std::string>&)> canInlineScalar;
    scanPureScalarExpr = [&](const AST& calleeAst, NodeIndex exprIdx,
                             const std::vector<std::string>& allowedNames,
                             std::unordered_set<std::string>& visiting, int& budget) -> bool {
        if (exprIdx == INVALID_NODE || budget <= 0) return false;
        budget--;
        const ASTNode& en = calleeAst.get(exprIdx);
        switch (en.type) {
            case NodeType::LITERAL_INT:
            case NodeType::LITERAL_FLOAT:
            case NodeType::LITERAL_BOOL:
                return true;
            case NodeType::IDENTIFIER:
                return std::find(allowedNames.begin(), allowedNames.end(), en.name) != allowedNames.end();
            case NodeType::UNARY_OP:
                if (en.unaryOp == UnaryOp::ADDR_OF || en.unaryOp == UnaryOp::DEREF) return false;
                return scanPureScalarExpr(calleeAst, en.left, allowedNames, visiting, budget);
            case NodeType::MEMBER_ACCESS:
                return scanPureScalarExpr(calleeAst, en.left, allowedNames, visiting, budget);
            case NodeType::BINARY_OP:
                return scanPureScalarExpr(calleeAst, en.left, allowedNames, visiting, budget) &&
                       scanPureScalarExpr(calleeAst, en.right, allowedNames, visiting, budget);
            case NodeType::CALL: {
                if (en.left == INVALID_NODE) return false;
                const ASTNode& callee = calleeAst.get(en.left);
                if (callee.type != NodeType::IDENTIFIER) return false;
                bool builtinOk = callee.name == "int" || callee.name == "float" || callee.name == "type";
                if (!builtinOk) {
                    std::string resolved = resolveUserFunctionName(callee.name);
                    if (resolved.empty()) resolved = callee.name;
                    if (!canInlineScalar(resolved, visiting)) return false;
                }
                for (NodeIndex child : en.children) {
                    if (!scanPureScalarExpr(calleeAst, child, allowedNames, visiting, budget)) return false;
                }
                return true;
            }
            default:
                return false;
        }
    };
    canInlineScalar = [&](const std::string& name, std::unordered_set<std::string>& visiting) -> bool {
        auto fnIt = userFunctions.find(name);
        if (fnIt == userFunctions.end()) return false;
        const FuncInfo& info = fnIt->second;
        if (info.isAsync || info.sourceAST == nullptr) return false;
        if (visiting.count(name)) return false;
        {
            const ASTNode& rootDecl = info.sourceAST->get(info.sourceAST->root());
            for (NodeIndex child : rootDecl.children) {
                const ASTNode& decl = info.sourceAST->get(child);
                if ((decl.type == NodeType::FUNC_DECL || decl.type == NodeType::ASYNC_FUNC_DECL) &&
                    decl.name == name) {
                    if (decl.declaredType.kind == TypeKind::PTR || decl.declaredType.kind == TypeKind::REF) {
                        return false;
                    }
                    for (const TypeExpr& pt : decl.paramTypes) {
                        if (pt.kind == TypeKind::PTR || pt.kind == TypeKind::REF) return false;
                    }
                    break;
                }
            }
        }
        InlineBody body;
        if (!extractInlineBody(*info.sourceAST, info.bodyIndex, body)) return false;
        {
            const ASTNode& bNode = info.sourceAST->get(info.bodyIndex);
            if (bNode.type == NodeType::BLOCK) {
                for (NodeIndex si : bNode.children) {
                    const ASTNode& sn = info.sourceAST->get(si);
                    if (sn.type == NodeType::VAR_ASSIGN && sn.hasTypeAnnotations &&
                        (sn.declaredType.kind == TypeKind::PTR || sn.declaredType.kind == TypeKind::REF)) {
                        return false;
                    }
                }
            }
        }
        if (info.paramNames.size() > 6 || body.assigns.size() > 8) return false;
        visiting.insert(name);
        int budget = 96;
        std::vector<std::string> allowed = info.paramNames;
        bool ok = true;
        for (const InlineAssign& assign : body.assigns) {
            if (!scanPureScalarExpr(*info.sourceAST, assign.rhs, allowed, visiting, budget)) {
                ok = false;
                break;
            }
            allowed.push_back(assign.name);
        }
        if (ok) {
            ok = scanPureScalarExpr(*info.sourceAST, body.retExpr, allowed, visiting, budget);
        }
        visiting.erase(name);
        return ok;
    };

    {
        std::unordered_set<std::string> visiting;
        if (node.children.size() == funcInfo.paramNames.size() &&
            !funcInfo.paramNames.empty() && canInlineScalar(targetName, visiting)) {
            InlineBody inlineBody;
            if (extractInlineBody(*funcInfo.sourceAST, funcInfo.bodyIndex, inlineBody)) {
                CodeBuffer& buf = codegen.getCode();
                struct BindingSave {
                    std::string name;
                    bool hadVar;
                    VarLocation oldLoc;
                    bool hadInt;
                    bool hadNonNeg;
                    bool hadPositive;
                    bool hadFloat;
                    bool hadString;
                    bool hadStruct;
                    std::string oldStruct;
                };
                std::vector<BindingSave> saves;
                auto bindValue = [&](const std::string& name, JITValue argVal,
                                     bool argIsInt, bool argIsFloat) {
                    BindingSave save;
                    save.name = name;
                    auto oldIt = variables.find(name);
                    save.hadVar = oldIt != variables.end();
                    if (save.hadVar) save.oldLoc = oldIt->second;
                    save.hadInt = knownIntVars.count(name) > 0;
                    save.hadNonNeg = knownNonNegVars.count(name) > 0;
                    save.hadPositive = knownPositiveVars.count(name) > 0;
                    save.hadFloat = knownFloatVars.count(name) > 0;
                    save.hadString = knownStringVars.count(name) > 0;
                    auto stIt = knownStructVars.find(name);
                    save.hadStruct = stIt != knownStructVars.end();
                    if (save.hadStruct) save.oldStruct = stIt->second;
                    saves.push_back(save);
                    int32_t slot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, slot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, slot + 8, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    VarLocation newLoc;
                    newLoc.stackOffset = slot;
                    newLoc.isRegister = false;
                    variables[name] = newLoc;
                    if (argIsInt) {
                        knownIntVars.insert(name);
                        knownFloatVars.erase(name);
                    } else if (argIsFloat) {
                        knownFloatVars.insert(name);
                        knownIntVars.erase(name);
                    } else {
                        knownIntVars.erase(name);
                        knownFloatVars.erase(name);
                    }
                    knownNonNegVars.erase(name);
                    knownPositiveVars.erase(name);
                    knownStringVars.erase(name);
                    knownStructVars.erase(name);
                };
                auto bindAlias = [&](const std::string& name, VarLocation aliasLoc,
                                     bool argIsInt, bool argIsFloat,
                                     const std::string& aliasStructName = "") {
                    BindingSave save;
                    save.name = name;
                    auto oldIt = variables.find(name);
                    save.hadVar = oldIt != variables.end();
                    if (save.hadVar) save.oldLoc = oldIt->second;
                    save.hadInt = knownIntVars.count(name) > 0;
                    save.hadNonNeg = knownNonNegVars.count(name) > 0;
                    save.hadPositive = knownPositiveVars.count(name) > 0;
                    save.hadFloat = knownFloatVars.count(name) > 0;
                    save.hadString = knownStringVars.count(name) > 0;
                    auto stIt = knownStructVars.find(name);
                    save.hadStruct = stIt != knownStructVars.end();
                    if (save.hadStruct) save.oldStruct = stIt->second;
                    saves.push_back(save);
                    variables[name] = aliasLoc;
                    if (argIsInt) {
                        knownIntVars.insert(name);
                        knownFloatVars.erase(name);
                    } else if (argIsFloat) {
                        knownFloatVars.insert(name);
                        knownIntVars.erase(name);
                    } else {
                        knownIntVars.erase(name);
                        knownFloatVars.erase(name);
                    }
                    knownNonNegVars.erase(name);
                    knownPositiveVars.erase(name);
                    knownStringVars.erase(name);
                    if (!aliasStructName.empty()) knownStructVars[name] = aliasStructName;
                    else knownStructVars.erase(name);
                };
                for (size_t i = 0; i < funcInfo.paramNames.size(); ++i) {
                    const ASTNode& argNode = ast.get(node.children[i]);
                    bool argInt = isStaticInt(ast, node.children[i]);
                    bool argFloat = isStaticFloat(ast, node.children[i]);
                    if (argNode.type == NodeType::IDENTIFIER && variables.count(argNode.name) &&
                        !variables[argNode.name].isXMMRegister) {
                        std::string argStruct;
                        auto asIt = knownStructVars.find(argNode.name);
                        if (asIt != knownStructVars.end()) argStruct = asIt->second;
                        bindAlias(funcInfo.paramNames[i], variables[argNode.name], argInt, argFloat, argStruct);
                        continue;
                    }
                    JITValue argVal = compileExpr(ast, node.children[i]);
                    bindValue(funcInfo.paramNames[i], argVal, argInt, argFloat);
                }
                uint32_t inlinePreviousFunction = currentDiagnosticFunctionId;
                uint32_t inlinePreviousContext = currentInlineContextId;
                if (currentDiagnosticFunctionId == 0) inlinePreviousFunction = topLevelFunctionId;
                uint32_t callerFile = fileIdForAst(ast);
                uint32_t inlineContext = nevaarize::DiagnosticRegistry::instance().internInlineContext(
                    inlinePreviousContext, inlinePreviousFunction,
                    node.line + lineOffsetForAst(ast), node.column, callerFile);
                currentInlineContextId = inlineContext;
                currentDiagnosticFunctionId = functionDiagnosticId(targetName);
                for (const InlineAssign& assign : inlineBody.assigns) {
                    const ASTNode& rhsNode = funcInfo.sourceAST->get(assign.rhs);
                    bool rhsInt = isStaticInt(*funcInfo.sourceAST, assign.rhs);
                    bool rhsFloat = isStaticFloat(*funcInfo.sourceAST, assign.rhs);
                    bool aliased = false;
                    if (rhsNode.type == NodeType::CALL && rhsNode.left != INVALID_NODE &&
                        rhsNode.children.size() == 1) {
                        const ASTNode& builtinCallee = funcInfo.sourceAST->get(rhsNode.left);
                        const ASTNode& argNode = funcInfo.sourceAST->get(rhsNode.children[0]);
                        if (builtinCallee.type == NodeType::IDENTIFIER && argNode.type == NodeType::IDENTIFIER &&
                            variables.count(argNode.name)) {
                            bool compatible = (builtinCallee.name == "int" && knownIntVars.count(argNode.name) > 0) ||
                                              (builtinCallee.name == "float" && knownFloatVars.count(argNode.name) > 0);
                            if (compatible) {
                                bindAlias(assign.name, variables[argNode.name], rhsInt, rhsFloat);
                                aliased = true;
                            }
                        }
                    }
                    if (!aliased) {
                        JITValue rhsVal = compileExpr(*funcInfo.sourceAST, assign.rhs);
                        bindValue(assign.name, rhsVal, rhsInt, rhsFloat);
                    }
                }
                JITValue inlinedResult = compileExpr(*funcInfo.sourceAST, inlineBody.retExpr);
                for (auto it = saves.rbegin(); it != saves.rend(); ++it) {
                    if (it->hadVar) variables[it->name] = it->oldLoc;
                    else variables.erase(it->name);
                    if (it->hadInt) knownIntVars.insert(it->name);
                    else knownIntVars.erase(it->name);
                    if (it->hadNonNeg) knownNonNegVars.insert(it->name);
                    else knownNonNegVars.erase(it->name);
                    if (it->hadPositive) knownPositiveVars.insert(it->name);
                    else knownPositiveVars.erase(it->name);
                    if (it->hadFloat) knownFloatVars.insert(it->name);
                    else knownFloatVars.erase(it->name);
                    if (it->hadString) knownStringVars.insert(it->name);
                    else knownStringVars.erase(it->name);
                    if (it->hadStruct) knownStructVars[it->name] = it->oldStruct;
                    else knownStructVars.erase(it->name);
                }
                currentInlineContextId = inlinePreviousContext;
                currentDiagnosticFunctionId = inlinePreviousFunction;
                return inlinedResult;
            }
        }
    }

    if (funcInfo.isLazy && funcInfo.sourceAST == nullptr) {
        if (!funcInfo.lazyGlobalsCaptured) {
            if (!compilingStandaloneFn) {
                funcInfo.visibleGlobals.clear();
                for (const auto& kv : variables) {
                    funcInfo.visibleGlobals.insert(kv.first);
                }
            } else {
                funcInfo.visibleGlobals = activeVisibleGlobals;
            }
            funcInfo.lazyGlobalsCaptured = true;
        }
    } else if (!funcInfo.queued) {
        funcInfo.queued = true;
        if (!compilingStandaloneFn) {
            funcInfo.visibleGlobals.clear();
            for (const auto& kv : variables) {
                funcInfo.visibleGlobals.insert(kv.first);
            }
        } else {
            funcInfo.visibleGlobals = activeVisibleGlobals;
        }
        pendingFunctionQueue.push_back(targetName);
    }

    // Callees can mutate global variables, so drop static type assumptions on globals
    if (!compilingStandaloneFn) {
        knownIntVars.clear();
    jitOwnedPtrVars.clear();
        knownNonNegVars.clear();
    knownPositiveVars.clear();
        knownFloatVars.clear();
        knownStringVars.clear();
        knownStructVars.clear();
    }

    if (emitEntrySafepoint) emitGCSafepoint();

    CodeBuffer& buf = codegen.getCode();
    size_t argCount = node.children.size();
    int32_t argsBaseOffset = 0;
    if (argCount > 0) {
        // Allocate N contiguous 16-byte slots in ascending memory starting at lowest offset
        for (size_t i = 0; i < argCount; ++i) {
            argsBaseOffset = allocateStackSlot();
        }
        for (size_t i = 0; i < argCount; ++i) {
            JITValue argVal = compileExpr(ast, node.children[i]);
            int32_t elemValOff = argsBaseOffset + static_cast<int32_t>(i * 16);
            int32_t elemTypeOff = elemValOff + 8;

            bool valHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
            buf.emit8(0x48 | (valHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(elemValOff));

            bool typeHigh = static_cast<uint8_t>(argVal.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
            buf.emit8(0x89);
            buf.emit8(0x85 | ((static_cast<uint8_t>(argVal.typeReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(elemTypeOff));

            freeReg(argVal.valueReg);
            freeReg(argVal.typeReg);
        }
    }

    int32_t retSlot = allocateStackSlot();
    int32_t retTypeSlot = retSlot + 8;

    emitActivePinnedSync();

    // Preserve only caller-saved registers that currently hold live values.
    struct SavedReg { X64Reg reg; uint8_t pushLow; uint8_t popLow; bool rex; };
    static constexpr SavedReg callerSaved[] = {
        {X64Reg::RAX, 0x50, 0x58, false},
        {X64Reg::RCX, 0x51, 0x59, false},
        {X64Reg::RDX, 0x52, 0x5A, false},
        {X64Reg::RSI, 0x56, 0x5E, false},
        {X64Reg::RDI, 0x57, 0x5F, false},
        {X64Reg::R8,  0x50, 0x58, true},
        {X64Reg::R9,  0x51, 0x59, true},
        {X64Reg::R10, 0x52, 0x5A, true},
        {X64Reg::R11, 0x53, 0x5B, true},
    };
    std::vector<SavedReg> savedRegs;
    for (const SavedReg& candidate : callerSaved) {
        int idx = static_cast<int>(candidate.reg);
        if (regInUse[idx] && !regPinned[idx]) {
            savedRegs.push_back(candidate);
        }
    }
    for (const SavedReg& saved : savedRegs) {
        if (saved.rex) buf.emit8(0x41);
        buf.emit8(saved.pushLow);
    }
    const bool needsPadding = (savedRegs.size() % 2) == 0;
    if (needsPadding) {
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08); // sub rsp, 8
    }

    if (!funcInfo.isAsync) {
        if (argCount > 0) {
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xBD); // lea rdi, [rbp + argsBaseOffset]
            buf.emit32(static_cast<uint32_t>(argsBaseOffset));
            emitMovImm64(buf, X64Reg::RSI, static_cast<int64_t>(argCount));
        } else {
            buf.emit8(0x31); buf.emit8(0xFF); // xor edi, edi
            buf.emit8(0x31); buf.emit8(0xF6); // xor esi, esi
        }

        if (compilingLazyBatch && !funcInfo.isLazy) {
            uint64_t targetAbs = reinterpret_cast<uint64_t>(
                static_cast<uint8_t*>(execMem->getBase()) + funcInfo.compiledOffset);
            if (!emitRuntimeCall(buf, targetAbs)) {
                emitMovImm64(buf, X64Reg::RAX, targetAbs);
                buf.emit8(0xFF); buf.emit8(0xD0);
            }
        } else {
            buf.emit8(0xE8); // call rel32
            funcInfo.callPatches.push_back(buf.getOffset());
            buf.emit32(0);
        }

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); // mov [rbp + retSlot], rax
        buf.emit32(static_cast<uint32_t>(retSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95); // mov [rbp + retTypeSlot], rdx
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    } else {
        // Async spawn: mov rdi, <64-bit runtime function address>; rsi = argsBuf; rdx = argCount
        buf.emit8(0x48); buf.emit8(0xBF);
        funcInfo.addrPatches.push_back(buf.getOffset());
        buf.emit64(0);

        if (argCount > 0) {
            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xB5); // lea rsi, [rbp + argsBaseOffset]
            buf.emit32(static_cast<uint32_t>(argsBaseOffset));
            emitMovImm64(buf, X64Reg::RDX, static_cast<int64_t>(argCount));
        } else {
            buf.emit8(0x31); buf.emit8(0xF6); // xor esi, esi
            buf.emit8(0x31); buf.emit8(0xD2); // xor edx, edx
        }

        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_async_spawn_multi));

        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retSlot));
        buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
        buf.emit32(10); // ASYNC_HANDLE
    }

    if (needsPadding) {
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08); // add rsp, 8
    }
    for (auto it = savedRegs.rbegin(); it != savedRegs.rend(); ++it) {
        if (it->rex) buf.emit8(0x41);
        buf.emit8(it->popLow);
    }

    JITValue finalRes;
    finalRes.valueReg = allocateReg();
    finalRes.typeReg = allocateReg();

    bool resValHigh = static_cast<uint8_t>(finalRes.valueReg) >= 8;
    buf.emit8(0x48 | (resValHigh ? 0x04 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x85 | ((static_cast<uint8_t>(finalRes.valueReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(retSlot));

    bool resTypeHigh = static_cast<uint8_t>(finalRes.typeReg) >= 8;
    buf.emit8(0x48 | (resTypeHigh ? 0x04 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x85 | ((static_cast<uint8_t>(finalRes.typeReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(retTypeSlot));

    return finalRes;
}

// Compile function call

} // namespace nevaarize
