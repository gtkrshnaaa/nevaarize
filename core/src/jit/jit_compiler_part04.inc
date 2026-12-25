    std::unordered_set<std::string> invalid;
    std::function<void(NodeIndex, const std::string&)> checkExpr = [&](NodeIndex rootIdx, const std::string& selfName) {
        if (rootIdx == INVALID_NODE || rootIdx >= ast.size()) return;
        std::vector<NodeIndex> work;
        work.push_back(rootIdx);
        std::vector<char> seen(ast.size(), 0);
        while (!work.empty()) {
            NodeIndex idx = work.back();
            work.pop_back();
            if (idx == INVALID_NODE || idx >= ast.size() || seen[idx] || !seen.empty() && seen[idx]) continue;
            seen[idx] = 1;
            const ASTNode& n = ast.get(idx);
            if (n.type == NodeType::INDEX_ACCESS && n.left != INVALID_NODE) {
                const ASTNode& leftNode = ast.get(n.left);
                if (leftNode.type == NodeType::IDENTIFIER && candidates.count(leftNode.name)) {
                    if (!candidates.count(leftNode.name) || invalid.count(leftNode.name)) continue;
                    if (leftNode.name == selfName) {
                        invalid.insert(leftNode.name);
                    }
                    if (n.right == INVALID_NODE || n.right >= ast.size()) {
                        invalid.insert(leftNode.name);
                    } else {
                        const ASTNode& idxNode = ast.get(n.right);
                        if (idxNode.type != NodeType::LITERAL_INT) {
                            invalid.insert(leftNode.name);
                        } else {
                            int64_t value = std::get<int64_t>(idxNode.literal.data);
                            if (value < 0 || value >= maxLens[leftNode.name]) {
                                // Out-of-range constant reads still work through the runtime check.
                            }
                        }
                    }
                    continue;
                }
            }
            if (n.type == NodeType::IDENTIFIER && candidates.count(n.name)) {
                invalid.insert(n.name);
            }
            if (n.type == NodeType::VAR_ASSIGN && candidates.count(n.name)) {
                if (n.left == INVALID_NODE || n.left >= ast.size() ||
                    ast.get(n.left).type != NodeType::ARRAY_LITERAL) {
                    invalid.insert(n.name);
                } else {
                    const ASTNode& lit = ast.get(n.left);
                    for (NodeIndex child : lit.children) {
                        std::vector<NodeIndex> subStack;
                        subStack.push_back(child);
                        std::vector<char> subSeen(ast.size(), 0);
                        while (!subStack.empty()) {
                            NodeIndex sIdx = subStack.back();
                            subStack.pop_back();
                            if (sIdx == INVALID_NODE || sIdx >= ast.size() || subSeen[sIdx]) continue;
                            subSeen[sIdx] = 1;
                            const ASTNode& sn = ast.get(sIdx);
                            if (sn.type == NodeType::IDENTIFIER && sn.name == selfName) invalid.insert(selfName);
                            if (sn.left != INVALID_NODE) subStack.push_back(sn.left);
                            if (sn.right != INVALID_NODE) subStack.push_back(sn.right);
                            if (sn.extra != INVALID_NODE) subStack.push_back(sn.extra);
                            for (NodeIndex c : sn.children) if (c != INVALID_NODE) subStack.push_back(c);
                        }
                    }
                    continue;
                }
            }
            if (n.left != INVALID_NODE) work.push_back(n.left);
            if (n.right != INVALID_NODE) work.push_back(n.right);
            if (n.extra != INVALID_NODE) work.push_back(n.extra);
            for (NodeIndex child : n.children) if (child != INVALID_NODE) work.push_back(child);
        }
    };

    // Validate every candidate independently; a candidate used by another
    // candidate's initializer is tolerated through the nested expression scan.
    std::vector<char> seenOuter(ast.size(), 0);
    std::vector<NodeIndex> outer;
    outer.push_back(bodyIndex);
    while (!outer.empty()) {
        NodeIndex idx = outer.back();
        outer.pop_back();
        if (idx == INVALID_NODE || idx >= ast.size() || seenOuter[idx]) continue;
        seenOuter[idx] = 1;
        const ASTNode& node = ast.get(idx);
        if (node.type == NodeType::VAR_ASSIGN && candidates.count(node.name)) {
            if (node.left == INVALID_NODE || node.left >= ast.size() ||
                ast.get(node.left).type != NodeType::ARRAY_LITERAL) {
                invalid.insert(node.name);
            } else {
                // Check RHS element expressions for forbidden escapes or self references.
                const ASTNode& lit = ast.get(node.left);
                for (NodeIndex child : lit.children) {
                    if (child == INVALID_NODE || child >= ast.size()) continue;
                    std::vector<NodeIndex> sub;
                    sub.push_back(child);
                    std::vector<char> subSeen(ast.size(), 0);
                    while (!sub.empty()) {
                        NodeIndex si = sub.back(); sub.pop_back();
                        if (si == INVALID_NODE || si >= ast.size() || subSeen[si]) continue;
                        subSeen[si] = 1;
                        const ASTNode& sn = ast.get(si);
                        if (sn.type == NodeType::IDENTIFIER && candidates.count(sn.name)) {
                            invalid.insert(sn.name);
                        }
                        if (sn.type == NodeType::INDEX_ACCESS && sn.left != INVALID_NODE &&
                            ast.get(sn.left).type == NodeType::IDENTIFIER &&
                            ast.get(sn.left).name == node.name) {
                            invalid.insert(node.name);
                        }
                        if (sn.left != INVALID_NODE) sub.push_back(sn.left);
                        if (sn.right != INVALID_NODE) sub.push_back(sn.right);
                        if (sn.extra != INVALID_NODE) sub.push_back(sn.extra);
                        for (NodeIndex c : sn.children) if (c != INVALID_NODE) sub.push_back(c);
                    }
                }
            }
        } else if (node.type == NodeType::INDEX_ACCESS && node.left != INVALID_NODE) {
            const ASTNode& leftNode = ast.get(node.left);
            if (leftNode.type == NodeType::IDENTIFIER && candidates.count(leftNode.name)) {
                const std::string& cname = leftNode.name;
                if (node.right == INVALID_NODE || node.right >= ast.size() ||
                    ast.get(node.right).type != NodeType::LITERAL_INT) {
                    invalid.insert(cname);
                }
                // Traverse only the index expression; the receiver identifier is consumed here.
                if (node.right != INVALID_NODE) outer.push_back(node.right);
                if (node.extra != INVALID_NODE) outer.push_back(node.extra);
                continue;
            }
        } else if (node.type == NodeType::IDENTIFIER && candidates.count(node.name)) {
            invalid.insert(node.name);
        } else if (node.type == NodeType::INDEX_ASSIGN && node.left != INVALID_NODE) {
            const ASTNode& leftNode = ast.get(node.left);
            if (leftNode.type == NodeType::IDENTIFIER && candidates.count(leftNode.name)) {
                invalid.insert(leftNode.name);
            }
        } else if (node.type == NodeType::VAR_ASSIGN && candidates.count(node.name)) {
            // handled above
        }
        if (node.left != INVALID_NODE) outer.push_back(node.left);
        if (node.right != INVALID_NODE) outer.push_back(node.right);
        if (node.extra != INVALID_NODE) outer.push_back(node.extra);
        for (NodeIndex child : node.children) if (child != INVALID_NODE) outer.push_back(child);
    }

    // Infer integer-typed local variables so scalarized integer arrays can
    // omit per-element type traffic entirely.
    std::unordered_map<std::string, std::vector<NodeIndex>> assignsByName;
    std::vector<NodeIndex> allNodes;
    std::vector<char> allSeen(ast.size(), 0);
    allNodes.push_back(bodyIndex);
    while (!allNodes.empty()) {
        NodeIndex idx = allNodes.back();
        allNodes.pop_back();
        if (idx == INVALID_NODE || idx >= ast.size() || allSeen[idx]) continue;
        allSeen[idx] = 1;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::VAR_ASSIGN && n.left != INVALID_NODE) {
            assignsByName[n.name].push_back(n.left);
        }
        if (n.left != INVALID_NODE) allNodes.push_back(n.left);
        if (n.right != INVALID_NODE) allNodes.push_back(n.right);
        if (n.extra != INVALID_NODE) allNodes.push_back(n.extra);
        for (NodeIndex c : n.children) if (c != INVALID_NODE) allNodes.push_back(c);
    }
    std::unordered_set<std::string> intVars;
    auto isIntExpr = [&](NodeIndex exprIdx, const std::unordered_set<std::string>& knownInts, auto& self) -> bool {
        if (exprIdx == INVALID_NODE || exprIdx >= ast.size()) return false;
        const ASTNode& n = ast.get(exprIdx);
        switch (n.type) {
            case NodeType::LITERAL_INT:
            case NodeType::LITERAL_BOOL:
                return true;
            case NodeType::IDENTIFIER:
                return knownInts.count(n.name) > 0;
            case NodeType::UNARY_OP:
                if (n.unaryOp == UnaryOp::NOT || n.unaryOp == UnaryOp::BIT_NOT || n.unaryOp == UnaryOp::NEG)
                    return self(n.left, knownInts, self);
                return false;
            case NodeType::BINARY_OP:
                switch (n.binaryOp) {
                    case BinaryOp::ADD: case BinaryOp::SUB: case BinaryOp::MUL:
                    case BinaryOp::DIV: case BinaryOp::MOD: case BinaryOp::LT:
                    case BinaryOp::GT: case BinaryOp::LTE: case BinaryOp::GTE:
                    case BinaryOp::EQ: case BinaryOp::NEQ: case BinaryOp::AND:
                    case BinaryOp::OR: case BinaryOp::BIT_AND: case BinaryOp::BIT_OR:
                    case BinaryOp::BIT_XOR: case BinaryOp::SHL: case BinaryOp::SHR:
                        return self(n.left, knownInts, self) && self(n.right, knownInts, self);
                    default:
                        return false;
                }
            case NodeType::CALL: {
                if (n.left == INVALID_NODE || n.left >= ast.size()) return false;
                const ASTNode& callee = ast.get(n.left);
                if (callee.type == NodeType::IDENTIFIER &&
                    (callee.name == "int" || callee.name == "len" || callee.name == "type")) return true;
                if (callee.type == NodeType::MEMBER_ACCESS &&
                    (callee.name == "charCodeAt" || callee.name == "CharCodeAt" || callee.name == "length" || callee.name == "size"))
                    return true;
                return false;
            }
            default:
                return false;
        }
    };
    for (const auto& entry : assignsByName) {
        if (!entry.second.empty()) intVars.insert(entry.first);
    }
    bool changed = true;
    for (int iter = 0; iter < 32 && changed; ++iter) {
        changed = false;
        std::vector<std::string> remove;
        for (const auto& entry : assignsByName) {
            if (!intVars.count(entry.first)) continue;
            bool allInt = !entry.second.empty();
            for (NodeIndex rhs : entry.second) {
                if (!isIntExpr(rhs, intVars, isIntExpr)) { allInt = false; break; }
            }
            if (!allInt) remove.push_back(entry.first);
        }
        for (const auto& name : remove) {
            intVars.erase(name);
            changed = true;
        }
    }

    for (const std::string& name : candidates) {
        if (invalid.count(name)) continue;
        if (maxLens[name] <= 0) continue;
        InlineArrayInfo info;
        info.maxLen = maxLens[name];
        info.allInt = true;
        for (const auto& entry : assignsByName) {
            if (entry.first != name) continue;
            for (NodeIndex rhs : entry.second) {
                const ASTNode& lit = ast.get(rhs);
                if (lit.type != NodeType::ARRAY_LITERAL) { info.allInt = false; break; }
                for (NodeIndex child : lit.children) {
                    if (!isIntExpr(child, intVars, isIntExpr)) { info.allInt = false; break; }
                }
            }
        }
        inlineArrays[name] = info;
    }
}

bool JIT::analyzeScopedAllocation(const std::string& funcName, const FuncInfo& info) {
    auto cachedResult = scopedAllocationCache.find(funcName);
    if (cachedResult != scopedAllocationCache.end()) return cachedResult->second;
    std::unordered_set<std::string> visiting;
    std::function<bool(const std::string&, const FuncInfo&, bool&)> analyze =
        [&](const std::string& name, const FuncInfo& fi, bool& hasHeap) -> bool {
        hasHeap = false;
        if (fi.isAsync || fi.sourceAST == nullptr || fi.bodyIndex == INVALID_NODE) return false;
        if (visiting.count(name)) return false;
        visiting.insert(name);
        const AST& ast = *fi.sourceAST;
        std::unordered_set<std::string> params(fi.paramNames.begin(), fi.paramNames.end());
        std::unordered_set<std::string> forbiddenGlobals;
        for (const std::string& g : fi.visibleGlobals) {
            if (!params.count(g)) forbiddenGlobals.insert(g);
        }

        std::vector<char> visited(ast.size(), 0);
        std::vector<NodeIndex> stack;
        std::vector<NodeIndex> bodyNodes;
        stack.push_back(fi.bodyIndex);
        while (!stack.empty()) {
            NodeIndex idx = stack.back();
            stack.pop_back();
            if (idx == INVALID_NODE || idx >= ast.size() || visited[idx]) continue;
            visited[idx] = 1;
            bodyNodes.push_back(idx);
            const ASTNode& node = ast.get(idx);
            if (node.left != INVALID_NODE) stack.push_back(node.left);
            if (node.right != INVALID_NODE) stack.push_back(node.right);
            if (node.extra != INVALID_NODE) stack.push_back(node.extra);
            for (NodeIndex ch : node.children) {
                if (ch != INVALID_NODE) stack.push_back(ch);
            }
        }

        auto positionLess = [&](const ASTNode& a, const ASTNode& b) {
            return a.line != b.line ? a.line < b.line : a.column < b.column;
        };
        auto nodeContainsIdentifier = [&](NodeIndex rootIdx, const std::string& ident) {
            std::vector<NodeIndex> st;
            std::vector<char> seen(ast.size(), 0);
            st.push_back(rootIdx);
            while (!st.empty()) {
                NodeIndex cur = st.back();
                st.pop_back();
                if (cur == INVALID_NODE || cur >= ast.size() || seen[cur]) continue;
                seen[cur] = 1;
                const ASTNode& curNode = ast.get(cur);
                if (curNode.type == NodeType::IDENTIFIER && curNode.name == ident) return true;
                if (curNode.left != INVALID_NODE) st.push_back(curNode.left);
                if (curNode.right != INVALID_NODE) st.push_back(curNode.right);
                if (curNode.extra != INVALID_NODE) st.push_back(curNode.extra);
                for (NodeIndex ch : curNode.children) if (ch != INVALID_NODE) st.push_back(ch);
            }
            return false;
        };

        // Determine whether a visible global name is actually shadowed by a local declaration.
        std::vector<std::string> shadowed;
        for (const std::string& g : forbiddenGlobals) {
            const ASTNode* firstAssign = nullptr;
            for (NodeIndex idx : bodyNodes) {
                const ASTNode& node = ast.get(idx);
                if (node.type == NodeType::VAR_ASSIGN && node.name == g) {
                    if (!firstAssign || positionLess(node, *firstAssign)) firstAssign = &node;
                }
            }
            if (!firstAssign) continue;
            bool readBefore = false;
            for (NodeIndex idx : bodyNodes) {
                const ASTNode& node = ast.get(idx);
                if (node.type == NodeType::IDENTIFIER && node.name == g &&
                    positionLess(node, *firstAssign)) {
                    readBefore = true;
                    break;
                }
            }
            if (!readBefore && firstAssign->left != INVALID_NODE &&
                !nodeContainsIdentifier(firstAssign->left, g)) {
                shadowed.push_back(g);
            }
        }
        for (const std::string& g : shadowed) forbiddenGlobals.erase(g);

        std::vector<NodeIndex> returns;
        std::vector<std::pair<std::string, NodeIndex>> assigns;
        static const std::unordered_set<std::string> allowedBuiltins = {
            "int", "float", "bool", "str", "len", "type", "typeof"
        };
        for (NodeIndex idx : bodyNodes) {
            const ASTNode& node = ast.get(idx);
            switch (node.type) {
                case NodeType::AWAIT_EXPR:
                case NodeType::TRY_STMT:
                case NodeType::CATCH_STMT:
                case NodeType::FUNC_DECL:
                case NodeType::ASYNC_FUNC_DECL:
                case NodeType::STRUCT_DECL:
                case NodeType::IMPORT_STDLIB:
                case NodeType::IMPORT_FILE:
                    visiting.erase(name);
                    return false;
                case NodeType::THROW_STMT: {
                    if (node.left == INVALID_NODE) { visiting.erase(name); return false; }
                    const ASTNode& thrown = ast.get(node.left);
                    if (thrown.type != NodeType::LITERAL_STRING &&
                        thrown.type != NodeType::LITERAL_INT &&
                        thrown.type != NodeType::LITERAL_FLOAT &&
                        thrown.type != NodeType::LITERAL_BOOL &&
                        thrown.type != NodeType::LITERAL_NIL) {
                        visiting.erase(name);
                        return false;
                    }
                    break;
                }
                case NodeType::ARRAY_LITERAL:
                case NodeType::MAP_LITERAL:
                case NodeType::LITERAL_STRING:
                    hasHeap = true;
                    break;
                case NodeType::RETURN_STMT:
                    if (node.left != INVALID_NODE) returns.push_back(node.left);
                    break;
                case NodeType::VAR_ASSIGN:
                    if (node.left != INVALID_NODE && !node.name.empty()) {
                        assigns.push_back({node.name, node.left});
                    }
                    break;
                case NodeType::IDENTIFIER:
                    if (forbiddenGlobals.count(node.name)) {
                        visiting.erase(name);
                        return false;
                    }
                    break;
                case NodeType::CALL:
                    if (node.left == INVALID_NODE) { visiting.erase(name); return false; }
                    {
                        const ASTNode& callee = ast.get(node.left);
                        if (callee.type == NodeType::IDENTIFIER) {
                            if (!allowedBuiltins.count(callee.name)) {
                                std::string resolved = resolveUserFunctionName(callee.name);
                                if (resolved.empty()) resolved = callee.name;
                                auto calleeIt = userFunctions.find(resolved);
                                if (calleeIt == userFunctions.end()) {
                                    visiting.erase(name);
                                    return false;
                                }
                                bool calleeHeap = false;
                                if (resolved != name) {
                                    if (!analyze(resolved, calleeIt->second, calleeHeap)) {
                                        visiting.erase(name);
                                        return false;
                                    }
                                }
                                hasHeap = hasHeap || calleeHeap;
                            }
                        }
                    }
                    break;
                default:
                    break;
            }
        }
        if (returns.empty()) { visiting.erase(name); return false; }

        std::unordered_set<std::string> refVars;
        auto exprMayBeRef = [&](NodeIndex idx, auto& self) -> bool {
            if (idx == INVALID_NODE || idx >= ast.size()) return true;
            const ASTNode& n = ast.get(idx);
            switch (n.type) {
                case NodeType::LITERAL_INT:
                case NodeType::LITERAL_FLOAT:
                case NodeType::LITERAL_BOOL:
                case NodeType::LITERAL_NIL:
                    return false;
                case NodeType::LITERAL_STRING:
                case NodeType::ARRAY_LITERAL:
                case NodeType::MAP_LITERAL:
                case NodeType::STRUCT_INIT:
                    return true;
                case NodeType::IDENTIFIER:
                    return refVars.count(n.name) > 0 || params.count(n.name);
                case NodeType::CALL: {
                    if (n.left == INVALID_NODE) return true;
                    const ASTNode& callee = ast.get(n.left);
                    if (callee.type == NodeType::IDENTIFIER) return callee.name == "str";
                    if (callee.type == NodeType::MEMBER_ACCESS) {
                        const std::string& mn = callee.name;
                        if (mn == "charCodeAt" || mn == "CharCodeAt" ||
                            mn == "codePointAt" || mn == "CodePointAt" ||
                            mn == "length" || mn == "Length" ||
                            mn == "byteLength" || mn == "ByteLength" ||
                            mn == "indexOf" || mn == "contains" ||
                            mn == "startsWith" || mn == "endsWith" ||
                            mn == "sum" || mn == "Sum") return false;
                    }
                    return true;
                }
                case NodeType::INDEX_ACCESS:
                    return false;
                case NodeType::UNARY_OP:
                case NodeType::BINARY_OP:
                    if (n.left != INVALID_NODE && self(n.left, self)) return true;
                    if (n.right != INVALID_NODE && self(n.right, self)) return true;
                    return false;
                default:
                    return true;
            }
        };
        bool changed = true;
        for (int iter = 0; iter < 16 && changed; ++iter) {
            changed = false;
            for (const auto& entry : assigns) {
                if (refVars.count(entry.first)) continue;
                if (exprMayBeRef(entry.second, exprMayBeRef)) {
                    refVars.insert(entry.first);
                    changed = true;
                }
            }
        }

        if (!fi.paramNames.empty()) {
            std::unordered_set<std::string> tainted(fi.paramNames.begin(), fi.paramNames.end());
            std::function<bool(NodeIndex, const std::unordered_set<std::string>&)> mayHoldTaintedRef =
                [&](NodeIndex rootIdx, const std::unordered_set<std::string>& names) -> bool {
                auto referencesSet = [&](NodeIndex subIdx) -> bool {
                    std::vector<NodeIndex> checkStack;
                    if (subIdx != INVALID_NODE) checkStack.push_back(subIdx);
                    while (!checkStack.empty()) {
                        NodeIndex cur = checkStack.back();
                        checkStack.pop_back();
                        if (cur == INVALID_NODE || cur >= ast.size()) continue;
                        const ASTNode& curNode = ast.get(cur);
                        if (curNode.type == NodeType::IDENTIFIER && names.count(curNode.name)) return true;
                        if (curNode.left != INVALID_NODE) checkStack.push_back(curNode.left);
                        if (curNode.right != INVALID_NODE) checkStack.push_back(curNode.right);
                        if (curNode.extra != INVALID_NODE) checkStack.push_back(curNode.extra);
                        for (NodeIndex child : curNode.children) {
                            if (child != INVALID_NODE) checkStack.push_back(child);
                        }
                    }
                    return false;
                };
                if (rootIdx == INVALID_NODE || rootIdx >= ast.size()) return false;
                const ASTNode& rootNode = ast.get(rootIdx);
                switch (rootNode.type) {
                    case NodeType::LITERAL_INT:
                    case NodeType::LITERAL_FLOAT:
                    case NodeType::LITERAL_BOOL:
                    case NodeType::LITERAL_NIL:
                    case NodeType::LITERAL_STRING:
                    case NodeType::UNARY_OP:
                    case NodeType::BINARY_OP:
                        return false;
                    case NodeType::IDENTIFIER:
                        return names.count(rootNode.name) > 0;
                    case NodeType::INDEX_ACCESS:
                    case NodeType::MEMBER_ACCESS:
                        return rootNode.left != INVALID_NODE && referencesSet(rootNode.left);
                    case NodeType::ARRAY_LITERAL:
                    case NodeType::MAP_LITERAL:
                        for (NodeIndex child : rootNode.children) {
                            if (child != INVALID_NODE && mayHoldTaintedRef(child, names)) return true;
                        }
                        return false;
                    case NodeType::CALL: {
                        if (rootNode.left == INVALID_NODE) return false;
                        const ASTNode& callee = ast.get(rootNode.left);
                        if (callee.type == NodeType::IDENTIFIER &&
                            (callee.name == "int" || callee.name == "float" ||
                             callee.name == "str" || callee.name == "bool" ||
                             callee.name == "len" || callee.name == "type" ||
                             callee.name == "typeof")) {
                            return false;
                        }
                        if (callee.type == NodeType::MEMBER_ACCESS) {
                            if (callee.left != INVALID_NODE && referencesSet(callee.left)) return true;
                        } else if (referencesSet(rootNode.left)) {
                            return true;
                        }
                        for (NodeIndex child : rootNode.children) {
                            if (child != INVALID_NODE && referencesSet(child)) return true;
                        }
                        return false;
                    }
                    default:
                        return referencesSet(rootIdx);
                }
            };
            bool taintChanged = true;
            for (int iter = 0; iter < 16 && taintChanged; ++iter) {
                taintChanged = false;
                for (NodeIndex idx : bodyNodes) {
                    const ASTNode& node = ast.get(idx);
                    if (node.type != NodeType::VAR_ASSIGN || node.left == INVALID_NODE) continue;
                    if (tainted.count(node.name)) continue;
                    if (mayHoldTaintedRef(node.left, tainted)) {
                        tainted.insert(node.name);
                        taintChanged = true;
                    }
                }
            }
            auto subtreeReferencesTainted = [&](NodeIndex rootIdx) -> bool {
                std::vector<NodeIndex> checkStack;
                if (rootIdx != INVALID_NODE) checkStack.push_back(rootIdx);
                while (!checkStack.empty()) {
                    NodeIndex cur = checkStack.back();
                    checkStack.pop_back();
                    if (cur == INVALID_NODE || cur >= ast.size()) continue;
                    const ASTNode& curNode = ast.get(cur);
                    if (curNode.type == NodeType::IDENTIFIER && tainted.count(curNode.name)) return true;
                    if (curNode.left != INVALID_NODE) checkStack.push_back(curNode.left);
                    if (curNode.right != INVALID_NODE) checkStack.push_back(curNode.right);
                    if (curNode.extra != INVALID_NODE) checkStack.push_back(curNode.extra);
                    for (NodeIndex child : curNode.children) {
                        if (child != INVALID_NODE) checkStack.push_back(child);
                    }
                }
                return false;
            };
            for (NodeIndex idx : bodyNodes) {
                const ASTNode& node = ast.get(idx);
                if (node.type == NodeType::MEMBER_ASSIGN && node.left != INVALID_NODE) {
                    if (subtreeReferencesTainted(node.left)) return false;
                }
                if (node.type == NodeType::INDEX_ASSIGN && node.left != INVALID_NODE) {
                    if (subtreeReferencesTainted(node.left)) return false;
                }
                if (node.type == NodeType::CALL && node.left != INVALID_NODE) {
                    const ASTNode& callee = ast.get(node.left);
                    if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE) {
                        if (subtreeReferencesTainted(callee.left)) return false;
                    }
                }
            }
        }
        // Track local arrays whose elements stay scalar-valued.
        std::unordered_set<std::string> scalarArrays;
        for (const auto& entry : assigns) {
            const ASTNode& rhs = ast.get(entry.second);
            if (rhs.type == NodeType::ARRAY_LITERAL) {
                bool scalar = true;
                for (NodeIndex ch : rhs.children) {
                    if (exprMayBeRef(ch, exprMayBeRef)) { scalar = false; break; }
                }
                if (scalar) scalarArrays.insert(entry.first);
            }
        }
        for (NodeIndex idx : bodyNodes) {
            const ASTNode& node = ast.get(idx);
            if (node.type == NodeType::INDEX_ASSIGN && node.left != INVALID_NODE &&
                node.extra != INVALID_NODE) {
                const ASTNode& base = ast.get(node.left);
                if (base.type == NodeType::IDENTIFIER && scalarArrays.count(base.name) &&
                    exprMayBeRef(node.extra, exprMayBeRef)) {
                    scalarArrays.erase(base.name);
                }
            }
            if (node.type == NodeType::CALL && node.left != INVALID_NODE &&
                !node.children.empty()) {
                const ASTNode& callee = ast.get(node.left);
                if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE &&
                    (callee.name == "push" || callee.name == "Push")) {
                    const ASTNode& recv = ast.get(callee.left);
                    if (recv.type == NodeType::IDENTIFIER && scalarArrays.count(recv.name)) {
                        for (NodeIndex arg : node.children) {
                            if (arg != INVALID_NODE && exprMayBeRef(arg, exprMayBeRef)) {
                                scalarArrays.erase(recv.name);
                                break;
                            }
                        }
                    }
                }
            }
        }

        auto returnIsScalar = [&](NodeIndex idx, auto& self) -> bool {
            if (idx == INVALID_NODE || idx >= ast.size()) return false;
            const ASTNode& n = ast.get(idx);
            switch (n.type) {
                case NodeType::LITERAL_INT:
                case NodeType::LITERAL_FLOAT:
                case NodeType::LITERAL_BOOL:
                case NodeType::LITERAL_NIL:
                    return true;
                case NodeType::IDENTIFIER:
                    if (params.count(n.name)) return false;
                    return refVars.count(n.name) == 0;
                case NodeType::UNARY_OP:
                    return self(n.left, self);
                case NodeType::BINARY_OP:
                    return self(n.left, self) && self(n.right, self);
                case NodeType::INDEX_ACCESS:
                    if (n.left == INVALID_NODE || n.right == INVALID_NODE) return false;
                    {
                        const ASTNode& base = ast.get(n.left);
                        if (base.type != NodeType::IDENTIFIER || !scalarArrays.count(base.name)) return false;
                    }
                    return self(n.right, self);
                case NodeType::CALL: {
                    if (n.left == INVALID_NODE) return false;
                    const ASTNode& callee = ast.get(n.left);
                    return callee.type == NodeType::IDENTIFIER;
                }
                default:
                    return false;
            }
        };
        for (NodeIndex ret : returns) {
            if (!returnIsScalar(ret, returnIsScalar)) {
                visiting.erase(name);
                return false;
            }
        }
        visiting.erase(name);
        return true;
    };
    bool hasHeap = false;
    return analyze(funcName, info, hasHeap) && hasHeap;
}

bool JIT::analyzeScalarFunction(const std::string& funcName, std::unordered_set<std::string>& visiting) {
    auto cached = scalarFunctionCache.find(funcName);
    if (cached != scalarFunctionCache.end()) return cached->second;
    auto fnIt = userFunctions.find(funcName);
    if (fnIt == userFunctions.end()) return false;
    const FuncInfo& fnInfo = fnIt->second;
    if (fnInfo.isAsync || fnInfo.sourceAST == nullptr || fnInfo.bodyIndex == INVALID_NODE) {
        scalarFunctionCache[funcName] = false;
        return false;
    }
    if (visiting.count(funcName)) return true;
    visiting.insert(funcName);
    const AST& ast = *fnInfo.sourceAST;
    bool safe = true;
    std::vector<char> seen(ast.size(), 0);
    std::vector<NodeIndex> stack;
    stack.push_back(fnInfo.bodyIndex);
    while (safe && !stack.empty()) {
        NodeIndex idx = stack.back();
        stack.pop_back();
        if (idx == INVALID_NODE || idx >= ast.size() || seen[idx]) continue;
        seen[idx] = 1;
        const ASTNode& node = ast.get(idx);
        switch (node.type) {
            case NodeType::LITERAL_INT:
            case NodeType::LITERAL_FLOAT:
            case NodeType::LITERAL_BOOL:
            case NodeType::LITERAL_NIL:
            case NodeType::IDENTIFIER:
            case NodeType::BINARY_OP:
            case NodeType::UNARY_OP:
            case NodeType::EXPR_STMT:
            case NodeType::VAR_ASSIGN:
            case NodeType::BLOCK:
            case NodeType::IF_STMT:
            case NodeType::WHILE_STMT:
            case NodeType::BREAK_STMT:
            case NodeType::CONTINUE_STMT:
            case NodeType::RETURN_STMT:
            case NodeType::INDEX_ACCESS:
            case NodeType::INDEX_ASSIGN:
                break;
            case NodeType::CALL: {
                if (node.left == INVALID_NODE) {
                    safe = false;
                    break;
                }
                const ASTNode& callee = ast.get(node.left);
                if (callee.type != NodeType::IDENTIFIER) {
                    safe = false;
                    break;
                }
                const std::string& calleeName = callee.name;
                bool builtinSafe = calleeName == "int" || calleeName == "float" ||
                                   calleeName == "type";
                if (!builtinSafe) {
                    std::string resolved = resolveUserFunctionName(calleeName);
                    if (resolved.empty()) resolved = calleeName;
                    if (userFunctions.find(resolved) == userFunctions.end() ||
                        !analyzeScalarFunction(resolved, visiting)) {
                        safe = false;
                        break;
                    }
                }
                break;
            }
            default:
                safe = false;
                break;
        }
        if (!safe) break;
        if (node.left != INVALID_NODE) stack.push_back(node.left);
        if (node.right != INVALID_NODE) stack.push_back(node.right);
        if (node.extra != INVALID_NODE) stack.push_back(node.extra);
        for (NodeIndex child : node.children) {
            if (child != INVALID_NODE) stack.push_back(child);
        }
    }
    visiting.erase(funcName);
    scalarFunctionCache[funcName] = safe;
    return safe;
}

