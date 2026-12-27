namespace {

bool tryEmitBinaryRecurrenceFastPath(
    CodeBuffer& buf,
    const AST& ast,
    const std::string& funcName,
    const std::string& pName,
    NodeIndex bodyIndex,
    const std::function<std::string(const std::string&)>& resolveFn,
    const std::function<void(CodeBuffer&, uint64_t)>& emitCallAddr) {
    if (bodyIndex == INVALID_NODE || bodyIndex >= ast.size()) return false;
    const ASTNode& body = ast.get(bodyIndex);
    if (body.type != NodeType::BLOCK || body.children.size() != 2) return false;

    auto matchSubConst = [&](NodeIndex callIdx, int64_t& outK) -> bool {
        if (callIdx == INVALID_NODE || callIdx >= ast.size()) return false;
        const ASTNode& cn = ast.get(callIdx);
        if (cn.type != NodeType::CALL || cn.children.size() != 1 || cn.left == INVALID_NODE) return false;
        const ASTNode& callee = ast.get(cn.left);
        if (callee.type != NodeType::IDENTIFIER) return false;
        std::string resolved = resolveFn(callee.name);
        if (resolved.empty()) resolved = callee.name;
        if (resolved != funcName) return false;
        const ASTNode& arg = ast.get(cn.children[0]);
        if (arg.type != NodeType::BINARY_OP || arg.binaryOp != BinaryOp::SUB) return false;
        if (arg.left == INVALID_NODE || arg.right == INVALID_NODE) return false;
        const ASTNode& al = ast.get(arg.left);
        const ASTNode& ar = ast.get(arg.right);
        if (al.type != NodeType::IDENTIFIER || al.name != pName) return false;
        if (ar.type != NodeType::LITERAL_INT) return false;
        int64_t k = std::get<int64_t>(ar.literal.data);
        if (k < 1 || k > 127) return false;
        outK = k;
        return true;
    };

    const ASTNode& ifNode = ast.get(body.children[0]);
    const ASTNode& retNode = ast.get(body.children[1]);
    if (ifNode.type != NodeType::IF_STMT || ifNode.extra != INVALID_NODE ||
        ifNode.left == INVALID_NODE || ifNode.right == INVALID_NODE ||
        retNode.type != NodeType::RETURN_STMT || retNode.left == INVALID_NODE) {
        return false;
    }
    const ASTNode& cond = ast.get(ifNode.left);
    const ASTNode& thenBlk = ast.get(ifNode.right);
    const ASTNode& recExpr = ast.get(retNode.left);
    if (cond.type != NodeType::BINARY_OP ||
        (cond.binaryOp != BinaryOp::LTE && cond.binaryOp != BinaryOp::LT) ||
        cond.left == INVALID_NODE || cond.right == INVALID_NODE ||
        thenBlk.type != NodeType::BLOCK || thenBlk.children.size() != 1 ||
        recExpr.type != NodeType::BINARY_OP || recExpr.binaryOp != BinaryOp::ADD) {
        return false;
    }
    const ASTNode& cl = ast.get(cond.left);
    const ASTNode& cr = ast.get(cond.right);
    const ASTNode& baseRet = ast.get(thenBlk.children[0]);
    if (cl.type != NodeType::IDENTIFIER || cl.name != pName ||
        cr.type != NodeType::LITERAL_INT ||
        baseRet.type != NodeType::RETURN_STMT || baseRet.left == INVALID_NODE) {
        return false;
    }
    int64_t baseBound = std::get<int64_t>(cr.literal.data);
    if (baseBound < -2147483648LL || baseBound > 2147483647LL) return false;

    const ASTNode& bval = ast.get(baseRet.left);
    bool baseReturnsParam = false;
    int64_t baseConst = 0;
    if (bval.type == NodeType::IDENTIFIER && bval.name == pName) {
        baseReturnsParam = true;
    } else if (bval.type == NodeType::LITERAL_INT) {
        baseConst = std::get<int64_t>(bval.literal.data);
    } else {
        return false;
    }
    int64_t k1 = 0;
    int64_t k2 = 0;
    if (!matchSubConst(recExpr.left, k1) || !matchSubConst(recExpr.right, k2)) return false;

    bool isLt = (cond.binaryOp == BinaryOp::LT);
    const int64_t dTls = jit_call_depth_tls_offset();
    const int64_t mTls = jit_dynamic_max_depth_tls_offset();
    auto tlsLoad = [&](X64Reg reg, int64_t offset) {
        uint8_t rb = static_cast<uint8_t>(reg) & 0x7;
        buf.emit8(0x64); buf.emit8(0x48); buf.emit8(0x8B);
        buf.emit8(static_cast<uint8_t>(0x04 | (rb << 3)));
        buf.emit8(0x25);
        buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(offset)));
    };

    // Wrapper entry (RDI=argBuf, RSI=argc): guard argc >= 1 && arg0.type == INT
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xF6); // test rsi, rsi
    buf.emit8(0x0F); buf.emit8(0x84);
    size_t fb1 = buf.getOffset(); buf.emit32(0);
    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x4F); buf.emit8(0x08); // mov rcx, [rdi + 8]
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
    buf.emit8(0x0F); buf.emit8(0x85);
    size_t fb2 = buf.getOffset(); buf.emit32(0);

    tlsLoad(X64Reg::RAX, dTls);
    tlsLoad(X64Reg::RCX, mTls);
    buf.emit8(0x48); buf.emit8(0x29); buf.emit8(0xC1); // sub rcx, rax
    emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RDI, 0);  // rdi = n
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xCE); // mov rsi, rcx
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08); // sub rsp, 8 (16-byte align before call)
    buf.emit8(0xE8);
    size_t wrapCallPatch = buf.getOffset(); buf.emit32(0);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08); // add rsp, 8
    buf.emit8(0x31); buf.emit8(0xD2); // xor edx, edx (INT tag)
    buf.emit8(0xC3); // ret

    if (k1 > k2) std::swap(k1, k2); // recurse on smaller step, tail-loop on larger step
    const int64_t leafBound = baseBound + k1;
    const bool useLeafOpt = (leafBound >= -2147483648LL && leafBound <= 2147483647LL &&
                             (!baseReturnsParam || (k1 + k2 <= 2147483647LL)) &&
                             (baseReturnsParam || (baseConst >= -2147483648LL / 2 && baseConst <= 2147483647LL / 2)));

    while (buf.getOffset() % 16 != 0) buf.emit8(0x90);
    size_t fastEntry = buf.getOffset();
    buf.patch32(wrapCallPatch, static_cast<uint32_t>(static_cast<int32_t>(fastEntry) - static_cast<int32_t>(wrapCallPatch + 4)));

    // 1) Base case check: if (n <= baseBound) return baseVal(n)
    buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xFF); // cmp rdi, imm32
    buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(baseBound)));
    buf.emit8(isLt ? 0x7C : 0x7E);
    size_t basePatch = buf.getOffset(); buf.emit8(0);

    // 2) Leaf-level inline check: if (n <= baseBound + k1) return baseVal(n-k1) + baseVal(n-k2)
    size_t leafPatch = 0;
    if (useLeafOpt) {
        buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xFF); // cmp rdi, leafBound
        buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(leafBound)));
        buf.emit8(isLt ? 0x7C : 0x7E);
        leafPatch = buf.getOffset(); buf.emit8(0);
    }

    // 3) Check remaining call stack depth ONCE per recursive frame (not per tail-loop step)
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xF6); // test rsi, rsi
    buf.emit8(0x0F); buf.emit8(0x8E);
    size_t ovfPatch = buf.getOffset(); buf.emit32(0);

    buf.emit8(0x53);                   // push rbx (accumulator)
    buf.emit8(0x41); buf.emit8(0x54);  // push r12 (n)
    buf.emit8(0x41); buf.emit8(0x55);  // push r13 (remainingDepth)
    buf.emit8(0x49); buf.emit8(0x89); buf.emit8(0xFC); // mov r12, rdi
    buf.emit8(0x49); buf.emit8(0x89); buf.emit8(0xF5); // mov r13, rsi
    buf.emit8(0x31); buf.emit8(0xDB);                  // xor ebx, ebx

    // Tail-recursion elimination loop for f(n) = f(n - k1) + f(n - k2)
    const int64_t stopBound = useLeafOpt ? leafBound : baseBound;
    size_t loopTop = buf.getOffset();
    buf.emit8(0x49); buf.emit8(0x8D); buf.emit8(0x7C); buf.emit8(0x24);
    buf.emit8(static_cast<uint8_t>(static_cast<int8_t>(-k1))); // lea rdi, [r12 - k1]
    buf.emit8(0x49); buf.emit8(0x8D); buf.emit8(0x75); buf.emit8(0xFF); // lea rsi, [r13 - 1]
    buf.emit8(0xE8);
    size_t recCall1 = buf.getOffset(); buf.emit32(0);
    buf.patch32(recCall1, static_cast<uint32_t>(static_cast<int32_t>(fastEntry) - static_cast<int32_t>(recCall1 + 4)));
    buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xC3); // add rbx, rax

    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xEC); // sub r12, k2
    buf.emit8(static_cast<uint8_t>(k2));
    buf.emit8(0x49); buf.emit8(0x81); buf.emit8(0xFC); // cmp r12, stopBound
    buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(stopBound)));
    buf.emit8(isLt ? 0x7D : 0x7F); // jge / jg loopTop
    buf.emit8(static_cast<uint8_t>(static_cast<int8_t>(loopTop - (buf.getOffset() + 1))));

    if (useLeafOpt) {
        buf.emit8(0x49); buf.emit8(0x81); buf.emit8(0xFC); // cmp r12, baseBound
        buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(baseBound)));
        buf.emit8(isLt ? 0x7C : 0x7E);
        size_t tailBasePatch = buf.getOffset(); buf.emit8(0);
        // baseBound < r12 <= leafBound: rax = rbx + leafVal(r12)
        if (baseReturnsParam) {
            buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xE0); // mov rax, r12
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xC0); // add rax, rax
            buf.emit8(0x48); buf.emit8(0x2D);
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(k1 + k2)));
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xD8); // add rax, rbx
        } else {
            emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(baseConst * 2));
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xD8); // add rax, rbx
        }
        buf.emit8(0xEB);
        size_t tailDonePatch = buf.getOffset(); buf.emit8(0);
        buf.patch8(tailBasePatch, static_cast<uint8_t>(buf.getOffset() - (tailBasePatch + 1)));
        if (baseReturnsParam) {
            buf.emit8(0x4A); buf.emit8(0x8D); buf.emit8(0x04); buf.emit8(0x23); // lea rax, [rbx + r12]
        } else if (baseConst != 0) {
            emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(baseConst));
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xD8); // add rax, rbx
        } else {
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD8); // mov rax, rbx
        }
        buf.patch8(tailDonePatch, static_cast<uint8_t>(buf.getOffset() - (tailDonePatch + 1)));
    } else {
        if (baseReturnsParam) {
            buf.emit8(0x4A); buf.emit8(0x8D); buf.emit8(0x04); buf.emit8(0x23); // lea rax, [rbx + r12]
        } else if (baseConst != 0) {
            emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(baseConst));
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xD8); // add rax, rbx
        } else {
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD8); // mov rax, rbx
        }
    }
    buf.emit8(0x41); buf.emit8(0x5D);  // pop r13
    buf.emit8(0x41); buf.emit8(0x5C);  // pop r12
    buf.emit8(0x5B);                   // pop rbx
    buf.emit8(0xC3);                   // ret

    buf.patch8(basePatch, static_cast<uint8_t>(buf.getOffset() - (basePatch + 1)));
    if (baseReturnsParam) {
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xF8); // mov rax, rdi
    } else {
        emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(baseConst));
    }
    buf.emit8(0xC3);

    if (useLeafOpt) {
        buf.patch8(leafPatch, static_cast<uint8_t>(buf.getOffset() - (leafPatch + 1)));
        if (baseReturnsParam) {
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xF8); // mov rax, rdi
            buf.emit8(0x48); buf.emit8(0x01); buf.emit8(0xC0); // add rax, rax
            buf.emit8(0x48); buf.emit8(0x2D);
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(k1 + k2)));
        } else {
            emitMovImm64(buf, X64Reg::RAX, static_cast<uint64_t>(baseConst * 2));
        }
        buf.emit8(0xC3);
    }

    buf.patch32(ovfPatch, static_cast<uint32_t>(static_cast<int32_t>(buf.getOffset()) - static_cast<int32_t>(ovfPatch + 4)));
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08); // 16-byte align before call
    emitCallAddr(buf, reinterpret_cast<uint64_t>(jit_call_depth_overflow));

    size_t fallbackOff = buf.getOffset();
    buf.patch32(fb1, static_cast<uint32_t>(static_cast<int32_t>(fallbackOff) - static_cast<int32_t>(fb1 + 4)));
    buf.patch32(fb2, static_cast<uint32_t>(static_cast<int32_t>(fallbackOff) - static_cast<int32_t>(fb2 + 4)));
    return true;
}

} // namespace
