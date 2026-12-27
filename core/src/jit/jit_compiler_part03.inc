    // Compile the program (root node should be PROGRAM or BLOCK)
    NodeIndex root = ast.root();
    if (root != INVALID_NODE) {
        const ASTNode& rootNode = ast.get(root);
        if (rootNode.type == NodeType::PROGRAM || rootNode.type == NodeType::BLOCK) {
            for (NodeIndex stmtIdx : rootNode.children) {
                compileStatement(ast, stmtIdx);
            }
        } else {
            compileStatement(ast, root);
        }
    }

    // In REPL mode, sync stack frame variables back to persistent storage
    if (isReplMode) {
        for (const auto& [varName, replVar] : replVariables) {
            auto it = variables.find(varName);
            if (it != variables.end()) {
                int32_t offset = it->second.stackOffset;
                uint64_t valAddr = reinterpret_cast<uint64_t>(&replVar->value);
                uint64_t typeAddr = reinterpret_cast<uint64_t>(&replVar->type);

                if (it->second.isXMMRegister) {
                    X64Reg xmm = it->second.reg;
                    uint8_t xIdx = static_cast<uint8_t>(xmm) - static_cast<uint8_t>(X64Reg::XMM0);
                    buf.emit8(0x66); buf.emit8(0x48); buf.emit8(0x0F); buf.emit8(0x7E);
                    buf.emit8(0xC0 | (xIdx << 3)); // movq rax, xmm
                    emitMovImm64(buf, X64Reg::RDX, valAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);

                    emitMovImm64(buf, X64Reg::RDX, typeAddr);
                    emitMovImm64(buf, X64Reg::RAX, 1); // Float
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);
                } else if (it->second.isRegister) {
                    X64Reg reg = it->second.reg;
                    bool regHigh = static_cast<uint8_t>(reg) >= 8;
                    emitMovImm64(buf, X64Reg::RDX, valAddr);
                    buf.emit8(0x48 | (regHigh ? 0x04 : 0));
                    buf.emit8(0x89);
                    buf.emit8(0x02 | ((static_cast<uint8_t>(reg) & 0x7) << 3));

                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset + 8));
                    emitMovImm64(buf, X64Reg::RDX, typeAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);
                } else {
                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset));
                    emitMovImm64(buf, X64Reg::RDX, valAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);

                    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(offset + 8));
                    emitMovImm64(buf, X64Reg::RDX, typeAddr);
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x02);
                }
            }
        }
    }
    
    // Default return 0
    buf.emit8(0x48); // xor rax, rax
    buf.emit8(0x31);
    buf.emit8(0xC0);
    
    emitEpilogue();
    
    if (prologueStackSizePatch > 0) {
        uint32_t finalStack = static_cast<uint32_t>(std::max<int32_t>(256, (stackSize + 15) & ~15));
        buf.patch32(prologueStackSizePatch, finalStack);
        prologueStackSizePatch = 0;
    }
    patchFrameRootMetadata(buf, stackSize > nextStackSlot ? stackSize : nextStackSlot);

    // Snapshot top-level global variables before compiling standalone native functions
    topLevelVars = variables;

    // Compile transitive closure of all called/spawned standalone native functions
    for (size_t qi = 0; qi < pendingFunctionQueue.size(); ++qi) {
        compileStandaloneFunction(pendingFunctionQueue[qi]);
    }
    compilingStandaloneFn = false;
    activeVisibleGlobals.clear();
    currentModulePrefix.clear();

    // Emit trampolines for lazy functions referenced by the initial image.
    for (auto& [fnName, fi] : userFunctions) {
        if (fi.isLazy && fi.lazyHandlerOffset == 0 &&
            (!fi.callPatches.empty() || !fi.addrPatches.empty())) {
            ensureLazyTrampoline(fnName, fi);
        }
    }
    if (std::any_of(userFunctions.begin(), userFunctions.end(), [](const auto& entry) {
            return entry.second.isLazy && entry.second.lazyHandlerOffset != 0;
        })) {
        buf.emit8(0xC3); // keep the image return-terminated after trampoline thunks
    }

    // Resolve all direct native CALL targets
    for (auto& [fnName, fi] : userFunctions) {
        for (size_t patchOff : fi.callPatches) {
            int32_t relOffset = static_cast<int32_t>(fi.compiledOffset - (patchOff + 4));
            buf.patch32(patchOff, static_cast<uint32_t>(relOffset));
        }
        fi.callPatches.clear();
    }
    
    if (!execMem || execMem->getSize() < buf.size()) {
        throw std::runtime_error("JIT verifier: emitted code image exceeds reserved executable memory");
    }

    // Patch runtime function pointers for async function spawns now that execMem base is allocated
    uint8_t* basePtr = static_cast<uint8_t*>(execMem->getBase());
    for (auto& [fnName, fi] : userFunctions) {
        if (fi.isLazy && fi.lazySlot && fi.lazyHandlerOffset != 0) {
            *fi.lazySlot = reinterpret_cast<uint64_t>(basePtr + fi.lazyHandlerOffset);
        }
    }
    for (auto& [fnName, fi] : userFunctions) {
        uint64_t runtimeFnAddr = reinterpret_cast<uint64_t>(basePtr + fi.compiledOffset);
        for (size_t patchOff : fi.addrPatches) {
            buf.patch64(patchOff, runtimeFnAddr);
            if (fi.isLazy && !fi.isCompiled) topLevelFunctionAddressRefs = true;
        }
        fi.addrPatches.clear();
    }
    appendGCSafepointStub(buf);
    verifyCodeImage(buf);
    if (!execMem || !execMem->write(buf.data(), buf.size()) || !execMem->makeExecutable()) {
        throw std::runtime_error("JIT verifier: failed to map executable memory for program image");
    }
    for (const auto& [fnName, fi] : userFunctions) {
        if (!fi.isCompiled) continue;
        uint64_t functionAddress = reinterpret_cast<uint64_t>(basePtr + fi.compiledOffset);
        jit_register_function_request_mask(functionAddress, fi.requestFieldMask);
        if (fi.hasConstantReturn) {
            jit_register_function_constant_return(functionAddress, fi.constantReturn);
        }
    }
    lastCompileCodeSize = buf.size();
    g_lastCompileCodeBytes = lastCompileCodeSize;
    g_lastCompileFunctionCount = userFunctions.size();
    if (nevaarize::profile::g_profileActive.load(std::memory_order_relaxed)) {
        std::vector<std::pair<std::string, uint64_t>> profileOffsets;
        profileOffsets.emplace_back("<top-level>", 0);
        for (const auto& [fnName, fi] : userFunctions) {
            if (fi.isCompiled && fi.compiledOffset > 0) {
                profileOffsets.emplace_back(fnName, static_cast<uint64_t>(fi.compiledOffset));
            }
        }
        nevaarize::profile::registerJitSymbols(
            reinterpret_cast<uintptr_t>(basePtr), buf.size(), profileOffsets);
    }
    if (g_dumpAsm) {
        static const char kHex[] = "0123456789abcdef";
        auto hexByte = [&](uint8_t value) {
            return std::string{kHex[value >> 4], kHex[value & 0xFu]};
        };
        auto hexWord = [&](uint64_t value) {
            std::string out(16, '0');
            for (int i = 15; i >= 0; --i) {
                out[static_cast<size_t>(i)] = kHex[value & 0xFu];
                value >>= 4;
            }
            return out;
        };
        nevaarize::console::err << "JIT image bytes=" << buf.size()
                                << " functions=" << userFunctions.size()
                                << nevaarize::console::endl;
        const uint8_t* bytes = buf.data();
        for (size_t offset = 0; offset < buf.size(); offset += 16) {
            nevaarize::console::err << hexWord(offset) << ": ";
            for (size_t i = 0; i < 16; ++i) {
                if (offset + i < buf.size()) nevaarize::console::err << hexByte(bytes[offset + i]) << " ";
                else nevaarize::console::err << "   ";
            }
            nevaarize::console::err << nevaarize::console::endl;
        }
        for (const JitDiagnosticSpan& span : pendingDiagnosticSpans) {
            nevaarize::console::err << "; span " << hexWord(span.startOffset) << "-"
                                    << hexWord(span.endOffset) << " line "
                                    << span.line << ":" << span.column
                                    << nevaarize::console::endl;
        }
    }
    registerPendingDiagnostics(reinterpret_cast<uintptr_t>(basePtr), buf.size(), true);
    lastImmortalStrings = jit_immortal_log_end();
    immortalLogGuard.active = false;
    lastArenaUsedAfter = jit_permanent_arena_used_bytes();
    return execMem->getFunction<CompiledFunc>(0);
}

// Compile a single statement

// Emit code to print an integer to stdout using syscall
void JIT::emitPrintInt(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    // Save the value to a known register if not already in RDI
    // We'll use a simple approach: convert int to string on stack and print
    
    // For simplicity, we'll use a helper function approach
    // Store value in RDI (first arg for System V AMD64)
    if (valueReg != X64Reg::RDI) {
        bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
        // mov rdi, valueReg
        buf.emit8(0x48 | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    }
    
    // We'll implement a simple decimal print using stack buffer
    // Algorithm: divide by 10 repeatedly, push digits, then write
    
    // sub rsp, 32 ; allocate buffer on stack
    buf.emit8(0x48);
    buf.emit8(0x83);
    buf.emit8(0xEC);
    buf.emit8(0x20);
    
    // mov rax, rdi ; value to convert
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xF8);
    
    // mov r10, rsp ; buffer pointer
    buf.emit8(0x49);
    buf.emit8(0x89);
    buf.emit8(0xE2);
    
    // add r10, 30 ; point to end of buffer
    buf.emit8(0x49);
    buf.emit8(0x83);
    buf.emit8(0xC2);
    buf.emit8(0x1E);
    
    // mov byte [r10], 10 ; newline at end
    buf.emit8(0x41);
    buf.emit8(0xC6);
    buf.emit8(0x02);
    buf.emit8(0x0A);
    
    // xor r11, r11 ; digit count
    buf.emit8(0x4D);
    buf.emit8(0x31);
    buf.emit8(0xDB);
    
    // Handle negative numbers
    // test rax, rax
    buf.emit8(0x48);
    buf.emit8(0x85);
    buf.emit8(0xC0);
    
    // jns positive (skip negation)
    buf.emit8(0x79);
    buf.emit8(0x03);
    
    // neg rax
    buf.emit8(0x48);
    buf.emit8(0xF7);
    buf.emit8(0xD8);
    
    // mov rcx, 10 ; divisor
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC1);
    buf.emit32(10);
    
    // convert_loop:
    size_t loopStart = buf.getOffset();
    
    // xor rdx, rdx ; clear remainder
    buf.emit8(0x48);
    buf.emit8(0x31);
    buf.emit8(0xD2);
    
    // div rcx ; rax = quotient, rdx = remainder
    buf.emit8(0x48);
    buf.emit8(0xF7);
    buf.emit8(0xF1);
    
    // add dl, '0' ; convert to ASCII
    buf.emit8(0x80);
    buf.emit8(0xC2);
    buf.emit8(0x30);
    
    // dec r10 ; move buffer pointer back
    buf.emit8(0x49);
    buf.emit8(0xFF);
    buf.emit8(0xCA);
    
    // mov [r10], dl ; store digit
    buf.emit8(0x41);
    buf.emit8(0x88);
    buf.emit8(0x12);
    
    // inc r11 ; digit count
    buf.emit8(0x49);
    buf.emit8(0xFF);
    buf.emit8(0xC3);
    
    // test rax, rax ; more digits?
    buf.emit8(0x48);
    buf.emit8(0x85);
    buf.emit8(0xC0);
    
    // jnz convert_loop
    buf.emit8(0x75);
    int8_t jumpBack = static_cast<int8_t>(loopStart - (buf.getOffset() + 1));
    buf.emit8(static_cast<uint8_t>(jumpBack));
    
    // Prepend minus sign if negative
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xFF); // test rdi, rdi
    buf.emit8(0x79); buf.emit8(0x0A); // jns not_neg (skip 10 bytes)
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xCA); // dec r10
    buf.emit8(0x41); buf.emit8(0xC6); buf.emit8(0x02); buf.emit8(0x2D); // mov byte [r10], '-'
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC3); // inc r11

    // Now write to stdout using syscall
    // mov rax, 1 ; syscall number for write
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC0);
    buf.emit32(1);
    
    // mov rdi, 1 ; fd = stdout
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC7);
    buf.emit32(1);
    
    // mov rsi, r10 ; buffer address
    buf.emit8(0x4C);
    buf.emit8(0x89);
    buf.emit8(0xD6);
    
    // lea rdx, [r11 + 1] ; length (digits + newline)
    buf.emit8(0x49);
    buf.emit8(0x8D);
    buf.emit8(0x53);
    buf.emit8(0x01);
    
    // syscall
    buf.emit8(0x0F);
    buf.emit8(0x05);
    
    // add rsp, 32 ; restore stack
    buf.emit8(0x48);
    buf.emit8(0x83);
    buf.emit8(0xC4);
    buf.emit8(0x20);
}

// Emit code to print a string to stdout using syscall
void JIT::emitPrintString(const std::string& str) {
    CodeBuffer& buf = codegen.getCode();
    
    // Store string on stack
    size_t len = str.length();
    size_t paddedLen = ((len + 1) + 15) & ~15; // Align to 16 bytes
    
    // sub rsp, paddedLen
    buf.emit8(0x48);
    buf.emit8(0x81);
    buf.emit8(0xEC);
    buf.emit32(static_cast<uint32_t>(paddedLen));
    
    // Copy string bytes to stack
    for (size_t i = 0; i < len; ++i) {
        // mov byte [rsp + i], char
        buf.emit8(0xC6);
        if (i < 128) {
            buf.emit8(0x44);
            buf.emit8(0x24);
            buf.emit8(static_cast<uint8_t>(i));
        } else {
            buf.emit8(0x84);
            buf.emit8(0x24);
            buf.emit32(static_cast<uint32_t>(i));
        }
        buf.emit8(static_cast<uint8_t>(str[i]));
    }
    
    // Add newline at end
    buf.emit8(0xC6);
    if (len < 128) {
        buf.emit8(0x44);
        buf.emit8(0x24);
        buf.emit8(static_cast<uint8_t>(len));
    } else {
        buf.emit8(0x84);
        buf.emit8(0x24);
        buf.emit32(static_cast<uint32_t>(len));
    }
    buf.emit8(0x0A); // newline
    
    // syscall write(1, rsp, len+1)
    // mov rax, 1
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC0);
    buf.emit32(1);
    
    // mov rdi, 1
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC7);
    buf.emit32(1);
    
    // mov rsi, rsp
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xE6);
    
    // mov rdx, len+1
    buf.emit8(0x48);
    buf.emit8(0xC7);
    buf.emit8(0xC2);
    buf.emit32(static_cast<uint32_t>(len + 1));
    
    // syscall
    buf.emit8(0x0F);
    buf.emit8(0x05);
    
    // add rsp, paddedLen
    buf.emit8(0x48);
    buf.emit8(0x81);
    buf.emit8(0xC4);
    buf.emit32(static_cast<uint32_t>(paddedLen));
}

// Emit code to print a string WITHOUT newline
void JIT::emitPrintStringNoNewline(const std::string& str) {
    CodeBuffer& buf = codegen.getCode();
    
    size_t len = str.length();
    if (len == 0) return;
    
    size_t paddedLen = ((len) + 15) & ~15;
    
    buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xEC);
    buf.emit32(static_cast<uint32_t>(paddedLen));
    
    for (size_t i = 0; i < len; ++i) {
        buf.emit8(0xC6);
        if (i < 128) {
            buf.emit8(0x44); buf.emit8(0x24); buf.emit8(static_cast<uint8_t>(i));
        } else {
            buf.emit8(0x84); buf.emit8(0x24); buf.emit32(static_cast<uint32_t>(i));
        }
        buf.emit8(static_cast<uint8_t>(str[i]));
    }
    
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC2);
    buf.emit32(static_cast<uint32_t>(len));
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xC4);
    buf.emit32(static_cast<uint32_t>(paddedLen));
}

// Emit code to print a single space
void JIT::emitPrintSpace() {
    CodeBuffer& buf = codegen.getCode();
    
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x10);
    buf.emit8(0xC6); buf.emit8(0x04); buf.emit8(0x24); buf.emit8(' ');
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC2); buf.emit32(1);
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x10);
}

// Emit code to print a newline
void JIT::emitPrintNewline() {
    CodeBuffer& buf = codegen.getCode();
    
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x10);
    buf.emit8(0xC6); buf.emit8(0x04); buf.emit8(0x24); buf.emit8('\n');
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE6);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC2); buf.emit32(1);
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x10);
}

// Emit integer print WITHOUT newline
void JIT::emitPrintIntNoNewline(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    if (valueReg != X64Reg::RDI) {
        bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
        buf.emit8(0x48 | (valHigh ? 0x04 : 0));
        buf.emit8(0x89);
        buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    }
    
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x20);
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xF8);
    buf.emit8(0x49); buf.emit8(0x89); buf.emit8(0xE2);
    buf.emit8(0x49); buf.emit8(0x83); buf.emit8(0xC2); buf.emit8(0x1E);
    buf.emit8(0x4D); buf.emit8(0x31); buf.emit8(0xDB);
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0);
    buf.emit8(0x79); buf.emit8(0x03);
    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xD8);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC1); buf.emit32(10);
    
    size_t loopStart = buf.getOffset();
    buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xD2);
    buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xF1);
    buf.emit8(0x80); buf.emit8(0xC2); buf.emit8(0x30);
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xCA);
    buf.emit8(0x41); buf.emit8(0x88); buf.emit8(0x12);
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC3);
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC0);
    buf.emit8(0x75);
    int8_t jumpBack = static_cast<int8_t>(loopStart - (buf.getOffset() + 1));
    buf.emit8(static_cast<uint8_t>(jumpBack));
    
    // Prepend minus sign if negative
    buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xFF); // test rdi, rdi
    buf.emit8(0x79); buf.emit8(0x0A); // jns not_neg (skip 10 bytes)
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xCA); // dec r10
    buf.emit8(0x41); buf.emit8(0xC6); buf.emit8(0x02); buf.emit8(0x2D); // mov byte [r10], '-'
    buf.emit8(0x49); buf.emit8(0xFF); buf.emit8(0xC3); // inc r11
    
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC0); buf.emit32(1);
    buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0xC7); buf.emit32(1);
    buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xD6);
    buf.emit8(0x4C); buf.emit8(0x89); buf.emit8(0xDA);
    buf.emit8(0x0F); buf.emit8(0x05);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x20);
}

void JIT::emitPrintMapNoNewline(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    // Move to RDI
    bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    
    // Align Stack (16-byte)
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    
    // Call jit_print_map_no_newline
    buf.emit8(0x48); buf.emit8(0xB8);
    buf.emit64(reinterpret_cast<uint64_t>(jit_print_map_no_newline));
    buf.emit8(0xFF); buf.emit8(0xD0);
    
    // Restore Stack
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx
}

void JIT::emitPrintArrayNoNewline(X64Reg valueReg) {
    CodeBuffer& buf = codegen.getCode();
    
    // Move to RDI
    bool valHigh = static_cast<uint8_t>(valueReg) >= 8;
    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0xC7 | ((static_cast<uint8_t>(valueReg) & 0x7) << 3));
    
    // Align Stack (16-byte)
    buf.emit8(0x53); // push rbx
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
    
    // Call jit_print_array_no_newline
    buf.emit8(0x48); buf.emit8(0xB8);
    buf.emit64(reinterpret_cast<uint64_t>(jit_print_array_no_newline));
    buf.emit8(0xFF); buf.emit8(0xD0);
    
    // Restore Stack
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
    buf.emit8(0x5B); // pop rbx
}

namespace {

uint8_t analyzeRequestFieldMask(const AST& ast, NodeIndex body, const std::string& paramName) {
    constexpr uint8_t MASK_METHOD = 1;
    constexpr uint8_t MASK_PATH = 2;
    constexpr uint8_t MASK_BODY = 4;
    constexpr uint8_t MASK_HEADERS = 8;
    constexpr uint8_t MASK_QUERY = 16;
    constexpr uint8_t MASK_PARAMS = 32;
    constexpr uint8_t MASK_ALL = 63;
    if (paramName.empty() || body == INVALID_NODE || ast.size() == 0) return 0;
    uint8_t mask = 0;
    bool unsafe = false;
    std::vector<uint8_t> visited(ast.size(), 0);
    std::vector<NodeIndex> stack;
    stack.push_back(body);
    auto fieldBit = [&](const std::string& key) -> uint8_t {
        if (key == "method") return MASK_METHOD;
        if (key == "path") return MASK_PATH;
        if (key == "body") return MASK_BODY;
        if (key == "headers") return MASK_HEADERS;
        if (key == "query") return MASK_QUERY;
        if (key == "params") return MASK_PARAMS;
        return 0;
    };
    while (!stack.empty()) {
        NodeIndex idx = stack.back();
        stack.pop_back();
        if (idx >= ast.size() || visited[idx]) continue;
        visited[idx] = 1;
        const ASTNode& node = ast.get(idx);
        if (node.type == NodeType::INDEX_ACCESS) {
            const ASTNode* leftNode = node.left < ast.size() ? &ast.get(node.left) : nullptr;
            if (leftNode && leftNode->type == NodeType::IDENTIFIER && leftNode->name == paramName) {
                const ASTNode* keyNode = node.right < ast.size() ? &ast.get(node.right) : nullptr;
                if (keyNode && keyNode->type == NodeType::LITERAL_STRING) {
                    const std::string& key = std::get<std::string>(keyNode->literal.data);
                    uint8_t bit = fieldBit(key);
                    if (bit == 0) unsafe = true;
                    else mask |= bit;
                } else {
                    unsafe = true;
                    if (node.right != INVALID_NODE) stack.push_back(node.right);
                }
                continue;
            }
        } else if (node.type == NodeType::VAR_ASSIGN && node.name == paramName) {
            unsafe = true;
        } else if (node.type == NodeType::IDENTIFIER && node.name == paramName) {
            unsafe = true;
        }
        if (node.left != INVALID_NODE) stack.push_back(node.left);
        if (node.right != INVALID_NODE) stack.push_back(node.right);
        if (node.extra != INVALID_NODE) stack.push_back(node.extra);
        for (NodeIndex child : node.children) {
            if (child != INVALID_NODE) stack.push_back(child);
        }
        if (unsafe) return MASK_ALL;
    }
    return unsafe ? MASK_ALL : mask;
}

} // namespace

// Register a user-defined function
void JIT::compileFuncDecl(const AST& ast, NodeIndex idx, bool isAsync) {
    const ASTNode& node = ast.get(idx);
    
    // Store function descriptor; standalone machine code will be emitted lazily when called
    FuncInfo info;
    info.bodyIndex = node.left;
    info.paramNames = node.paramNames;
    info.paramTypes = node.paramTypes;
    info.returnType = node.declaredType;
    info.isTyped = node.hasTypeAnnotations;
    info.compiledOffset = 0;
    info.isCompiled = false;
    info.isAsync = isAsync;
    info.queued = false;
    info.sourceAST = &ast;
    info.modulePrefix = currentModulePrefix;
    if (!node.paramNames.empty()) {
        info.requestFieldMask = analyzeRequestFieldMask(ast, node.left, node.paramNames[0]);
    } else {
        info.requestFieldMask = 0;
    }
    if (!isAsync && node.left != INVALID_NODE) {
        NodeIndex returnStatement = INVALID_NODE;
        const ASTNode& body = ast.get(node.left);
        if (body.type == NodeType::RETURN_STMT) {
            returnStatement = node.left;
        } else if (body.type == NodeType::BLOCK && body.children.size() == 1) {
            const ASTNode& only = ast.get(body.children[0]);
            if (only.type == NodeType::RETURN_STMT) returnStatement = body.children[0];
        }
        if (returnStatement != INVALID_NODE) {
            const ASTNode& retNode = ast.get(returnStatement);
            if (retNode.left != INVALID_NODE) {
                const ASTNode& expr = ast.get(retNode.left);
                if (expr.type == NodeType::LITERAL_STRING) {
                    info.hasConstantReturn = true;
                    info.constantReturn = std::get<std::string>(expr.literal.data);
                }
            }
        }
    }
    userFunctions[node.name] = info;
}

void JIT::ensureInlineArraySlots(const std::string& name) {
    auto it = inlineArrays.find(name);
    if (it == inlineArrays.end() || it->second.slotsAllocated) return;
    InlineArrayInfo& info = it->second;
    info.lenSlot = 0;
    info.slots.clear();
    info.slots.reserve(static_cast<size_t>(info.maxLen));
    for (int i = 0; i < info.maxLen; ++i) {
        int32_t valueSlot = allocateStackSlot();
        info.slots.push_back({valueSlot, valueSlot + 8});
    }
    info.slotsAllocated = true;
}

void JIT::analyzeInlineArrays(const AST& ast, NodeIndex bodyIndex, const std::vector<std::string>& params) {
    if (bodyIndex == INVALID_NODE || bodyIndex >= ast.size()) return;
    std::unordered_set<std::string> paramSet(params.begin(), params.end());
    std::unordered_set<std::string> candidates;
    std::unordered_map<std::string, int> maxLens;

    std::vector<NodeIndex> stack;
    stack.push_back(bodyIndex);
    std::vector<char> visited(ast.size(), 0);
    while (!stack.empty()) {
        NodeIndex idx = stack.back();
        stack.pop_back();
        if (idx == INVALID_NODE || idx >= ast.size() || visited[idx]) continue;
        visited[idx] = 1;
        const ASTNode& node = ast.get(idx);
        if (node.type == NodeType::VAR_ASSIGN && node.left != INVALID_NODE) {
            const ASTNode& rhs = ast.get(node.left);
            if (rhs.type == NodeType::ARRAY_LITERAL && rhs.children.size() <= 8 &&
                !paramSet.count(node.name) && !activeVisibleGlobals.count(node.name) &&
                !topLevelVars.count(node.name)) {
                candidates.insert(node.name);
                int len = static_cast<int>(rhs.children.size());
                auto mit = maxLens.find(node.name);
                if (mit == maxLens.end() || len > mit->second) maxLens[node.name] = len;
            }
        }
        if (node.left != INVALID_NODE) stack.push_back(node.left);
        if (node.right != INVALID_NODE) stack.push_back(node.right);
        if (node.extra != INVALID_NODE) stack.push_back(node.extra);
        for (NodeIndex child : node.children) {
            if (child != INVALID_NODE) stack.push_back(child);
        }
    }
    if (candidates.empty()) return;

