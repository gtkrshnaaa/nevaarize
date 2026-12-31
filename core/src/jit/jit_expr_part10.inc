                if (memberName == "reserve" || memberName == "Reserve") {
                    if (node.children.empty()) return objVal;
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t argValSlot = allocateStackSlot();
                    int32_t argTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argValSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);
                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_map_reserve),
                                          {objSlot, argValSlot, argTypeSlot}, 6);
                }
                if (memberName == "has") {
                    // map.has(key)
                    if (node.children.empty()) return objVal;
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    int32_t argTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);

                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_map_has_key_typed), {objSlot, argSlot, argTypeSlot}, 0);
                }
                if (memberName == "get") {
                    // map.get(key, default)
                    if (node.children.empty()) return objVal;
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    JITValue keyVal = compileExpr(ast, node.children[0]);
                    int32_t keySlot = allocateStackSlot();
                    int32_t keyTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, keySlot, keyVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, keyTypeSlot, keyVal.typeReg);
                    freeReg(keyVal.valueReg);
                    freeReg(keyVal.typeReg);

                    int32_t defSlot = allocateStackSlot();
                    int32_t defTypeSlot = allocateStackSlot();
                    if (node.children.size() > 1) {
                        JITValue defVal = compileExpr(ast, node.children[1]);
                        emitStoreDisp32(buf, X64Reg::RBP, defSlot, defVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, defTypeSlot, defVal.typeReg);
                        freeReg(defVal.valueReg);
                        freeReg(defVal.typeReg);
                    } else {
                        emitStoreDisp32ImmZero(buf, defSlot);
                        emitStoreDisp32ImmZero(buf, defTypeSlot);
                    }
                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_map_get_default),
                                          {objSlot, keySlot, keyTypeSlot, defSlot, defTypeSlot}, -1, false);
                }
                
                if (memberName == "remove") {
                    // map.remove(key) or array.remove(index)
                    if (node.children.empty()) return objVal;
                    int32_t objSlot = allocateStackSlot();
                    int32_t objTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, objTypeSlot, objVal.typeReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);

                    JITValue argVal = compileExpr(ast, node.children[0]);
                    int32_t argSlot = allocateStackSlot();
                    int32_t argTypeSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, argSlot, argVal.valueReg);
                    emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                    freeReg(argVal.valueReg);
                    freeReg(argVal.typeReg);

                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_remove_value_typed), {objSlot, objTypeSlot, argSlot, argTypeSlot}, 0);
                }
                
                if ((memberName == "map" || memberName == "filter") && node.children.size() == 1 &&
                    ast.get(node.children[0]).type == NodeType::IDENTIFIER) {
                    const std::string& fnName = ast.get(node.children[0]).name;
                    auto fit = userFunctions.find(fnName);
                    if (fit != userFunctions.end()) {
                        if (!fit->second.isCompiled && !fit->second.queued) {
                            fit->second.queued = true;
                            pendingFunctionQueue.push_back(fnName);
                        }
                        int32_t objSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                        X64Reg fnReg = allocateReg();
                        bool fnHigh = static_cast<uint8_t>(fnReg) >= 8;
                        buf.emit8(0x48 | (fnHigh ? 0x01 : 0));
                        buf.emit8(0xB8 + (static_cast<uint8_t>(fnReg) & 0x7));
                        fit->second.addrPatches.push_back(buf.getOffset());
                        buf.emit64(0);
                        int32_t fnSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, fnSlot, fnReg);
                        freeReg(fnReg);
                        uint64_t helper = (memberName == "filter")
                            ? reinterpret_cast<uint64_t>(jit_array_filter_fn)
                            : reinterpret_cast<uint64_t>(jit_array_map_fn);
                        return emitNativeCall(helper, {objSlot, fnSlot}, 5, false);
                    }
                }
                if (memberName == "keys") {
                    // map.keys() -> returns JITArray
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_keys));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(ValueType::ARRAY));
                    return result;
                }
                
                if (memberName == "values") {
                    // map.values() -> returns JITArray
                    int32_t retSlot = allocateStackSlot();
                    
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_map_values));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(static_cast<uint64_t>(ValueType::ARRAY));
                    return result;
                }
                
                if (memberName == "sum") {
                    // arr.sum() -> uses SIMD acceleration
                    int32_t retSlot = allocateStackSlot();
                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                    
                    buf.emit8(0x53); // push rbx
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                    
                    bool objHi = static_cast<uint8_t>(objReg) >= 8;
                    buf.emit8(0x48 | (objHi ? 0x04 : 0));
                    buf.emit8(0x89); buf.emit8(0xC7 | ((static_cast<uint8_t>(objReg) & 0x7) << 3));
                    
                    buf.emit8(0x48); buf.emit8(0xB8);
                    buf.emit64(reinterpret_cast<uint64_t>(jit_simd_sum));
                    buf.emit8(0xFF); buf.emit8(0xD0);
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                    buf.emit8(0x5B); // pop rbx
                    
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                    
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    
                    X64Reg dst = allocateReg();
                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                    buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                    buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                    buf.emit32(static_cast<uint32_t>(retSlot));
                    
                    JITValue result;
                    result.valueReg = dst;
                    result.typeReg = allocateReg();
                    bool tHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                    buf.emit8(0x48 | (tHigh ? 0x01 : 0));
                    buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                    buf.emit64(1); // FLOAT
                    return result;
                }
                
                if (memberName == "sort" || memberName == "Sort") {
                    int32_t objSlot = allocateStackSlot();
                    emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                    freeReg(objVal.valueReg);
                    freeReg(objVal.typeReg);
                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_array_sort), {objSlot}, 5, false);
                }
                if (memberName == "addScalar" || memberName == "AddScalar" ||
                    memberName == "mulAdd" || memberName == "MulAdd" || memberName == "affine") {
                    if (!node.children.empty()) {
                        int32_t objSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                        bool isMulAdd = memberName == "mulAdd" || memberName == "MulAdd" || memberName == "affine";
                        JITValue argVal = compileExpr(ast, node.children[0]);
                        int32_t argValSlot = allocateStackSlot();
                        int32_t argTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, argValSlot, argVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                        freeReg(argVal.valueReg);
                        freeReg(argVal.typeReg);
                        if (!isMulAdd) {
                            return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_add_scalar),
                                                  {objSlot, argValSlot, argTypeSlot}, 5);
                        }
                        if (node.children.size() < 2) {
                            return objVal;
                        }
                        JITValue addVal = compileExpr(ast, node.children[1]);
                        int32_t addValSlot = allocateStackSlot();
                        int32_t addTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, addValSlot, addVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, addTypeSlot, addVal.typeReg);
                        freeReg(addVal.valueReg);
                        freeReg(addVal.typeReg);
                        return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_mul_add),
                                              {objSlot, argValSlot, argTypeSlot, addValSlot, addTypeSlot}, 5);
                    }
                }

                if (memberName == "dot" || memberName == "add" || memberName == "sub" || memberName == "mul" || memberName == "scale") {
                    if (!node.children.empty()) {
                        int32_t objSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);

                        JITValue argVal = compileExpr(ast, node.children[0]);
                        int32_t argValSlot = allocateStackSlot();
                        int32_t argTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, argValSlot, argVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, argVal.typeReg);
                        freeReg(argVal.valueReg);
                        freeReg(argVal.typeReg);

                        uint64_t targetFn = reinterpret_cast<uint64_t>(jit_simd_add);
                        int64_t resType = 5; // ARRAY
                        if (memberName == "sub") targetFn = reinterpret_cast<uint64_t>(jit_simd_sub);
                        else if (memberName == "mul") targetFn = reinterpret_cast<uint64_t>(jit_simd_mul);
                        else if (memberName == "dot") { targetFn = reinterpret_cast<uint64_t>(jit_simd_dot); resType = 1; }
                        else if (memberName == "scale") targetFn = reinterpret_cast<uint64_t>(jit_simd_scale);

                        return emitNativeCall(targetFn, {objSlot, argValSlot, argTypeSlot}, resType);
                    }
                }
                
                freeReg(objVal.valueReg);
                freeReg(objVal.typeReg);
            }

            throw std::runtime_error("Unsupported call or unknown function/method: '" + callee.name + "'");
        }
        
        case NodeType::ARRAY_LITERAL: {
            // Allocate array using JIT runtime helper
            size_t elemCount = node.children.size();
            if (elemCount == 0) {
                return emitNativeCall(reinterpret_cast<uint64_t>(jit_alloc_empty_array), {}, 5, false);
            }
            bool hasSpread = false;
            for (NodeIndex ch : node.children) {
                if (ast.get(ch).type == NodeType::SPREAD) { hasSpread = true; break; }
            }
            if (hasSpread) {
                CodeBuffer& sbuf = codegen.getCode();
                JITValue dst = emitNativeCall(reinterpret_cast<uint64_t>(jit_alloc_empty_array), {}, 5, false);
                int32_t dstSlot = allocateStackSlot();
                emitStoreDisp32(sbuf, X64Reg::RBP, dstSlot, dst.valueReg);
                freeReg(dst.valueReg);
                freeReg(dst.typeReg);
                for (NodeIndex ch : node.children) {
                    const ASTNode& cn = ast.get(ch);
                    if (cn.type == NodeType::SPREAD) {
                        JITValue sv = compileExpr(ast, cn.left);
                        int32_t srcSlot = allocateStackSlot();
                        emitStoreDisp32(sbuf, X64Reg::RBP, srcSlot, sv.valueReg);
                        freeReg(sv.valueReg);
                        freeReg(sv.typeReg);
                        JITValue nextDst = emitNativeCall(reinterpret_cast<uint64_t>(jit_array_spread_into), {dstSlot, srcSlot}, 5, false);
                        emitStoreDisp32(sbuf, X64Reg::RBP, dstSlot, nextDst.valueReg);
                        freeReg(nextDst.valueReg);
                        freeReg(nextDst.typeReg);
                    } else {
                        JITValue ev = compileExpr(ast, ch);
                        int32_t evSlot = allocateStackSlot();
                        int32_t etSlot = allocateStackSlot();
                        emitStoreDisp32(sbuf, X64Reg::RBP, evSlot, ev.valueReg);
                        emitStoreDisp32(sbuf, X64Reg::RBP, etSlot, ev.typeReg);
                        freeReg(ev.valueReg);
                        freeReg(ev.typeReg);
                        JITValue nextDst = emitNativeCall(reinterpret_cast<uint64_t>(jit_array_push_typed), {dstSlot, evSlot, etSlot}, 5, false);
                        emitStoreDisp32(sbuf, X64Reg::RBP, dstSlot, nextDst.valueReg);
                        freeReg(nextDst.valueReg);
                        freeReg(nextDst.typeReg);
                    }
                }
                JITValue out;
                out.valueReg = allocateReg();
                out.typeReg = allocateReg();
                emitLoadDisp32(sbuf, out.valueReg, X64Reg::RBP, dstSlot);
                emitMovImm64(sbuf, out.typeReg, 5);
                return out;
            }
            CodeBuffer& buf = codegen.getCode();
            std::function<bool(NodeIndex)> isStrictIntTree = [&](NodeIndex idx) -> bool {
                if (idx == INVALID_NODE) return false;
                const ASTNode& en = ast.get(idx);
                if (en.type == NodeType::LITERAL_INT) return true;
                if (en.type == NodeType::IDENTIFIER) {
                    return knownIntVars.count(en.name) > 0 && !knownFloatVars.count(en.name);
                }
                if (en.type == NodeType::UNARY_OP) return isStrictIntTree(en.left);
                if (en.type == NodeType::BINARY_OP) {
                    if (en.binaryOp == BinaryOp::ADD || en.binaryOp == BinaryOp::SUB ||
                        en.binaryOp == BinaryOp::MUL || en.binaryOp == BinaryOp::DIV ||
                        en.binaryOp == BinaryOp::MOD) {
                        return isStrictIntTree(en.left) && isStrictIntTree(en.right);
                    }
                }
                return false;
            };
            bool allStrictInt = elemCount > 0;
            for (size_t i = 0; i < elemCount; ++i) {
                if (!isStrictIntTree(node.children[i])) { allStrictInt = false; break; }
            }
            if (allStrictInt) {
                const X64Reg callerSaved[] = {
                    X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                    X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                };
                std::vector<X64Reg> liveScratch;
                for (X64Reg r : callerSaved) {
                    if (regInUse[static_cast<int>(r)]) liveScratch.push_back(r);
                }
                X64Reg arrReg = allocateReg();
                for (X64Reg r : liveScratch) emitPushRegRaw(buf, r);
                buf.emit8(0x53); buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                emitMovImm64(buf, X64Reg::RDI, static_cast<uint64_t>(elemCount));
                emitXorReg(buf, X64Reg::RSI);
                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_alloc_typed_array_uninit));
                emitMovRegRegRaw(buf, arrReg, X64Reg::RAX);
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); buf.emit8(0x5B);
                for (auto it = liveScratch.rbegin(); it != liveScratch.rend(); ++it) {
                    emitPopRegRaw(buf, *it);
                }
                bool prevPinned = regPinned[static_cast<int>(arrReg)];
                regPinned[static_cast<int>(arrReg)] = true;
                for (size_t i = 0; i < elemCount; ++i) {
                    JITValue elemVal = compileExpr(ast, node.children[i]);
                    emitStoreDisp32Raw(buf, arrReg, static_cast<int32_t>(i * 8), elemVal.valueReg);
                    freeReg(elemVal.valueReg);
                    if (elemVal.typeReg != X64Reg::RSP) freeReg(elemVal.typeReg);
                }
                regPinned[static_cast<int>(arrReg)] = prevPinned;
                JITValue fastResult;
                fastResult.valueReg = arrReg;
                fastResult.typeReg = allocateReg();
                emitMovImm64(buf, fastResult.typeReg, 5);
                return fastResult;
            }
            emitGCSafepoint();
            
            int64_t litElemType = 0; // default INT
            int64_t firstKnownType = -1;
            bool mixedElemTypes = false;
            for (size_t i = 0; i < elemCount; ++i) {
                int64_t t = inferStaticArrayElemType(ast, node.children[i]);
                if (isStaticFloat(ast, node.children[i])) t = 1;
                if (t < 0) continue;
                if (firstKnownType < 0) {
                    firstKnownType = t;
                } else if (firstKnownType != t) {
                    mixedElemTypes = true;
                }
            }
            if (mixedElemTypes) {
                litElemType = 255;
            } else if (firstKnownType >= 0) {
                litElemType = firstKnownType;
            }
            
            // Call jit_alloc_typed_array(elemCount, litElemType)
            // Save Scratch
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57);                  // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            // RDI = elemCount
            buf.emit8(0x48); buf.emit8(0xBF);
            buf.emit64(static_cast<uint64_t>(elemCount));
            
            // RSI = litElemType
            buf.emit8(0x48); buf.emit8(0xBE);
            buf.emit64(static_cast<uint64_t>(litElemType));
            
            // Call jit_alloc_typed_array
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_typed_array));
            buf.emit8(0xFF); buf.emit8(0xD0);
            
            // RAX now holds dataPtr. Save it.
            int32_t tempOffset = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(tempOffset));
            
            // Restore Scratch
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                  // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58); // pop rdx, rcx, rax
            
            // Store each element
            for (size_t i = 0; i < elemCount; ++i) {
                JITValue elemVal = compileExpr(ast, node.children[i]);
                
                int32_t elemValSlot = allocateStackSlot();
                int32_t elemTypeSlot = allocateStackSlot();
                
                // Save elemVal.valueReg to elemValSlot
                bool valHigh = static_cast<uint8_t>(elemVal.valueReg) >= 8;
                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | ((static_cast<uint8_t>(elemVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(elemValSlot));
                
                // Save elemVal.typeReg to elemTypeSlot
                bool typeHigh = static_cast<uint8_t>(elemVal.typeReg) >= 8;
                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                buf.emit8(0x89);
                buf.emit8(0x85 | ((static_cast<uint8_t>(elemVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(elemTypeSlot));
                
                freeReg(elemVal.valueReg);
                freeReg(elemVal.typeReg);
                
                // Save Scratch
                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); buf.emit8(0x56); buf.emit8(0x57);
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                
                // Align stack
                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                // RDI = [rbp + tempOffset] (reloaded array base ptr)
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD);
                buf.emit32(static_cast<uint32_t>(tempOffset));
                
                // RSI = i
                buf.emit8(0x48); buf.emit8(0xBE); // mov rsi, imm64
                buf.emit64(static_cast<uint64_t>(i));
                
                // RDX = [rbp + elemValSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95);
                buf.emit32(static_cast<uint32_t>(elemValSlot));
                
                // RCX = [rbp + elemTypeSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D);
                buf.emit32(static_cast<uint32_t>(elemTypeSlot));
                
                // Call jit_array_set_typed
                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_set_typed));
                
                // Restore stack
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx

                // Restore Scratch
                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                buf.emit8(0x5F); buf.emit8(0x5E); buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
            }
            
            // Reload baseReg as array pointer
            X64Reg baseReg = allocateReg();
            bool baseHigh = static_cast<uint8_t>(baseReg) >= 8;
            buf.emit8(0x48 | (baseHigh ? 0x04 : 0));
            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(baseReg) & 0x7) << 3));
            buf.emit32(static_cast<uint32_t>(tempOffset));

            JITValue result;
            result.valueReg = baseReg;
            result.typeReg = allocateReg();
            bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
            buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
            buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
            buf.emit64(5); // ARRAY type tag
            return result;
        }
        
        case NodeType::MAP_LITERAL: {
            size_t elemCount = node.children.size() / 2;
            if (node.children.empty()) {
                return emitNativeCall(reinterpret_cast<uint64_t>(jit_alloc_empty_map), {}, 6, false);
            }
            bool mapHasSpread = false;
            for (size_t i = 0; i + 1 < node.children.size(); i += 2) {
                if (ast.get(node.children[i]).type == NodeType::SPREAD) { mapHasSpread = true; break; }
            }
            if (mapHasSpread) {
                CodeBuffer& mbuf = codegen.getCode();
                JITValue dst = emitNativeCall(reinterpret_cast<uint64_t>(jit_alloc_empty_map), {}, 6, false);
                int32_t dstSlot = allocateStackSlot();
                emitStoreDisp32(mbuf, X64Reg::RBP, dstSlot, dst.valueReg);
                freeReg(dst.valueReg);
                freeReg(dst.typeReg);
                for (size_t i = 0; i + 1 < node.children.size(); i += 2) {
                    const ASTNode& kn = ast.get(node.children[i]);
                    if (kn.type == NodeType::SPREAD) {
                        JITValue sv = compileExpr(ast, kn.left);
                        int32_t srcSlot = allocateStackSlot();
                        emitStoreDisp32(mbuf, X64Reg::RBP, srcSlot, sv.valueReg);
                        freeReg(sv.valueReg);
                        freeReg(sv.typeReg);
                        JITValue nextDst = emitNativeCall(reinterpret_cast<uint64_t>(jit_map_spread_into), {dstSlot, srcSlot}, 6, false);
                        emitStoreDisp32(mbuf, X64Reg::RBP, dstSlot, nextDst.valueReg);
                        freeReg(nextDst.valueReg);
                        freeReg(nextDst.typeReg);
                    } else {
                        JITValue kv = compileExpr(ast, node.children[i]);
                        int32_t kSlot = allocateStackSlot();
                        int32_t ktSlot = allocateStackSlot();
                        emitStoreDisp32(mbuf, X64Reg::RBP, kSlot, kv.valueReg);
                        emitStoreDisp32(mbuf, X64Reg::RBP, ktSlot, kv.typeReg);
                        freeReg(kv.valueReg);
                        freeReg(kv.typeReg);
                        JITValue vv = compileExpr(ast, node.children[i + 1]);
                        int32_t vSlot = allocateStackSlot();
                        int32_t vtSlot = allocateStackSlot();
                        emitStoreDisp32(mbuf, X64Reg::RBP, vSlot, vv.valueReg);
                        emitStoreDisp32(mbuf, X64Reg::RBP, vtSlot, vv.typeReg);
                        freeReg(vv.valueReg);
                        freeReg(vv.typeReg);
                        JITValue nextDst = emitNativeCall(reinterpret_cast<uint64_t>(jit_map_set_typed), {dstSlot, kSlot, vSlot, ktSlot, vtSlot}, 6, false);
                        emitStoreDisp32(mbuf, X64Reg::RBP, dstSlot, nextDst.valueReg);
                        freeReg(nextDst.valueReg);
                        freeReg(nextDst.typeReg);
                    }
                }
                JITValue out;
                out.valueReg = allocateReg();
                out.typeReg = allocateReg();
                emitLoadDisp32(mbuf, out.valueReg, X64Reg::RBP, dstSlot);
                emitMovImm64(mbuf, out.typeReg, 6);
                return out;
            }
            CodeBuffer& buf = codegen.getCode();
            if (elemCount > 0 && node.children.size() == elemCount * 2) {
                bool templateEligible = true;
                uint32_t dynamicCount = 0;
                std::vector<std::string> keys;
                keys.reserve(elemCount);
                for (size_t i = 0; i < elemCount; ++i) {
                    const ASTNode& keyNode = ast.get(node.children[i * 2]);
                    if (keyNode.type != NodeType::LITERAL_STRING) {
                        templateEligible = false;
                        break;
                    }
                    const std::string& key = std::get<std::string>(keyNode.literal.data);
                    for (const std::string& prior : keys) {
                        if (prior == key) {
                            templateEligible = false;
                            break;
                        }
                    }
                    if (!templateEligible) break;
                    keys.push_back(key);
                    const ASTNode& valueNode = ast.get(node.children[i * 2 + 1]);
                    bool constant = valueNode.type == NodeType::LITERAL_STRING ||
                                    valueNode.type == NodeType::LITERAL_INT ||
                                    valueNode.type == NodeType::LITERAL_FLOAT ||
                                    valueNode.type == NodeType::LITERAL_BOOL ||
                                    valueNode.type == NodeType::LITERAL_NIL;
                    if (!constant) ++dynamicCount;
                }
                if (templateEligible && dynamicCount <= 2) {
                    uint32_t desired = static_cast<uint32_t>(elemCount > 0 ? elemCount : 1);
                    uint32_t capacity = 1;
                    while (capacity < desired) capacity *= 2;
                    size_t templateBytes = sizeof(JitMapLiteralTemplate) +
                        (elemCount > 0 ? (elemCount - 1) * sizeof(JitMapLiteralEntry) : 0);
                    auto storage = std::make_unique<char[]>(templateBytes);
                    auto* mapTemplate = reinterpret_cast<JitMapLiteralTemplate*>(storage.get());
                    mapTemplate->capacity = capacity;
                    mapTemplate->count = static_cast<uint32_t>(elemCount);
                    mapTemplate->dynamicCount = dynamicCount;
                    mapTemplate->usedSlotMask = 0;
                    mapTemplate->jsonId = 0;
                    mapTemplate->reserved = static_cast<uint32_t>(
                        sizeof(JITMap) + static_cast<size_t>(capacity - 1) * sizeof(JITMapEntry));
                    mapTemplate->dynamicSlot0 = 0;
                    mapTemplate->dynamicSlot1 = 0;
                    mapTemplate->mapImage = nullptr;
                    std::vector<uint8_t> occupied(capacity, 0);
                    uint32_t nextDynamic = 0;
                    for (size_t i = 0; i < elemCount; ++i) {
                        JitMapLiteralEntry& entry = mapTemplate->entries[i];
                        const std::string& key = keys[i];
                        entry.key = reinterpret_cast<int64_t>(jit_alloc_immortal_string(key));
                        uint32_t hash = jitHashBytes32(key.data(), key.size());
                        uint32_t slot = hash & (capacity - 1);
                        while (occupied[slot]) slot = (slot + 1) & (capacity - 1);
                        occupied[slot] = 1;
                        if (capacity <= 32) mapTemplate->usedSlotMask |= (1u << slot);
                        entry.slot = slot;
                        entry.reserved = 0;
                        const ASTNode& valueNode = ast.get(node.children[i * 2 + 1]);
                        entry.dynamicIndex = -1;
                        entry.constantType = 3;
                        entry.constantValue = 0;
                        switch (valueNode.type) {
                            case NodeType::LITERAL_STRING: {
                                entry.constantValue = reinterpret_cast<int64_t>(
                                    jit_alloc_immortal_string(std::get<std::string>(valueNode.literal.data)));
                                entry.constantType = 4;
                                break;
                            }
                            case NodeType::LITERAL_INT:
                                entry.constantValue = std::get<int64_t>(valueNode.literal.data);
                                entry.constantType = 0;
                                break;
                            case NodeType::LITERAL_FLOAT: {
                                double value = std::get<double>(valueNode.literal.data);
                                int64_t bits = 0;
                                std::memcpy(&bits, &value, sizeof(bits));
                                entry.constantValue = bits;
                                entry.constantType = 1;
                                break;
                            }
                            case NodeType::LITERAL_BOOL:
                                entry.constantValue = std::get<bool>(valueNode.literal.data) ? 1 : 0;
                                entry.constantType = 2;
                                break;
                            case NodeType::LITERAL_NIL:
                                entry.constantValue = 0;
                                entry.constantType = 3;
                                break;
                            default:
                                entry.dynamicIndex = static_cast<int8_t>(nextDynamic++);
                                if (entry.dynamicIndex == 0) mapTemplate->dynamicSlot0 = slot;
                                else if (entry.dynamicIndex == 1) mapTemplate->dynamicSlot1 = slot;
                                break;
                        }
                    }
                    void* templatePtr = storage.get();
                    mapTemplate->jsonId = jit_register_map_literal_template_json(mapTemplate);
                    {
                        const size_t imageBytes = mapTemplate->reserved;
                        auto image = std::make_unique<char[]>(imageBytes);
                        JITMap* imageMap = reinterpret_cast<JITMap*>(image.get());
                        imageMap->magic = JIT_MAP_MAGIC;
                        imageMap->padding = mapTemplate->jsonId | JIT_MAP_REF_FLAG;
                        imageMap->capacity = static_cast<int64_t>(capacity);
                        imageMap->size = static_cast<int64_t>(elemCount);
                        for (size_t i = 0; i < elemCount; ++i) {
                            const JitMapLiteralEntry& entry = mapTemplate->entries[i];
                            JITMapEntry& target = imageMap->entries[entry.slot];
                            target.key = entry.key;
                            target.value = entry.dynamicIndex < 0 ? entry.constantValue : 0;
                            target.state = 1;
                            target.keyType = 4;
                            target.valType = entry.dynamicIndex < 0
                                ? entry.constantType : static_cast<int8_t>(3);
                        }
                        mapTemplate->mapImage = image.get();
                        mapLiteralImages.push_back(std::move(image));
                    }
                    mapLiteralTemplates.push_back(std::move(storage));
                    std::vector<int32_t> valueSlots;
                    std::vector<int32_t> typeSlots;
                    valueSlots.reserve(dynamicCount);
                    typeSlots.reserve(dynamicCount);
                    for (size_t i = 0; i < elemCount; ++i) {
                        const ASTNode& valueNode = ast.get(node.children[i * 2 + 1]);
                        bool constant = valueNode.type == NodeType::LITERAL_STRING ||
                                        valueNode.type == NodeType::LITERAL_INT ||
                                        valueNode.type == NodeType::LITERAL_FLOAT ||
                                        valueNode.type == NodeType::LITERAL_BOOL ||
                                        valueNode.type == NodeType::LITERAL_NIL;
                        if (constant) continue;
                        JITValue valVal = compileExpr(ast, node.children[i * 2 + 1]);
                        int32_t vValSlot = allocateStackSlot();
                        int32_t vTypeSlot = allocateStackSlot();
                        bool vh = static_cast<uint8_t>(valVal.valueReg) >= 8;
                        buf.emit8(0x48 | (vh ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.valueReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(vValSlot));
                        bool vth = static_cast<uint8_t>(valVal.typeReg) >= 8;
                        buf.emit8(0x48 | (vth ? 0x04 : 0));
                        buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.typeReg) & 0x7) << 3));
                        buf.emit32(static_cast<uint32_t>(vTypeSlot));
                        freeReg(valVal.valueReg);
                        freeReg(valVal.typeReg);
                        valueSlots.push_back(vValSlot);
                        typeSlots.push_back(vTypeSlot);
                    }
                    int32_t templateSlot = allocateStackSlot();
                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(templatePtr));
                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                    buf.emit32(static_cast<uint32_t>(templateSlot));
                    std::vector<int32_t> argSlots;
                    argSlots.push_back(templateSlot);
                    uint64_t helper = reinterpret_cast<uint64_t>(jit_map_create_const_template);
                    if (dynamicCount == 1) {
                        argSlots.push_back(valueSlots[0]);
                        argSlots.push_back(typeSlots[0]);
                        helper = reinterpret_cast<uint64_t>(jit_map_create_template1);
                    } else if (dynamicCount == 2) {
                        argSlots.push_back(valueSlots[0]);
                        argSlots.push_back(typeSlots[0]);
                        argSlots.push_back(valueSlots[1]);
                        argSlots.push_back(typeSlots[1]);
                        helper = reinterpret_cast<uint64_t>(jit_map_create_template2);
                    }
                    return emitNativeCall(helper, argSlots, 6);
                }
            }
            emitGCSafepoint();
            
            // Call jit_alloc_map(elemCount)
            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); // push rax, rcx, rdx
            buf.emit8(0x56); buf.emit8(0x57);                  // push rsi, rdi
            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); // push r8, r9
            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); // push r10, r11
            
            buf.emit8(0x53); // push rbx
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

            // RDI = elemCount
            buf.emit8(0x48); buf.emit8(0xBF);
            buf.emit64(static_cast<uint64_t>(elemCount));
            
            buf.emit8(0x48); buf.emit8(0xB8);
            buf.emit64(reinterpret_cast<uint64_t>(jit_alloc_map));
            buf.emit8(0xFF); buf.emit8(0xD0);

            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
            buf.emit8(0x5B); // pop rbx
            
            int32_t tempOffset = allocateStackSlot();
            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
            buf.emit32(static_cast<uint32_t>(tempOffset));
            
            buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A); // pop r11, r10
            buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58); // pop r9, r8
            buf.emit8(0x5F); buf.emit8(0x5E);                  // pop rdi, rsi
            buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58); // pop rdx, rcx, rax
            
            for (size_t i = 0; i < node.children.size() && i + 1 < node.children.size(); i += 2) {
                JITValue keyVal = compileExpr(ast, node.children[i]);
                int32_t kValSlot = allocateStackSlot();
                int32_t kTypeSlot = allocateStackSlot();
                bool kh = static_cast<uint8_t>(keyVal.valueReg) >= 8;
                buf.emit8(0x48 | (kh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(keyVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(kValSlot));
                bool kth = static_cast<uint8_t>(keyVal.typeReg) >= 8;
                buf.emit8(0x48 | (kth ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(keyVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(kTypeSlot));
                freeReg(keyVal.valueReg);
                freeReg(keyVal.typeReg);
                
                JITValue valVal = compileExpr(ast, node.children[i + 1]);
                int32_t vValSlot = allocateStackSlot();
                int32_t vTypeSlot = allocateStackSlot();
                bool vh = static_cast<uint8_t>(valVal.valueReg) >= 8;
                buf.emit8(0x48 | (vh ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.valueReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(vValSlot));
                bool vth = static_cast<uint8_t>(valVal.typeReg) >= 8;
                buf.emit8(0x48 | (vth ? 0x04 : 0));
                buf.emit8(0x89); buf.emit8(0x85 | ((static_cast<uint8_t>(valVal.typeReg) & 0x7) << 3));
                buf.emit32(static_cast<uint32_t>(vTypeSlot));
                freeReg(valVal.valueReg);
                freeReg(valVal.typeReg);
                
                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52); 
                buf.emit8(0x56); buf.emit8(0x57);                  
                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51); 
                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53); 

                buf.emit8(0x53); // push rbx
                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                
                // RDI = [rbp + tempOffset], RSI = [rbp + kValSlot], RDX = [rbp + vValSlot]
                // RCX = [rbp + kTypeSlot], R8 = [rbp + vTypeSlot]
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xBD); buf.emit32(static_cast<uint32_t>(tempOffset));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0xB5); buf.emit32(static_cast<uint32_t>(kValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x95); buf.emit32(static_cast<uint32_t>(vValSlot));
                buf.emit8(0x48); buf.emit8(0x8B); buf.emit8(0x8D); buf.emit32(static_cast<uint32_t>(kTypeSlot));
                buf.emit8(0x4C); buf.emit8(0x8B); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(vTypeSlot));
                
                // Call jit_map_set_typed (returns new map ptr in RAX)
                buf.emit8(0x48); buf.emit8(0xB8);
                buf.emit64(reinterpret_cast<uint64_t>(jit_map_set_typed));
                buf.emit8(0xFF); buf.emit8(0xD0);

                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                buf.emit8(0x5B); // pop rbx
                
