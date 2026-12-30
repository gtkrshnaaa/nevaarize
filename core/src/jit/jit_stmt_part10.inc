        // Rethrow pending exception after finally finishes
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(hasPendingExSlot));
        buf.emit8(0x00);
        buf.emit8(0x0F); buf.emit8(0x84);
        size_t skipRethrowPatch = buf.getOffset();
        buf.emit32(0);

        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
        buf.emit32(static_cast<uint32_t>(pendingValSlot));
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
        buf.emit32(static_cast<uint32_t>(pendingTypeSlot));
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_throw_from_runtime));

        buf.patch32(skipRethrowPatch, static_cast<int32_t>(buf.getOffset() - (skipRethrowPatch + 4)));
    }
}

void JIT::compileThrow(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    JITValue expr = compileExpr(ast, node.left);

    int32_t valSlot = allocateStackSlot();
    int32_t typeSlot = allocateStackSlot();

    bool valHigh = static_cast<uint8_t>(expr.valueReg) >= 8;
    buf.emit8(0x48 | (valHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0x85 | ((static_cast<uint8_t>(expr.valueReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(valSlot));

    bool typeHigh = static_cast<uint8_t>(expr.typeReg) >= 8;
    buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
    buf.emit8(0x89);
    buf.emit8(0x85 | ((static_cast<uint8_t>(expr.typeReg) & 0x7) << 3));
    buf.emit32(static_cast<uint32_t>(typeSlot));

    freeReg(expr.valueReg);
    freeReg(expr.typeReg);

    // Load args into RDI/RSI and unwind via thread-local runtime helper (safe on worker threads)
    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
    buf.emit32(static_cast<uint32_t>(valSlot));
    buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5);
    buf.emit32(static_cast<uint32_t>(typeSlot));
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_throw_from_runtime));
}

// Compile return statement
void JIT::compileBreakOrContinue(const AST& ast, bool isBreak) {
    if (loopStack.empty()) {
        throw std::runtime_error(isBreak ? "'break' used outside of loop" : "'continue' used outside of loop");
    }
    CodeBuffer& buf = codegen.getCode();
    const LoopContext& loopCtx = loopStack.back();

    for (size_t i = tryFrameDepth; i > loopCtx.tryDepth; --i) {
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
        buf.emit8(0x53); // push rbx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_pop_exception_frame)); // call rax
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
        buf.emit8(0x5B); // pop rbx
        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(48); // add rsp, 48
    }

    if (activeFinallyBlocks.size() > loopCtx.finallyDepth) {
        auto savedFinally = activeFinallyBlocks;
        for (size_t i = savedFinally.size(); i > loopCtx.finallyDepth; --i) {
            activeFinallyBlocks.assign(savedFinally.begin(), savedFinally.begin() + static_cast<ptrdiff_t>(i - 1));
            compileStatement(ast, savedFinally[i - 1]);
        }
        activeFinallyBlocks = std::move(savedFinally);
    }

    buf.emit8(0xE9); // jmp rel32
    size_t patchOff = buf.getOffset();
    buf.emit32(0);
    if (isBreak) {
        loopStack.back().breakPatches.push_back(patchOff);
    } else {
        loopStack.back().continuePatches.push_back(patchOff);
    }
}

void JIT::compileReturn(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    CodeBuffer& buf = codegen.getCode();
    
    if (node.left != INVALID_NODE) {
        JITValue result = compileExpr(ast, node.left);
        
        // Move value to RAX and type to RDX safely without clobbering
        if (result.valueReg == X64Reg::RDX && result.typeReg == X64Reg::RAX) {
            buf.emit8(0x48); buf.emit8(0x87); buf.emit8(0xD0); // xchg rax, rdx
        } else if (result.typeReg == X64Reg::RAX) {
            // Move type from RAX to RDX before overwriting RAX with value
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xC2); // mov rdx, rax
            if (result.valueReg != X64Reg::RAX) {
                bool srcHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (srcHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | 0);
            }
        } else {
            if (result.valueReg != X64Reg::RAX) {
                bool srcHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                buf.emit8(0x48 | (srcHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC0 | ((static_cast<uint8_t>(result.valueReg) & 0x7) << 3) | 0);
            }
            if (result.typeReg != X64Reg::RDX) {
                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0xC2 | ((static_cast<uint8_t>(result.typeReg) & 0x7) << 3));
            }
        }
        
        freeReg(result.valueReg);
        freeReg(result.typeReg);
    } else {
        // Return 0 (value)
        buf.emit8(0x48);
        buf.emit8(0x31);
        buf.emit8(0xC0);
        
        // Type = 0 (int)
        buf.emit8(0x48);
        buf.emit8(0x31);
        buf.emit8(0xD2);
    }

    // G017: Deterministic auto-free for still-owned GC-bypassing *T cells on return
    if (!jitOwnedPtrVars.empty()) {
        std::string skipName;
        if (node.left != INVALID_NODE && ast.get(node.left).type == NodeType::IDENTIFIER) {
            skipName = ast.get(node.left).name;
        }
        buf.emit8(0x50); // push rax (return value)
        buf.emit8(0x52); // push rdx (return type)
        for (const std::string& nm : jitOwnedPtrVars) {
            if (nm == skipName) continue;
            auto vit = variables.find(nm);
            if (vit == variables.end() || vit->second.isXMMRegister) continue;
            buf.emit8(0x53);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
            if (vit->second.isRegister) {
                uint8_t src = static_cast<uint8_t>(vit->second.reg);
                buf.emit8(0x48 | (src >= 8 ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(static_cast<uint8_t>(0xC7 | ((src & 7) << 3))); // mov rdi, src
            } else {
                emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, vit->second.stackOffset);
            }
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_ptr_free));
            buf.emit8(0xFF); buf.emit8(0xD0);
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
            buf.emit8(0x5B);
        }
        buf.emit8(0x5A); // pop rdx
        buf.emit8(0x58); // pop rax
    }

    if (!activeFinallyBlocks.empty()) {
        int32_t retValSlot = allocateStackSlot();
        int32_t retTypeSlot = allocateStackSlot();
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retValSlot));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));

        auto savedFinally = activeFinallyBlocks;
        for (size_t i = savedFinally.size(); i > 0; --i) {
            activeFinallyBlocks.assign(savedFinally.begin(), savedFinally.begin() + static_cast<ptrdiff_t>(i - 1));
            compileStatement(ast, savedFinally[i - 1]);
        }
        activeFinallyBlocks = savedFinally;

        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x85);
        buf.emit32(static_cast<uint32_t>(retValSlot));
        buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
        buf.emit32(static_cast<uint32_t>(retTypeSlot));
    }
    
    if (!inFunctionCall) {
        if (currentFunctionHasTry) {
            // Unwind any active exception frames belonging to this returning frame
            buf.emit8(0x50); // push rax
            buf.emit8(0x52); // push rdx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xEF); // mov rdi, rbp
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
            emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_pop_frames_for_rbp));
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx
            buf.emit8(0x5A); // pop rdx
            buf.emit8(0x58); // pop rax
        }
        if (compilingStandaloneFn) {
            const int64_t depthTls = jit_call_depth_tls_offset();
            buf.emit8(0x64); buf.emit8(0x48); buf.emit8(0x8B); // mov rcx, fs:[depth]
            buf.emit8(0x0C); buf.emit8(0x25);
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(depthTls)));
            buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
            buf.emit8(0x0F); buf.emit8(0x8E); // jle skip
            size_t skipPatch = buf.getOffset(); buf.emit32(0);
            buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0xC9); // dec rcx
            buf.emit8(0x64); buf.emit8(0x48); buf.emit8(0x89); // mov fs:[depth], rcx
            buf.emit8(0x0C); buf.emit8(0x25);
            buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(depthTls)));
            size_t doneOffset = buf.getOffset();
            buf.patch32(skipPatch, static_cast<uint32_t>(doneOffset - (skipPatch + 4)));
        }
        emitEpilogue(!(compilingStandaloneFn && currentFunctionScalarOnly));
    } else {
        // Emit JMP to end of inlined function body (patched later)
        buf.emit8(0xE9); // JMP rel32
        inlinedReturnPatches.push_back(buf.getOffset());
        buf.emit32(0); // Placeholder
    }
}


void JIT::compileCall(const AST& ast, NodeIndex idx) {
    const ASTNode& node = ast.get(idx);
    emitGCSafepoint();
    
    // Get the function name
    if (node.left == INVALID_NODE) return;
    const ASTNode& callee = ast.get(node.left);
    
    if (callee.type != NodeType::IDENTIFIER && callee.type != NodeType::MEMBER_ACCESS) {
        throw std::runtime_error("Unsupported callee expression in call statement");
    }
    
    CodeBuffer& buf = codegen.getCode();
    std::string funcName = callee.name;
    bool isStdlibIoCall = false;
    
    // Check for MEMBER_ACCESS (module calls)
    if (callee.type == NodeType::MEMBER_ACCESS) {
        const std::string& memberName = callee.name;
        
        // Check for module namespace calls (e.g., math.square())
        if (callee.left != INVALID_NODE) {
            const ASTNode& moduleNode = ast.get(callee.left);
            if (moduleNode.type == NodeType::IDENTIFIER) {
                const std::string& moduleAlias = moduleNode.name;
                
                // Check if this is a loaded module
                if (modules.count(moduleAlias)) {
                    const std::string& memberFuncName = callee.name;
                    std::string namespacedName = moduleAlias + "_" + memberFuncName;
                    
                    // Call the namespaced function
                    if (userFunctions.count(namespacedName)) {
                        JITValue result = compileUserCall(ast, idx, namespacedName);
                        freeReg(result.valueReg);
                        freeReg(result.typeReg);
                        return;
                    }
                }
                
                // Check if this is a standard library alias
                if (stdlibAliases.count(moduleAlias)) {
                    const std::string& moduleName = stdlibAliases[moduleAlias];
                    if (moduleName == "io") {
                        if (memberName == "Println" || memberName == "print") {
                            funcName = "print";
                            isStdlibIoCall = true;
                        } else if (memberName == "Write" || memberName == "write") {
                            funcName = "write";
                            isStdlibIoCall = true;
                        }
                    }
                }
            }
        }
        
        if (!isStdlibIoCall) {
            if (userFunctions.count(memberName)) {
                 JITValue result = compileUserCall(ast, idx, memberName);
                 freeReg(result.valueReg);
                 freeReg(result.typeReg);
                 return;
            }
            
            JITValue result = compileExpr(ast, idx);
            freeReg(result.valueReg);
            freeReg(result.typeReg);
            return;
        }
    }
    
    // Handle built-in print function
    if (funcName == "print") {
        // Compile each argument and print it
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (i > 0) emitPrintSpace();
            
            const ASTNode& argNode = ast.get(node.children[i]);
            
            // Check if argument is a string literal
            if (argNode.type == NodeType::LITERAL_STRING) {
                // Simplification: direct print
                std::string strVal = std::get<std::string>(argNode.literal.data);
                // Simple escape processing
                std::string processed;
                for (size_t j = 0; j < strVal.length(); ++j) {
                    if (strVal[j] == '\\' && j + 1 < strVal.length()) {
                        char next = strVal[j + 1];
                        if (next == 'n') { processed += '\n'; ++j; }
                        else if (next == 't') { processed += '\t'; ++j; }
                        else processed += strVal[j];
                    } else {
                        processed += strVal[j];
                    }
                }
                emitPrintStringNoNewline(processed);
            } else {
                JITValue val = compileExpr(ast, node.children[i]);
                int32_t valSlot = allocateStackSlot();
                int32_t typeSlot = allocateStackSlot();

                bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));

                bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(typeSlot));

                freeReg(val.valueReg);
                freeReg(val.typeReg);

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_print_value_no_newline));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
        }
        emitPrintNewline();
    } else if (funcName == "write") {
        for (NodeIndex argIdx : node.children) {
            const ASTNode& argNode = ast.get(argIdx);
            if (argNode.type == NodeType::LITERAL_STRING) {
                std::string strVal = std::get<std::string>(argNode.literal.data);
                // Simple escape processing
                std::string processed;
                for (size_t j = 0; j < strVal.length(); ++j) {
                    if (strVal[j] == '\\' && j + 1 < strVal.length()) {
                        char next = strVal[j + 1];
                        if (next == 'n') { processed += '\n'; ++j; }
                        else if (next == 't') { processed += '\t'; ++j; }
                        else processed += strVal[j];
                    } else {
                        processed += strVal[j];
                    }
                }
                emitPrintStringNoNewline(processed);
            } else {
                JITValue val = compileExpr(ast, argIdx);
                int32_t valSlot = allocateStackSlot();
                int32_t typeSlot = allocateStackSlot();

                bool valHigh = static_cast<uint8_t>(val.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(valSlot));

                bool typeHigh = static_cast<uint8_t>(val.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(val.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(typeSlot));

                freeReg(val.valueReg);
                freeReg(val.typeReg);

                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(valSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(typeSlot));
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_print_value_no_newline));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E);
                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
        }
    } else {
        std::string resolvedFunc = resolveUserFunctionName(funcName);
        if (!resolvedFunc.empty()) {
            // User-defined function call
            JITValue val = compileUserCall(ast, idx, resolvedFunc);
            freeReg(val.valueReg);
            freeReg(val.typeReg);
        } else {
            JITValue val = compileExpr(ast, idx);
            freeReg(val.valueReg);
            freeReg(val.typeReg);
        }
    }
}


} // namespace nevaarize
