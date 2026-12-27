        case NodeType::EXPR_STMT: {
            const ASTNode& exprNode = ast.get(node.left);
            bool isPrintCall = false;
            if (exprNode.type == NodeType::CALL && exprNode.left != INVALID_NODE) {
                const ASTNode& callee = ast.get(exprNode.left);
                if (callee.type == NodeType::IDENTIFIER &&
                    (callee.name == "print" || callee.name == "write")) {
                    isPrintCall = true;
                    compileCall(ast, node.left);
                } else if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE) {
                    const ASTNode& modObj = ast.get(callee.left);
                    if (modObj.type == NodeType::IDENTIFIER) {
                        auto aliasIt = stdlibAliases.find(modObj.name);
                        if (aliasIt != stdlibAliases.end() && aliasIt->second == "io" &&
                            (callee.name == "Println" || callee.name == "print" ||
                             callee.name == "Write" || callee.name == "write")) {
                            isPrintCall = true;
                            compileCall(ast, node.left);
                        }
                    }
                }
            }
            if (!isPrintCall) {
                JITValue val = compileExpr(ast, node.left);
                if (isReplMode && !inFunctionCall && !compilingStandaloneFn) {
                    emitReplPrint(val);
                }
                freeReg(val.valueReg);
                freeReg(val.typeReg);
            }
            break;
        }
            
        case NodeType::BLOCK:
            compileBlock(ast, idx);
            break;
            
        case NodeType::IF_STMT:
            compileIf(ast, idx);
            break;
            
        case NodeType::WHILE_STMT:
            compileWhile(ast, idx);
            break;
            
        case NodeType::FOR_STMT:
            compileFor(ast, idx);
            break;

        case NodeType::BREAK_STMT:
            compileBreakOrContinue(ast, true);
            break;

        case NodeType::CONTINUE_STMT:
            compileBreakOrContinue(ast, false);
            break;
            
        case NodeType::RETURN_STMT:
            compileReturn(ast, idx);
            break;
            
        case NodeType::FUNC_DECL:
            compileFuncDecl(ast, idx);
            break;
            
        case NodeType::IMPORT_STDLIB: {
            // Register the stdlib module alias
            const std::string& moduleName = node.name;
            if (!nevaarize::isKnownStdlibModuleName(moduleName)) {
                throw std::runtime_error("Unknown stdlib module '" + moduleName + "'");
            }
            stdlibAliases[moduleName] = moduleName;
            if (!node.paramNames.empty()) {
                const std::string& alias = node.paramNames[0];
                stdlibAliases[alias] = moduleName;
            }
            break;
        }
        
        case NodeType::STRUCT_DECL: {
            StructInfo info;
            info.fieldNames = node.paramNames;
            info.fieldTypes = node.paramTypes;
            info.size = node.paramNames.size();
            info.structId = jit_register_struct_meta(info.fieldNames);
            structs[node.name] = info;
            break;
        }
        
        case NodeType::IMPORT_FILE: {
            // Full file import implementation
            if (node.paramNames.empty()) break;
            
            const std::string& filePath = node.name;
            const std::string& alias = node.paramNames[0];
            
            // Circular import detection
            if (importedFiles.count(filePath)) {
                break; // Already imported
            }
            
            // Resolve path relative to the source file's directory
            std::string fullPath = filePath;
            if (!nevaarize::path_util::isAbsolute(fullPath)) {
                if (!sourceDir.empty()) {
                    fullPath = nevaarize::path_util::joinPath(sourceDir, filePath);
                } else {
                    fullPath = nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), filePath);
                }
            }
            
            // Check if file exists and fail loudly when missing
            if (!nevaarize::path_util::exists(fullPath)) {
                throw std::runtime_error("Imported file not found: " + filePath);
            }
            
            // Read file content
            std::string source;
            if (!nevaarize::stdio_io::readFile(fullPath, source)) {
                throw std::runtime_error("Failed to open imported file: " + filePath);
            }
            
            // Mark as imported before parsing (prevent circular)
            importedFiles.insert(filePath);
            
            // Parse imported file
            Lexer lexer(source);
            auto tokens = lexer.tokenize();
            if (!lexer.errors().empty()) {
                throw std::runtime_error("Lexical error in imported file: " + filePath);
            }
            
            Parser parser(tokens, source);
            parser.parse();
            if (parser.hasErrors()) {
                throw std::runtime_error("Parse error in imported file: " + filePath);
            }
            AST importedAST = std::move(parser.getAST());  // Move ownership
            
            // Store AST to keep it alive
            importedASTs[alias] = std::move(importedAST);
            const AST& storedAST = importedASTs[alias];
            noteAstSource(&storedAST, fullPath, 0);
            
            // Store module info
            ModuleInfo modInfo;
            modInfo.filePath = fullPath;
            
            
            // Compile top-level functions, structs, and imports from imported file
            std::string prevSourceDir = sourceDir;
            sourceDir = nevaarize::path_util::parentPath(fullPath);

            const ASTNode& root = storedAST.get(storedAST.root());
            for (NodeIndex childIdx : root.children) {
                const ASTNode& child = storedAST.get(childIdx);
                
                if (child.type == NodeType::FUNC_DECL || child.type == NodeType::ASYNC_FUNC_DECL) {
                    // Register function with namespace prefix
                    std::string namespacedName = alias + "_" + child.name;
                    
                    // Store function info with source AST pointer
                    FuncInfo info;
                    info.bodyIndex = child.left;
                    info.paramNames = child.paramNames;
                    info.paramTypes = child.paramTypes;
                    info.returnType = child.declaredType;
                    info.isTyped = child.hasTypeAnnotations;
                    info.isCompiled = false;
                    info.isAsync = (child.type == NodeType::ASYNC_FUNC_DECL);
                    info.queued = false;
                    info.compiledOffset = 0;
                    info.sourceAST = &storedAST;  // Point to stored AST
                    info.modulePrefix = alias + "_";
                    
                    userFunctions[namespacedName] = info;
                    if (userFunctions.find(child.name) == userFunctions.end()) {
                        userFunctions[child.name] = info;
                    }
                    modInfo.exportedFunctions[child.name] = childIdx;
                } else if (child.type == NodeType::STRUCT_DECL) {
                    StructInfo sInfo;
                    sInfo.fieldNames = child.paramNames;
                    sInfo.fieldTypes = child.paramTypes;
                    sInfo.size = child.paramNames.size();
                    sInfo.structId = jit_register_struct_meta(sInfo.fieldNames);
                    structs[child.name] = sInfo;
                    structs[alias + "_" + child.name] = sInfo;
                } else if (child.type == NodeType::IMPORT_STDLIB) {
                    if (!nevaarize::isKnownStdlibModuleName(child.name)) {
                        throw std::runtime_error("Unknown stdlib module '" + child.name + "'");
                    }
                    if (!child.paramNames.empty()) {
                        std::string moduleName = child.name;
                        std::string subAlias = child.paramNames[0];
                        stdlibAliases[subAlias] = moduleName;
                    }
                } else if (child.type == NodeType::IMPORT_FILE) {
                    compileStatement(storedAST, childIdx);
                }
            }
            
            sourceDir = prevSourceDir;
            modules[alias] = modInfo;
            break;
        }
        
        case NodeType::ASYNC_FUNC_DECL: {
            compileFuncDecl(ast, idx, true);
            break;
        }
        
        default:
            throw std::runtime_error("Unsupported statement node type in JIT compiler");
    }

    // Clear temporary slot values that are dead at this statement boundary so
    // future safepoint frame scans cannot retain unreachable objects in stale slots.
    // Reclaim temporary slots for reuse by subsequent statements after cleanup.
    const int32_t slotsAfter = nextStackSlot;
    if (slotsAfter > slotsBefore) {
        std::unordered_set<int32_t> persistentSlots;
        int32_t persistentEnd = slotsBefore;
        auto recordPersistentOffset = [&](int32_t offset) {
            persistentSlots.insert(offset);
            int32_t absSlot = ((-offset) + 15) & ~15;
            if (absSlot > persistentEnd) persistentEnd = absSlot;
        };
        for (const auto& entry : variables) {
            recordPersistentOffset(entry.second.stackOffset);
            recordPersistentOffset(entry.second.stackOffset + 8);
        }
        for (const auto& entry : inlineArrays) {
            if (!entry.second.slotsAllocated) continue;
            for (const auto& slotPair : entry.second.slots) {
                recordPersistentOffset(slotPair.first);
                recordPersistentOffset(slotPair.second);
            }
        }
        for (const auto& spill : spilledRegStack) {
            int32_t absSlot = ((-spill.stackSlot) + 15) & ~15;
            if (absSlot > persistentEnd) persistentEnd = absSlot;
        }
        bool hasDeadSlot = false;
        for (int32_t slot = slotsBefore + 16; slot <= slotsAfter; slot += 16) {
            int32_t offset = -slot;
            if (!persistentSlots.count(offset) || !persistentSlots.count(offset + 8)) {
                hasDeadSlot = true;
                break;
            }
        }
        if (hasDeadSlot) {
            CodeBuffer& buf = codegen.getCode();
            emitXorReg(buf, X64Reg::RAX);
            for (int32_t slot = slotsBefore + 16; slot <= slotsAfter; slot += 16) {
                int32_t offset = -slot;
                if (persistentSlots.count(offset) && persistentSlots.count(offset + 8)) continue;
                emitStoreDisp32(buf, X64Reg::RBP, offset, X64Reg::RAX);
            }
        }
        nextStackSlot = persistentEnd > slotsBefore ? persistentEnd : slotsBefore;
    }
}

// Compile if/else statement
void JIT::compileIf(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();

    auto intersectSet = [](std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
        for (auto it = a.begin(); it != a.end(); ) {
            if (b.count(*it) == 0) it = a.erase(it);
            else ++it;
        }
    };
    
    // Compile condition. Static integer comparisons branch directly.
    size_t jzPatch = 0;
    bool directCmp = false;
    if (!disableOptimizations && node.left != INVALID_NODE) {
        const ASTNode& condNode = ast.get(node.left);
        if (condNode.type == NodeType::BINARY_OP && condNode.left != INVALID_NODE && condNode.right != INVALID_NODE &&
            isStaticInt(ast, condNode.left) && isStaticInt(ast, condNode.right)) {
            uint8_t falseJcc = 0;
            switch (condNode.binaryOp) {
                case BinaryOp::EQ: falseJcc = 0x85; break;
                case BinaryOp::NEQ: falseJcc = 0x84; break;
                case BinaryOp::LT: falseJcc = 0x8D; break;
                case BinaryOp::GT: falseJcc = 0x8E; break;
                case BinaryOp::LTE: falseJcc = 0x8F; break;
                case BinaryOp::GTE: falseJcc = 0x8C; break;
                default: break;
            }
            if (falseJcc != 0) {
                JITValue lv = compileExpr(ast, condNode.left);
                const ASTNode& rightNode = ast.get(condNode.right);
                JITValue rv{};
                bool rightImm = false;
                int64_t imm = 0;
                if (rightNode.type == NodeType::LITERAL_INT) {
                    imm = std::get<int64_t>(rightNode.literal.data);
                    if (imm >= INT32_MIN && imm <= INT32_MAX) rightImm = true;
                }
                if (!rightImm) rv = compileExpr(ast, condNode.right);
                if (rightImm) {
                    emitCmpRegImm32Raw(buf, lv.valueReg, static_cast<int32_t>(imm));
                } else {
                    emitCmpRegReg64Raw(buf, lv.valueReg, rv.valueReg);
                }
                buf.emit8(0x0F); buf.emit8(falseJcc);
                jzPatch = buf.getOffset(); buf.emit32(0);
                freeReg(lv.valueReg);
                if (lv.typeReg != X64Reg::RSP) freeReg(lv.typeReg);
                if (!rightImm) {
                    if (rv.valueReg != lv.valueReg) freeReg(rv.valueReg);
                    if (rv.typeReg != X64Reg::RSP) freeReg(rv.typeReg);
                }
                directCmp = true;
            }
        }
    }
    if (!directCmp) {
        JITValue cond = compileExpr(ast, node.left);
        X64Reg condReg = cond.valueReg;

        // Normalize float -0.0 to falsy before testing truthiness when the
        // condition is not statically integer-typed.
        bool condHigh = static_cast<uint8_t>(condReg) >= 8;
        if (!isStaticInt(ast, node.left)) {
            bool condTypeHigh = static_cast<uint8_t>(cond.typeReg) >= 8;
            buf.emit8(0x48 | (condTypeHigh ? 0x01 : 0));
            buf.emit8(0x83); buf.emit8(0xF8 | (static_cast<uint8_t>(cond.typeReg) & 0x7)); buf.emit8(1);
            buf.emit8(0x75); size_t notFloatCond = buf.getOffset(); buf.emit8(0);
            buf.emit8(0x48 | (condHigh ? 0x01 : 0));
            buf.emit8(0xD1); buf.emit8(0xE0 | (static_cast<uint8_t>(condReg) & 0x7));
            buf.patch8(notFloatCond, static_cast<uint8_t>(buf.getOffset() - (notFloatCond + 1)));
        }
        
        // test condReg, condReg
        buf.emit8(0x48 | (condHigh ? 0x05 : 0));
        buf.emit8(0x85);
        buf.emit8(0xC0 | ((static_cast<uint8_t>(condReg) & 0x7) << 3) | 
                  (static_cast<uint8_t>(condReg) & 0x7));
        
        freeReg(cond.valueReg);
        freeReg(cond.typeReg);
        
        // jz else_or_end (jump if zero/false)
        buf.emit8(0x0F);
        buf.emit8(0x84);
        jzPatch = buf.getOffset();
        buf.emit32(0); // Placeholder for jump offset
    }

    auto preInt = knownIntVars;
    auto preNonNeg = knownNonNegVars;
    auto prePositive = knownPositiveVars;
    auto preFloat = knownFloatVars;
    auto preStr = knownStringVars;
    auto preIntArr = knownIntArrayVars;
    auto prePackedArr = knownPackedIntArrayVars;
    auto preStruct = knownStructVars;
    auto intersectStructMap = [](std::unordered_map<std::string, std::string>& target,
                                 const std::unordered_map<std::string, std::string>& other) {
        for (auto it = target.begin(); it != target.end(); ) {
            auto oit = other.find(it->first);
            if (oit == other.end() || oit->second != it->second) it = target.erase(it);
            else ++it;
        }
    };

    auto refineNonNegFromCondition = [&](bool whenTrue, std::unordered_set<std::string>& nonNeg,
                                         std::unordered_set<std::string>& positive) {
        if (node.left == INVALID_NODE) return;
        const ASTNode& condNode = ast.get(node.left);
        if (condNode.type != NodeType::BINARY_OP || condNode.left == INVALID_NODE ||
            condNode.right == INVALID_NODE) return;
        const ASTNode& lhs = ast.get(condNode.left);
        const ASTNode& rhs = ast.get(condNode.right);
        const std::string* varName = nullptr;
        BinaryOp op = condNode.binaryOp;
        if (lhs.type == NodeType::IDENTIFIER && rhs.type == NodeType::LITERAL_INT &&
            std::get<int64_t>(rhs.literal.data) == 0) {
            varName = &lhs.name;
        } else if (rhs.type == NodeType::IDENTIFIER && lhs.type == NodeType::LITERAL_INT &&
                   std::get<int64_t>(lhs.literal.data) == 0) {
            varName = &rhs.name;
            switch (op) {
                case BinaryOp::LT: op = BinaryOp::GT; break;
                case BinaryOp::GT: op = BinaryOp::LT; break;
                case BinaryOp::LTE: op = BinaryOp::GTE; break;
                case BinaryOp::GTE: op = BinaryOp::LTE; break;
                default: break;
            }
        }
        if (!varName) return;
        bool nonNegative = false;
        bool strictlyPositive = false;
        if (whenTrue) {
            if (op == BinaryOp::GTE || op == BinaryOp::EQ) nonNegative = true;
            else if (op == BinaryOp::GT) { nonNegative = true; strictlyPositive = true; }
        } else {
            if (op == BinaryOp::LT) nonNegative = true;
            else if (op == BinaryOp::LTE) { nonNegative = true; strictlyPositive = true; }
        }
        if (nonNegative) nonNeg.insert(*varName);
        if (strictlyPositive) positive.insert(*varName);
    };

    auto thenNonNegEntry = preNonNeg;
    auto thenPositiveEntry = prePositive;
    refineNonNegFromCondition(true, thenNonNegEntry, thenPositiveEntry);
    knownNonNegVars = thenNonNegEntry;
    knownPositiveVars = thenPositiveEntry;

    // Compile then block
    if (node.right != INVALID_NODE) {
        compileStatement(ast, node.right);
    }
    
    // Check if there's an else block
    if (node.extra != INVALID_NODE) {
        auto thenInt = std::move(knownIntVars);
        auto thenNonNeg = std::move(knownNonNegVars);
        auto thenPositive = std::move(knownPositiveVars);
        auto thenFloat = std::move(knownFloatVars);
        auto thenStr = std::move(knownStringVars);
        auto thenIntArr = std::move(knownIntArrayVars);
        auto thenPackedArr = std::move(knownPackedIntArrayVars);
        auto thenStruct = std::move(knownStructVars);
        auto elseNonNegEntry = preNonNeg;
        auto elsePositiveEntry = prePositive;
        refineNonNegFromCondition(false, elseNonNegEntry, elsePositiveEntry);
        knownIntVars = preInt;
        knownNonNegVars = elseNonNegEntry;
        knownPositiveVars = elsePositiveEntry;
        knownFloatVars = preFloat;
        knownStringVars = preStr;
        knownIntArrayVars = preIntArr;
        knownPackedIntArrayVars = prePackedArr;
        knownStructVars = preStruct;

        // jmp end (skip else block)
        buf.emit8(0xE9);
        size_t jmpPatch = buf.getOffset();
        buf.emit32(0); // Placeholder
        
        // Patch the jz to jump here (else block)
        size_t elseStart = buf.getOffset();
        int32_t jzOffset = static_cast<int32_t>(elseStart - (jzPatch + 4));
        buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));
        
        // Compile else block
        compileStatement(ast, node.extra);

        intersectSet(knownIntVars, thenInt);
        intersectSet(knownNonNegVars, thenNonNeg);
        intersectSet(knownPositiveVars, thenPositive);
        intersectSet(knownFloatVars, thenFloat);
        intersectSet(knownStringVars, thenStr);
        intersectSet(knownIntArrayVars, thenIntArr);
        intersectSet(knownPackedIntArrayVars, thenPackedArr);
        intersectStructMap(knownStructVars, thenStruct);
        
        // Patch the jmp to jump here (end)
        size_t endPos = buf.getOffset();
        int32_t jmpOffset = static_cast<int32_t>(endPos - (jmpPatch + 4));
        buf.patch32(jmpPatch, static_cast<uint32_t>(jmpOffset));
    } else {
        auto postNonNeg = preNonNeg;
        auto postPositive = prePositive;
        refineNonNegFromCondition(false, postNonNeg, postPositive);
        intersectSet(knownIntVars, preInt);
        intersectSet(knownNonNegVars, postNonNeg);
        intersectSet(knownPositiveVars, postPositive);
        intersectSet(knownFloatVars, preFloat);
        intersectSet(knownStringVars, preStr);
        intersectSet(knownIntArrayVars, preIntArr);
        intersectSet(knownPackedIntArrayVars, prePackedArr);
        intersectStructMap(knownStructVars, preStruct);

        // No else block - patch jz to jump to end
        size_t endPos = buf.getOffset();
        int32_t jzOffset = static_cast<int32_t>(endPos - (jzPatch + 4));
        buf.patch32(jzPatch, static_cast<uint32_t>(jzOffset));
    }
}

// Compile while loop
static bool astNodeReferencesName(const AST& ast, NodeIndex idx, const std::string& name) {
    if (idx == INVALID_NODE || idx >= ast.size()) return false;
    const ASTNode& node = ast.get(idx);
    if (node.type == NodeType::IDENTIFIER && node.name == name) return true;
    if (astNodeReferencesName(ast, node.left, name)) return true;
    if (astNodeReferencesName(ast, node.right, name)) return true;
    if (astNodeReferencesName(ast, node.extra, name)) return true;
    for (NodeIndex child : node.children) {
        if (astNodeReferencesName(ast, child, name)) return true;
    }
    return false;
}

void JIT::compileWhile(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();

    // Invalidate static type assumptions for variables mutated to non-matching types inside the loop
    invalidateLoopStaticTypes(ast, node.right);
    auto loopEntryInt = knownIntVars;
    auto loopEntryNonNeg = knownNonNegVars;
    auto loopEntryPositive = knownPositiveVars;
    auto loopEntryFloat = knownFloatVars;
    auto loopEntryStr = knownStringVars;
    auto loopEntryIntArr = knownIntArrayVars;
    auto loopEntryPackedArr = knownPackedIntArrayVars;
    
    // Scan AST to detect function calls, throws, nested loops, and variable frequency
    std::unordered_map<std::string, int> varFreq;
    bool loopHasCalls = false;
    bool loopHasNestedLoops = false;
    bool loopHasInlinePushCall = false;

    auto isStaticallyInlineMemberAccess = [&](const ASTNode& memberNode) -> bool {
        if (memberNode.left != INVALID_NODE) {
            const ASTNode& objNode = ast.get(memberNode.left);
            if (objNode.type == NodeType::IDENTIFIER) {
                auto aliasIt = stdlibAliases.find(objNode.name);
                if (aliasIt != stdlibAliases.end() && aliasIt->second == "math" &&
                    (memberNode.name == "PI" || memberNode.name == "pi" ||
                     memberNode.name == "E" || memberNode.name == "e")) {
                    return true;
                }
                if (knownStructVars.count(objNode.name) > 0) return true;
            }
        }
        std::unordered_set<int32_t> distinctIndices;
        for (const auto& [name, info] : structs) {
            for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                if (info.fieldNames[i] == memberNode.name) {
                    distinctIndices.insert(static_cast<int32_t>(i));
                    break;
                }
            }
        }
        if (memberNode.name == "length" && distinctIndices.empty()) return true;
        return distinctIndices.size() == 1;
    };

    auto isStaticallyInlineMemberAssign = [&](const ASTNode& memberNode) -> bool {
        std::unordered_set<int32_t> distinctIndices;
        for (const auto& [name, info] : structs) {
            for (size_t i = 0; i < info.fieldNames.size(); ++i) {
                if (info.fieldNames[i] == memberNode.name) {
                    distinctIndices.insert(static_cast<int32_t>(i));
                    break;
                }
            }
        }
        return distinctIndices.size() == 1;
    };

    auto isConstantSafeDivMod = [&](const ASTNode& candidate) -> bool {
        if (candidate.type != NodeType::BINARY_OP ||
            (candidate.binaryOp != BinaryOp::DIV && candidate.binaryOp != BinaryOp::MOD)) {
            return false;
        }
        if (candidate.right == INVALID_NODE) return false;
        const ASTNode& rhs = ast.get(candidate.right);
        if (rhs.type != NodeType::LITERAL_INT) return false;
        int64_t value = std::get<int64_t>(rhs.literal.data);
        if (value <= 0 || value > 2147483647LL) return false;
        return candidate.left != INVALID_NODE;
    };

    std::function<void(NodeIndex)> scanAST = [&](NodeIndex currIdx) {
        if (currIdx == INVALID_NODE) return;
        const ASTNode& currNode = ast.get(currIdx);
        if (currNode.type == NodeType::CALL) {
            bool inlinePush = false;
            bool inlineStringMethod = false;
            if (currNode.left != INVALID_NODE) {
                const ASTNode& calleeNode = ast.get(currNode.left);
                if (calleeNode.type == NodeType::MEMBER_ACCESS && calleeNode.name == "push" &&
                    !disableOptimizations) {
                    inlinePush = true;
                    loopHasInlinePushCall = true;
                    if (calleeNode.left != INVALID_NODE) scanAST(calleeNode.left);
                } else if (calleeNode.type == NodeType::MEMBER_ACCESS &&
                           (calleeNode.name == "charCodeAt" || calleeNode.name == "CharCodeAt") &&
                           calleeNode.left != INVALID_NODE && !disableOptimizations) {
                    const ASTNode& aliasNode = ast.get(calleeNode.left);
                    auto aliasIt = aliasNode.type == NodeType::IDENTIFIER
                        ? stdlibAliases.find(aliasNode.name) : stdlibAliases.end();
                    if (aliasIt != stdlibAliases.end() && aliasIt->second == "string") {
                        inlineStringMethod = true;
                        scanAST(calleeNode.left);
                    } else {
                        loopHasCalls = true;
                        scanAST(currNode.left);
                    }
                } else if (currNode.left != INVALID_NODE && ast.get(currNode.left).type == NodeType::IDENTIFIER &&
                           !disableOptimizations) {
                    std::string resolvedName = resolveUserFunctionName(ast.get(currNode.left).name);
                    if (resolvedName.empty()) resolvedName = ast.get(currNode.left).name;
                    std::unordered_set<std::string> inlineVisiting;
                    if (isPureInlineFunction(resolvedName, inlineVisiting)) {
                        inlineStringMethod = true;
                    } else {
                        loopHasCalls = true;
                        scanAST(currNode.left);
                    }
                } else {
                    loopHasCalls = true;
                    scanAST(currNode.left);
                }
            }
            if (!inlinePush && !inlineStringMethod) {
                scanAST(currNode.right);
                scanAST(currNode.extra);
            }
            for (NodeIndex child : currNode.children) {
                scanAST(child);
            }
            return;
        }
        if (currNode.type == NodeType::MEMBER_ACCESS) {
            if (!isStaticallyInlineMemberAccess(currNode)) loopHasCalls = true;
        } else if (currNode.type == NodeType::MEMBER_ASSIGN) {
            if (!isStaticallyInlineMemberAssign(currNode)) loopHasCalls = true;
        } else if (currNode.type == NodeType::THROW_STMT ||
                   currNode.type == NodeType::TRY_STMT ||
                   currNode.type == NodeType::RETURN_STMT ||
                   currNode.type == NodeType::AWAIT_EXPR ||
                   (currNode.type == NodeType::BINARY_OP &&
                    (currNode.binaryOp == BinaryOp::DIV || currNode.binaryOp == BinaryOp::MOD) &&
                    !isConstantSafeDivMod(currNode))) {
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
        for (NodeIndex child : currNode.children) {
            scanAST(child);
        }
    };
    scanAST(node.right);
    scanAST(node.left);
    if (disableOptimizations) {
        loopHasCalls = true;
    }

    // Simple Loop Variable Pinning (e.g. while (i < limit)) - only if loop has no function calls and both are static ints
    const ASTNode& cond = ast.get(node.left);
    std::string pinnedCounter, pinnedLimit;
    VarLocation oldCounterLoc, oldLimitLoc;
    bool counterPinned = false, limitPinned = false;
    bool counterNewPin = false, limitNewPin = false;
    X64Reg counterPinReg = X64Reg::R12;
    X64Reg limitPinReg = X64Reg::R13;
    const X64Reg pinPool[] = {X64Reg::R12, X64Reg::R13, X64Reg::R14,
                              X64Reg::R15, X64Reg::RBX};
    auto findFreePinRegister = [&]() -> X64Reg {
        for (X64Reg reg : pinPool) {
            if (!regInUse[static_cast<int>(reg)] && !regPinned[static_cast<int>(reg)]) {
                return reg;
            }
        }
        return X64Reg::RSP;
    };

    if (!loopHasCalls) {
        // Detect i < limit or i > limit pattern for statically known integer operands
        if (cond.type == NodeType::BINARY_OP && (cond.binaryOp == BinaryOp::LT || cond.binaryOp == BinaryOp::GT)) {
            const ASTNode& leftNode = ast.get(cond.left);
            const ASTNode& rightNode = ast.get(cond.right);

            if (leftNode.type == NodeType::IDENTIFIER && variables.count(leftNode.name) && knownIntVars.count(leftNode.name) > 0) {
                pinnedCounter = leftNode.name;
                VarLocation loc = variables[pinnedCounter];
                if (loc.isRegister && !loc.isXMMRegister && regPinned[static_cast<int>(loc.reg)]) {
                    oldCounterLoc = loc;
                    counterPinReg = loc.reg;
                    counterPinned = true;
                    counterNewPin = false;
                } else if (!loc.isRegister && !loc.isXMMRegister) {
                    X64Reg chosen = findFreePinRegister();
                    if (chosen != X64Reg::RSP) {
                        oldCounterLoc = loc;
                        VarLocation pinnedLoc = loc;
                        pinnedLoc.isRegister = true;
                        pinnedLoc.reg = chosen;
                        variables[pinnedCounter] = pinnedLoc;
                        counterPinned = true;
                        counterNewPin = true;
                        counterPinReg = chosen;
                        emitLoadDisp32(buf, chosen, X64Reg::RBP, oldCounterLoc.stackOffset);
                        regInUse[static_cast<int>(chosen)] = true;
                        regPinned[static_cast<int>(chosen)] = true;
                    }
                }
            }

            if (rightNode.type == NodeType::IDENTIFIER && variables.count(rightNode.name) && knownIntVars.count(rightNode.name) > 0 &&
                rightNode.name != pinnedCounter) {
                pinnedLimit = rightNode.name;
                VarLocation loc = variables[pinnedLimit];
                if (loc.isRegister && !loc.isXMMRegister && regPinned[static_cast<int>(loc.reg)]) {
                    oldLimitLoc = loc;
                    limitPinReg = loc.reg;
                    limitPinned = true;
                    limitNewPin = false;
                } else if (!loc.isRegister && !loc.isXMMRegister) {
                    X64Reg chosen = findFreePinRegister();
                    if (chosen != X64Reg::RSP) {
                        oldLimitLoc = loc;
                        VarLocation pinnedLoc = loc;
                        pinnedLoc.isRegister = true;
                        pinnedLoc.reg = chosen;
                        variables[pinnedLimit] = pinnedLoc;
                        limitPinned = true;
                        limitNewPin = true;
                        limitPinReg = chosen;
                        emitLoadDisp32(buf, chosen, X64Reg::RBP, oldLimitLoc.stackOffset);
                        regInUse[static_cast<int>(chosen)] = true;
                        regPinned[static_cast<int>(chosen)] = true;
                    }
                }
            }
        }
    }

    varFreq.erase(pinnedCounter);
    varFreq.erase(pinnedLimit);
    
