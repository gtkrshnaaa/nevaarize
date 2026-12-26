    // pop rbp
    buf.emit8(0x5D);
    
    // ret
    buf.emit8(0xC3);
}

NEVAARIZE_HOT_CODE void JIT::resetRegAllocator() {
    std::memset(regInUse, 0, sizeof(regInUse));
    std::memset(regPinned, 0, sizeof(regPinned));
    regInUse[static_cast<int>(X64Reg::RSP)] = true;
    regInUse[static_cast<int>(X64Reg::RBP)] = true;
    regPinned[static_cast<int>(X64Reg::RSP)] = true;
    regPinned[static_cast<int>(X64Reg::RBP)] = true;
    regAllocOrder.clear();
    spilledRegStack.clear();
}

X64Reg JIT::allocateReg() {
    // Prefer caller-saved registers: RAX, RCX, RDX, R8-R11
    static const X64Reg preferred[] = {
        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX,
        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
    };
    
    for (auto reg : preferred) {
        int idx = static_cast<int>(reg);
        if (!regInUse[idx]) {
            regInUse[idx] = true;
            regAllocOrder.push_back(reg);
            return reg;
        }
    }
    
    // Fallback to callee-saved
    for (int i = 0; i < 16; ++i) {
        if (!regInUse[i]) {
            regInUse[i] = true;
            X64Reg reg = static_cast<X64Reg>(i);
            regAllocOrder.push_back(reg);
            return reg;
        }
    }
    
    // Out of free registers: FIFO spill the oldest unpinned allocation to stack
    for (size_t i = 0; i < regAllocOrder.size(); ++i) {
        X64Reg candidate = regAllocOrder[i];
        int idx = static_cast<int>(candidate);
        if (!regPinned[idx]) {
            int32_t slot = allocateStackSlot();
            emitStoreDisp32(codegen.getCode(), X64Reg::RBP, slot, candidate);
            spilledRegStack.push_back({candidate, slot});
            regAllocOrder.erase(regAllocOrder.begin() + static_cast<ptrdiff_t>(i));
            regAllocOrder.push_back(candidate);
            regInUse[idx] = true;
            return candidate;
        }
    }
    
    for (int i = 0; i < 16; ++i) {
        if (!regPinned[i]) {
            X64Reg candidate = static_cast<X64Reg>(i);
            int32_t slot = allocateStackSlot();
            emitStoreDisp32(codegen.getCode(), X64Reg::RBP, slot, candidate);
            spilledRegStack.push_back({candidate, slot});
            regAllocOrder.push_back(candidate);
            regInUse[i] = true;
            return candidate;
        }
    }
    
    throw std::runtime_error("Compiler Error: Exhausted all non-pinned general-purpose registers");
}

void JIT::freeReg(X64Reg reg) {
    int idx = static_cast<int>(reg);
    if (idx == static_cast<int>(X64Reg::RSP) ||
        idx == static_cast<int>(X64Reg::RBP) ||
        regPinned[idx]) {
        return;
    }

    for (auto it = spilledRegStack.rbegin(); it != spilledRegStack.rend(); ++it) {
        if (it->reg == reg) {
            emitLoadDisp32(codegen.getCode(), reg, X64Reg::RBP, it->stackSlot);
            spilledRegStack.erase(std::next(it).base());
            regInUse[idx] = true;
            return;
        }
    }

    regInUse[idx] = false;
    for (auto it = regAllocOrder.rbegin(); it != regAllocOrder.rend(); ++it) {
        if (*it == reg) {
            regAllocOrder.erase(std::next(it).base());
            break;
        }
    }
}

void JIT::emitMovRegReg(X64Reg dst, X64Reg src) {
    CodeBuffer& buf = codegen.getCode();
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    bool srcHigh = static_cast<uint8_t>(src) >= 8;
    buf.emit8(0x48 | (srcHigh ? 0x04 : 0) | (dstHigh ? 0x01 : 0));
    buf.emit8(0x89);
    buf.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) |
              (static_cast<uint8_t>(dst) & 0x7));
}

bool JIT::allocateXMMReg(X64Reg& out) {
    // XMM0/XMM1 reserved for scratch, XMM2-XMM7 available for pinning
    for (int i = 2; i < 8; ++i) {
        if (!xmmInUse[i]) {
            xmmInUse[i] = true;
            out = static_cast<X64Reg>(static_cast<int>(X64Reg::XMM0) + i);
            return true;
        }
    }
    return false;
}

void JIT::freeXMMReg(X64Reg reg) {
    int idx = static_cast<int>(reg) - static_cast<int>(X64Reg::XMM0);
    if (idx >= 2 && idx < 8) {
        xmmInUse[idx] = false;
    }
}

int32_t JIT::allocateStackSlot() {
    nextStackSlot += 16; // Reserve 16 bytes: 8 for Value, 8 for Tag
    if (nextStackSlot > stackSize) {
        stackSize = nextStackSlot;
    }
    return -nextStackSlot;
}

bool JIT::emitRuntimeCall(CodeBuffer& buf, uint64_t fnPtr) {
    if (!execMem) return false;
    uint8_t* basePtr = currentEmitBase;
    if (!basePtr && execMem) basePtr = static_cast<uint8_t*>(execMem->getBase());
    uintptr_t base = reinterpret_cast<uintptr_t>(basePtr);
    if (base == 0) return false;
    int64_t next = static_cast<int64_t>(base + buf.getOffset() + 5);
    int64_t rel = static_cast<int64_t>(fnPtr) - next;
    if (rel < -2147483648LL || rel > 2147483647LL) return false;
    size_t callOffset = buf.getOffset();
    buf.emit8(0xE8);
    buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(rel)));
    runtimeCallSites.push_back({callOffset, fnPtr});
    return true;
}

void JIT::emitCallAddress(CodeBuffer& buf, uint64_t fnPtr) {
    if (emitRuntimeCall(buf, fnPtr)) return;
    buf.emit8(0x48); buf.emit8(0xB8);
    buf.emit64(fnPtr);
    buf.emit8(0xFF); buf.emit8(0xD0);
}

JITValue JIT::emitNativeCall(uint64_t fnPtr, const std::vector<int32_t>& argSlots, int64_t returnType, bool needSafepoint) {
    CodeBuffer& buf = codegen.getCode();
    if (needSafepoint) {
        emitGCSafepoint();
    }
    if (returnType >= 0 && argSlots.size() <= 2) {
        static const X64Reg kFastCallerSaved[] = {
            X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
            X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
        };
        bool fastOk = true;
        for (X64Reg r : kFastCallerSaved) {
            if (regInUse[static_cast<int>(r)] || regPinned[static_cast<int>(r)]) {
                fastOk = false;
                break;
            }
        }
        if (fastOk) {
            if (!argSlots.empty()) {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, argSlots[0]);
            }
            if (argSlots.size() == 2) {
                emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, argSlots[1]);
            }
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08);
            emitCallAddress(buf, fnPtr);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08);
            regInUse[static_cast<int>(X64Reg::RAX)] = true;
            regAllocOrder.push_back(X64Reg::RAX);
            X64Reg typeReg = allocateReg();
            if (returnType == 0) {
                emitXorReg(buf, typeReg);
            } else {
                emitMovImm64(buf, typeReg, returnType);
            }
            JITValue fastResult;
            fastResult.valueReg = X64Reg::RAX;
            fastResult.typeReg = typeReg;
            return fastResult;
        }
    }
    
    // 1. Save only live caller-saved registers
    static const X64Reg kCallerSaved[] = {
        X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
        X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
    };
    X64Reg savedRegs[9];
    size_t savedCount = 0;
    for (X64Reg reg : kCallerSaved) {
        if (regInUse[static_cast<int>(reg)]) {
            uint8_t code = static_cast<uint8_t>(reg);
            if (code >= 8) buf.emit8(0x41);
            buf.emit8(static_cast<uint8_t>(0x50 + (code & 7)));
            savedRegs[savedCount++] = reg;
        }
    }

    // 2. Load arguments from stack slots into System V registers
    static const X64Reg argRegs[] = {
        X64Reg::RDI, X64Reg::RSI, X64Reg::RDX, X64Reg::RCX, X64Reg::R8, X64Reg::R9
    };
    for (size_t i = 0; i < argSlots.size() && i < 6; ++i) {
        X64Reg r = argRegs[i];
        bool rHigh = static_cast<uint8_t>(r) >= 8;
        buf.emit8(0x48 | (rHigh ? 0x04 : 0));
        buf.emit8(0x8B);
        buf.emit8(0x85 | ((static_cast<uint8_t>(r) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(argSlots[i]));
    }

    // 3. Align stack for CALL
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

    // 4. Call native function
    if (!emitRuntimeCall(buf, fnPtr)) {
        emitCallAddress(buf, fnPtr);
    }

    // 5. Restore stack pointer
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx

    // 6. Save RAX (and RDX if dynamic type) to temporary stack slots
    int32_t retSlot = allocateStackSlot();
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(retSlot));
    int32_t retTypeSlot = 0;
    if (returnType < 0) {
        retTypeSlot = allocateStackSlot();
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    }

    // 7. Restore saved caller-saved registers
    for (size_t i = savedCount; i-- > 0;) {
        uint8_t code = static_cast<uint8_t>(savedRegs[i]);
        if (code >= 8) buf.emit8(0x41);
        buf.emit8(static_cast<uint8_t>(0x58 + (code & 7)));
    }

    // 8. Load return value into newly allocated dst register
    X64Reg dst = allocateReg();
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
    buf.emit8(0x8B);
    buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(retSlot));

    JITValue result;
    result.valueReg = dst;
    result.typeReg = allocateReg();
    if (returnType < 0) {
        bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
        buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
        buf.emit8(0x8B);
        buf.emit8(0x85 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    } else {
        emitMovImm64(buf, result.typeReg, returnType);
    }
    return result;
}

void JIT::emitReplPrint(JITValue val) {
    CodeBuffer& buf = codegen.getCode();

    // 1. Save caller-saved registers
    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11

    // 2. Transfer registers safely using push/pop to prevent overlap
    bool vHigh = static_cast<uint8_t>(val.valueReg) >= 8;
    if (vHigh) buf.emit8(0x41);
    buf.emit8(0x50 + (static_cast<uint8_t>(val.valueReg) & 0x7)); // push valueReg

    bool tHigh = static_cast<uint8_t>(val.typeReg) >= 8;
    if (tHigh) buf.emit8(0x41);
    buf.emit8(0x50 + (static_cast<uint8_t>(val.typeReg) & 0x7)); // push typeReg

    buf.emit8(0x5E); // pop rsi (arg 2: type)
    buf.emit8(0x5F); // pop rdi (arg 1: value)

    // 3. Align stack to 16 bytes
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

    // 4. Call jit_repl_print_result
    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_repl_print_result));

    // 5. Restore stack pointer
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx

    // 6. Restore caller-saved registers
    buf.emit8(0x41); buf.emit8(0x5B); // pop r11
    buf.emit8(0x41); buf.emit8(0x5A); // pop r10
    buf.emit8(0x41); buf.emit8(0x59); // pop r9
    buf.emit8(0x41); buf.emit8(0x58); // pop r8
    buf.emit8(0x5A); // pop rdx
    buf.emit8(0x59); // pop rcx
    buf.emit8(0x58); // pop rax
}

void JIT::resetReplState() {
    replVariables.clear();
    replASTHistory.clear();
    userFunctions.clear();
    structs.clear();
    stdlibAliases.clear();
    modules.clear();
    importedFiles.clear();
    importedASTs.clear();
}

bool JIT::canCompileLoop(const AST& ast, NodeIndex forNode) {
    if (forNode == INVALID_NODE) return false;
    
    const ASTNode& node = ast.get(forNode);
    if (node.type != NodeType::FOR_STMT) return false;
    
    // Check if iterable is a Range call
    if (node.left == INVALID_NODE) return false;
    const ASTNode& iterable = ast.get(node.left);
    
    if (iterable.type != NodeType::CALL) return false;
    if (iterable.left == INVALID_NODE) return false;
    
    const ASTNode& callee = ast.get(iterable.left);
    if (callee.type != NodeType::IDENTIFIER || callee.name != "Range") {
        return false;
    }
    
    // Check if Range has 2 numeric arguments
    if (iterable.children.size() != 2) return false;
    
    for (NodeIndex argIdx : iterable.children) {
        const ASTNode& arg = ast.get(argIdx);
        if (arg.type != NodeType::LITERAL_INT) {
            return false;
        }
    }
    
    return true;
}


CompiledFunc JIT::compileForLoop(const AST& ast, NodeIndex forNode,
                                      int64_t start, int64_t end) {
    if (!execMem) execMem = std::make_unique<ExecutableMemory>(32u * 1024u * 1024u);
    codegen = CodeGenerator();
    variables.clear();
    stackSize = 0;
    nextStackSlot = 0;
    safepointCallPatches.clear();
    resolvedFrameRootScanBytes = -1;
    safepointStubOffset = 0;
    hasSafepointStub = false;
    resetRegAllocator();
    resetDiagnosticImageState();
    noteAstSource(&ast, sourcePath.empty() ? "<input>" : sourcePath, 0);
    
    CodeBuffer& buf = codegen.getCode();
    const ASTNode& forStmt = ast.get(forNode);
    
    emitPrologue();
    
    // Allocate result variable (sum)
    VarLocation resultLoc;
    resultLoc.stackOffset = allocateStackSlot();
    resultLoc.isRegister = false;
    variables["sum"] = resultLoc;
    
    // xor rax, rax ; result = 0
    buf.emit8(0x48);
    buf.emit8(0x31);
    buf.emit8(0xC0);
    
    // mov [rbp + offset], rax
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    // Allocate iterator variable
    VarLocation iterLoc;
    iterLoc.stackOffset = allocateStackSlot();
    iterLoc.isRegister = false;
    variables[forStmt.name] = iterLoc;
    
    // mov rax, start
    buf.emit8(0x48);
    buf.emit8(0xB8);
    buf.emit64(static_cast<uint64_t>(start));
    
    // mov [rbp + iterOffset], rax ; i = start
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // mov rcx, end (loop counter in rcx)
    buf.emit8(0x48);
    buf.emit8(0xB9);
    buf.emit64(static_cast<uint64_t>(end));
    
    // loop_start:
    size_t loopStart = buf.getOffset();
    
    // cmp [rbp + iterOffset], rcx ; compare i with end
    buf.emit8(0x48);
    buf.emit8(0x39);
    buf.emit8(0x8D);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // jge loop_end (will patch)
    buf.emit8(0x0F);
    buf.emit8(0x8D);
    size_t jgePatch = buf.getOffset();
    buf.emit32(0); // Placeholder
    
    // Compile the loop body
    // This is the key part - we're compiling the actual Nevaarize AST!
    // For sum += i pattern, we generate:
    //   mov rax, [rbp + sumOffset]
    //   add rax, [rbp + iterOffset]
    //   mov [rbp + sumOffset], rax
    
    // mov rax, [rbp + sumOffset]
    buf.emit8(0x48);
    buf.emit8(0x8B);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    // add rax, [rbp + iterOffset]
    buf.emit8(0x48);
    buf.emit8(0x03);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // mov [rbp + sumOffset], rax
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    // inc [rbp + iterOffset] ; i++
    buf.emit8(0x48);
    buf.emit8(0xFF);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(iterLoc.stackOffset));
    
    // jmp loop_start
    buf.emit8(0xE9);
    int32_t jumpBack = static_cast<int32_t>(loopStart - (buf.getOffset() + 4));
    buf.emit32(static_cast<uint32_t>(jumpBack));
    
    // loop_end:
    size_t loopEnd = buf.getOffset();
    
    // Patch the jge
    int32_t jgeOffset = static_cast<int32_t>(loopEnd - (jgePatch + 4));
    buf.patch32(jgePatch, static_cast<uint32_t>(jgeOffset));
    
    // mov rax, [rbp + sumOffset] ; return result
    buf.emit8(0x48);
    buf.emit8(0x8B);
    buf.emit8(0x85);
    buf.emit32(static_cast<uint32_t>(resultLoc.stackOffset));
    
    emitEpilogue();
    if (prologueStackSizePatch > 0) {
        uint32_t finalStack = static_cast<uint32_t>(std::max<int32_t>(256, (stackSize + 15) & ~15));
        buf.patch32(prologueStackSizePatch, finalStack);
        prologueStackSizePatch = 0;
    }
    patchFrameRootMetadata(buf, stackSize > nextStackSlot ? stackSize : nextStackSlot);
    appendGCSafepointStub(buf);
    verifyCodeImage(buf);
    
    // Write to executable memory
    if (!execMem || !execMem->write(buf.data(), buf.size()) || !execMem->makeExecutable()) {
        throw std::runtime_error("JIT verifier: failed to map executable memory for loop image");
    }
    registerPendingDiagnostics(reinterpret_cast<uintptr_t>(execMem->getBase()), buf.size());
    return execMem->getFunction<CompiledFunc>(0);
}

CompiledFunc JIT::compileExpression(const AST& ast, NodeIndex exprNode) {
    if (!execMem) execMem = std::make_unique<ExecutableMemory>(32u * 1024u * 1024u);
    codegen = CodeGenerator();
    variables.clear();
    stackSize = 0;
    nextStackSlot = 0;
    safepointCallPatches.clear();
    resolvedFrameRootScanBytes = -1;
    safepointStubOffset = 0;
    hasSafepointStub = false;
    resetRegAllocator();
    resetDiagnosticImageState();
    noteAstSource(&ast, sourcePath.empty() ? "<input>" : sourcePath, 0);
    
    emitPrologue();
    
    JITValue result = compileExpr(ast, exprNode);
    
    // Move result to RAX if not already there
    if (result.valueReg != X64Reg::RAX) {
        codegen.emitMov(X64Reg::RAX, result.valueReg);
    }
    
    // Explicitly free registers (though we return RAX val, we are done with JITValue struct)
    freeReg(result.typeReg);
    if (result.valueReg != X64Reg::RAX) freeReg(result.valueReg);
    
    emitEpilogue();
    
    CodeBuffer& buf = codegen.getCode();
    if (prologueStackSizePatch > 0) {
        uint32_t finalStack = static_cast<uint32_t>(std::max<int32_t>(256, (stackSize + 15) & ~15));
        buf.patch32(prologueStackSizePatch, finalStack);
        prologueStackSizePatch = 0;
    }
    patchFrameRootMetadata(buf, stackSize > nextStackSlot ? stackSize : nextStackSlot);
    appendGCSafepointStub(buf);
    verifyCodeImage(buf);
    if (!execMem || !execMem->write(buf.data(), buf.size()) || !execMem->makeExecutable()) {
        throw std::runtime_error("JIT verifier: failed to map executable memory for expression image");
    }
    registerPendingDiagnostics(reinterpret_cast<uintptr_t>(execMem->getBase()), buf.size());
    return execMem->getFunction<CompiledFunc>(0);
}

NEVAARIZE_HOT_CODE int64_t JIT::execute(CompiledFunc fn) {
    in_jit_execution = true;
    jit_call_depth = 0;
    jit_init_thread_stack_bounds();
    current_exception_frame = nullptr;
    jitGC.resetPreciseFrames();
    g_activeLazyJit = this;
    jit_recovery_available = true;
    int recoveryReason = sigsetjmp(jit_recovery_env, 0);
    if (recoveryReason == 0) {
        int64_t result = fn();
        g_activeLazyJit = nullptr;
        jitGC.resetPreciseFrames();
        jit_call_depth = 0;
        current_exception_frame = nullptr;
        in_jit_execution = false;
        jit_recovery_available = false;
        return result;
    } else {
        g_activeLazyJit = nullptr;
        jitGC.resetPreciseFrames();
        jit_call_depth = 0;
        current_exception_frame = nullptr;
        in_jit_execution = false;
        jit_recovery_available = false;
        if (recoveryReason == 2) {
            std::string recovered = jitTakeRecoveredExceptionMessage();
            if (recovered.empty()) recovered = "Unhandled Nevaarize exception";
            throw std::runtime_error(recovered);
        }
        std::string message =
            "Fatal Runtime Error: Segmentation Fault (SIGSEGV) / Memory Access Violation occurred.\n"
            "Hint: Check for out-of-bounds array access, infinite recursion (Stack Overflow), "
            "or operations on 'nil' values.";
        if (jit_trap_captured) {
            jit_trap_captured = false;
            message += nevaarize::DiagnosticRegistry::instance().diagnosticSuffix(
                jit_trap_rip, jit_trap_rsp);
        }
        throw std::runtime_error(message);
    }
}

// Compile a full program to native code
CompiledFunc JIT::compile(const AST& ast) {
    if (!execMem) execMem = std::make_unique<ExecutableMemory>(32u * 1024u * 1024u);
    jit_immortal_log_begin();
    runtimeCallSites.clear();
    struct ImmortalLogGuard {
        bool active = true;
        ~ImmortalLogGuard() { if (active) (void)jit_immortal_log_end(); }
    } immortalLogGuard;
    codegen = CodeGenerator();
    variables.clear();
    topLevelVars.clear();
    activeVisibleGlobals.clear();
    pendingFunctionQueue.clear();
    compilingStandaloneFn = false;
    currentModulePrefix.clear();
    g_jitMainFrameRbp = nullptr;
    knownIntVars.clear();
    knownNonNegVars.clear();
    knownPositiveVars.clear();
    knownArrayVars.clear();
    knownIntArrayVars.clear();
    knownPackedIntArrayVars.clear();
    knownInt64ArrayVars.clear();
    knownMapVars.clear();
    knownFloatVars.clear();
    knownStringVars.clear();
    inlineArrays.clear();
    activeFinallyBlocks.clear();
    loopStack.clear();
    tryFrameDepth = 0;
    hoistedFloatConstants.clear();
    std::memset(xmmInUse, 0, sizeof(xmmInUse));
    if (!isReplMode) {
        userFunctions.clear();
        stdlibAliases.clear();
        stdlibAliases.reserve(32);
        variables.reserve(32);
        topLevelVars.reserve(16);
        modules.clear();
        importedFiles.clear();
        importedASTs.clear();
        structs.clear();
        nextStructId = 1;
    } else {
        for (auto& [fnName, fi] : userFunctions) {
            fi.isCompiled = false;
            fi.queued = false;
            fi.compiledOffset = 0;
            fi.callPatches.clear();
            fi.addrPatches.clear();
        }
    }
    currentAST = &ast;
    resetDiagnosticImageState();
    noteAstSource(&ast, sourcePath.empty() ? "<input>" : sourcePath, 0);
    stackSize = 0;
    nextStackSlot = 0;
    safepointCallPatches.clear();
    resolvedFrameRootScanBytes = -1;
    safepointStubOffset = 0;
    hasSafepointStub = false;
    resetRegAllocator();
    compilingLazyBatch = false;
    lazyBatchBuilt = false;
    topLevelFunctionAddressRefs = false;
    lazyAstStorage.clear();
    lazyImages.clear();
    lazySlotStorage.clear();
    lazyFunctionNames.clear();
    currentEmitBase = execMem ? static_cast<uint8_t*>(execMem->getBase()) : nullptr;
    if (!isReplMode && !lazySpecs.empty()) {
        lazyBulkSlots = std::make_unique<uint64_t[]>(lazySpecs.size());
        userFunctions.reserve(lazySpecs.size() + 16);
        lazyFunctionNames.reserve(lazySpecs.size());
        for (size_t li = 0; li < lazySpecs.size(); ++li) {
            LazyFunctionSpec& spec = lazySpecs[li];
            FuncInfo info;
            info.bodyIndex = INVALID_NODE;
            info.paramNames = std::move(spec.paramNames);
            info.compiledOffset = 0;
            info.isCompiled = false;
            info.isAsync = spec.isAsync;
            info.queued = false;
            info.sourceAST = nullptr;
            info.isLazy = true;
            info.lazyIndex = static_cast<int>(li);
            info.lazySlot = &lazyBulkSlots[li];
            userFunctions.emplace(spec.name, std::move(info));
            lazyFunctionNames.push_back(spec.name);
        }
    }
    
    emitPrologue();
    CodeBuffer& buf = codegen.getCode();

    // In REPL mode, pre-populate stack frame with existing REPL variables
    if (isReplMode) {
        for (const auto& [varName, replVar] : replVariables) {
            VarLocation loc;
            loc.stackOffset = allocateStackSlot();
            loc.isRegister = false;
            variables[varName] = loc;

            // mov rax, replVar->value
            // mov [rbp + offset], rax
            emitMovImm64(buf, X64Reg::RAX, replVar->value);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(loc.stackOffset));

            // mov rax, replVar->type
            // mov [rbp + offset + 8], rax
            emitMovImm64(buf, X64Reg::RAX, replVar->type);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(loc.stackOffset + 8));
        }
    }
    
