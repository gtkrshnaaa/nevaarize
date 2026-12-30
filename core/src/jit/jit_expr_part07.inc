                        if (moduleName == "json" && (memberName == "ParseJSON" || memberName == "ParseJSONString" || memberName == "StreamValue" || memberName == "streamValue")) {
                            jit_json_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();
                            if (node.children.empty()) {
                                X64Reg dst = allocateReg();
                                emitMovImm64(buf, dst, 0); // nil
                                JITValue result; result.valueReg = dst; result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 0); // nil type
                                return result;
                            }
                            JITValue argVal = compileExpr(ast, node.children[0]);
                            buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                            buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                            buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                            bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                            buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                            buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3) | 7);

                            // Step 1: Align Stack for CALL
                            buf.emit8(0x53); // push rbx
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                            // Step 2: Prepare second argument (RSI) as address of type slot
                            // We use ONE 16-byte slot: [rbp + slot] for Value, [rbp + slot + 8] for Type
                            int32_t slot = allocateStackSlot();
                            buf.emit8(0x48); buf.emit8(0x8D); buf.emit8(0xB5);
                            buf.emit32(static_cast<uint32_t>(slot + 8)); // address of type field
                            
                            // Step 3: Call the function (first arg RDI already set)
                            if (memberName == "ParseJSON") {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_parse_file));
                            } else if (memberName == "StreamValue" || memberName == "streamValue") {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_stream_value));
                            } else {
                                emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_json_parse_string));
                            }
                            buf.emit8(0xFF); buf.emit8(0xD0);
                            
                            // Step 4: Restore Stack Pointer
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                            buf.emit8(0x5B); // pop rbx

                            // RAX = ptr. Type already in [rbp + slot + 8].

                            // Step 5: Save RAX to Value part of the slot
                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                            buf.emit32(static_cast<uint32_t>(slot));

                            // Step 6: Restore scratch registers
                            buf.emit8(0x41); buf.emit8(0x5B); // pop r11
                            buf.emit8(0x41); buf.emit8(0x5A); // pop r10
                            buf.emit8(0x41); buf.emit8(0x59); // pop r9
                            buf.emit8(0x41); buf.emit8(0x58); // pop r8
                            buf.emit8(0x5A); // pop rdx
                            buf.emit8(0x59); // pop rcx
                            buf.emit8(0x58); // pop rax

                            freeReg(argVal.valueReg); freeReg(argVal.typeReg);

                            // Step 7: Restore results to fresh registers for use in JIT
                            X64Reg dstPtr = allocateReg();
                            X64Reg dstType = allocateReg();

                            // mov dstPtr, [rbp + slot]
                            buf.emit8(0x48 | (static_cast<uint8_t>(dstPtr) >= 8 ? 0x01 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dstPtr) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(slot));

                            // mov dstType, [rbp + slot + 8]
                            buf.emit8(0x48 | (static_cast<uint8_t>(dstType) >= 8 ? 0x01 : 0));
                            buf.emit8(0x8B); buf.emit8(0x85 | ((static_cast<uint8_t>(dstType) & 0x7) << 3));
                            buf.emit32(static_cast<uint32_t>(slot + 8));

                            JITValue result; 
                            result.valueReg = dstPtr; 
                            result.typeReg = dstType;

                            return result;
                        }

                        if (moduleName == "claw") {
                            jit_claw_source_dir = sourceDir;
                            CodeBuffer& buf = codegen.getCode();

                            if (memberName == "CrawlFile" || memberName == "CrawlString") {
                                if (node.children.empty()) {
                                    X64Reg dst = allocateReg();
                                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                                    emitMovImm64(buf, X64Reg::RDI, 0);
                                    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_alloc_array));
                                    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                    buf.emit8(0x48 | (dstHigh ? 0x01 : 0));
                                    buf.emit8(0x89); buf.emit8(0xC0 | (static_cast<uint8_t>(dst) & 0x7));
                                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                                    JITValue result;
                                    result.valueReg = dst;
                                    result.typeReg = allocateReg();
                                    emitMovImm64(buf, result.typeReg, 5); // Array
                                    return result;
                                }

                                JITValue argVal = compileExpr(ast, node.children[0]);
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                // Align Stack
                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                bool argHigh = static_cast<uint8_t>(argVal.valueReg) >= 8;
                                buf.emit8(0x48 | (argHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(argVal.valueReg) & 0x7) << 3) | 7); // RDI = argVal

                                if (memberName == "CrawlFile") {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_crawl_file));
                                } else {
                                    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(jit_claw_crawl_string));
                                }
                                buf.emit8(0xFF); buf.emit8(0xD0);

                                // Restore Stack
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(argVal.valueReg);
                                freeReg(argVal.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 5); // Array
                                return result;
                            }

                            if (memberName == "Select" || memberName == "SaveCSV" || memberName == "SaveJSON") {
                                if (node.children.size() < 2) {
                                    throw std::runtime_error("Unknown stdlib method '" + memberName + "' with invalid arguments on module 'claw'");
                                }
                                auto slots = evalArgsToSlots(node.children);
                                slots.resize(2);
                                uint64_t fnPtr = reinterpret_cast<uint64_t>(jit_claw_save_json);
                                int64_t retType = 1;
                                if (memberName == "Select") {
                                    fnPtr = reinterpret_cast<uint64_t>(jit_claw_select);
                                    retType = 5;
                                } else if (memberName == "SaveCSV") {
                                    fnPtr = reinterpret_cast<uint64_t>(jit_claw_save_csv);
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            }
                        }

                        if (moduleName == "time") {
                            CodeBuffer& buf = codegen.getCode();
                            if (memberName == "millis" || memberName == "Millis" ||
                                memberName == "nanos" || memberName == "Nanos" ||
                                memberName == "nano" || memberName == "Nano" ||
                                memberName == "micros" || memberName == "Micros" ||
                                memberName == "timestamp" || memberName == "Timestamp" ||
                                memberName == "clock" || memberName == "Clock") {
                                uint64_t fnPtr = 0;
                                int64_t retType = 0; // Int
                                if (memberName == "millis" || memberName == "Millis") fnPtr = reinterpret_cast<uint64_t>(jit_time_millis);
                                else if (memberName == "nanos" || memberName == "Nanos" || memberName == "nano" || memberName == "Nano") fnPtr = reinterpret_cast<uint64_t>(jit_time_nanos);
                                else if (memberName == "micros" || memberName == "Micros") fnPtr = reinterpret_cast<uint64_t>(jit_time_micros);
                                else if (memberName == "timestamp" || memberName == "Timestamp") fnPtr = reinterpret_cast<uint64_t>(jit_time_timestamp);
                                else if (memberName == "clock" || memberName == "Clock") { fnPtr = reinterpret_cast<uint64_t>(jit_time_clock); retType = 1; }
                                if (retType == 0 && !regInUse[static_cast<int>(X64Reg::RAX)]) {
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
                                        if (fnPtr == reinterpret_cast<uint64_t>(jit_time_nanos) &&
                                            compilingStandaloneFn && jit_tsc_timer_ready()) {
                                            buf.emit8(0x0F); buf.emit8(0x31);
                                            buf.emit8(0x48); buf.emit8(0xC1); buf.emit8(0xE2); buf.emit8(0x20);
                                            buf.emit8(0x48); buf.emit8(0x09); buf.emit8(0xD0);
                                            emitMovImm64(buf, X64Reg::RCX, g_jitTscMul);
                                            buf.emit8(0x48); buf.emit8(0xF7); buf.emit8(0xE1);
                                            buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xD0);
                                        } else {
                                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08);
                                            emitCallAddress(buf, fnPtr);
                                            buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08);
                                        }
                                        regInUse[static_cast<int>(X64Reg::RAX)] = true;
                                        regAllocOrder.push_back(X64Reg::RAX);
                                        X64Reg typeReg = allocateReg();
                                        emitXorReg(buf, typeReg);
                                        JITValue fastResult;
                                        fastResult.valueReg = X64Reg::RAX;
                                        fastResult.typeReg = typeReg;
                                        return fastResult;
                                    }
                                }
                                return emitNativeCall(fnPtr, {}, retType, false);
                            } else if (memberName == "sleep" || memberName == "Sleep") {
                                JITValue arg = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool valHigh = static_cast<uint8_t>(arg.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.valueReg) & 0x7) << 3) | 7);

                                bool typeHigh = static_cast<uint8_t>(arg.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.typeReg) & 0x7) << 3) | 6);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_time_sleep));

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);

                                JITValue result;
                                result.valueReg = allocateReg();
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.valueReg, 0);
                                emitMovImm64(buf, result.typeReg, 3); // Nil
                                return result;
                            } else if (memberName == "format" || memberName == "Format") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_format), slots, 4); // String
                            } else if (memberName == "parseIso8601" || memberName == "ParseIso8601" || memberName == "parseiso8601") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_parse_iso8601), slots, 0);
                            } else if (memberName == "formatIso8601" || memberName == "FormatIso8601" || memberName == "formatiso8601") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_format_iso8601), slots, 4);
                            } else if (memberName == "year" || memberName == "month" || memberName == "day" ||
                                       memberName == "hour" || memberName == "minute" || memberName == "second") {
                                int64_t partId = 0;
                                if (memberName == "month") partId = 1;
                                else if (memberName == "day") partId = 2;
                                else if (memberName == "hour") partId = 3;
                                else if (memberName == "minute") partId = 4;
                                else if (memberName == "second") partId = 5;
                                int32_t s = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(s));
                                buf.emit32(static_cast<uint32_t>(partId));
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_time_part), {s}, 0); // Int
                            }
                        }

                        if (moduleName == "math") {
                            CodeBuffer& buf = codegen.getCode();
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            double constVal = 0.0;
                            if (nevaarize::stdlib::math_arsenal::lookupConstant(lowerName, constVal)) {
                                uint64_t bits;
                                std::memcpy(&bits, &constVal, sizeof(bits));
                                JITValue result;
                                result.valueReg = allocateReg();
                                result.typeReg = allocateReg();
                                bool valHigh = static_cast<uint8_t>(result.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.valueReg) & 0x7));
                                buf.emit64(bits);
                                bool typeHigh = static_cast<uint8_t>(result.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x01 : 0));
                                buf.emit8(0xB8 + (static_cast<uint8_t>(result.typeReg) & 0x7));
                                buf.emit64(1); // Float
                                return result;
                            }
                            if (lowerName == "fma" || lowerName == "clamp" || lowerName == "lerp" ||
                                lowerName == "modpow" || lowerName == "diff") {
                                auto slots = evalTypedArgsToSlots(node.children, 3);
                                uint64_t fnPtr = 0;
                                int64_t retType = 1;
                                if (lowerName == "fma") fnPtr = reinterpret_cast<uint64_t>(jit_math_fma);
                                else if (lowerName == "clamp") fnPtr = reinterpret_cast<uint64_t>(jit_math_clamp);
                                else if (lowerName == "lerp") fnPtr = reinterpret_cast<uint64_t>(jit_math_lerp);
                                else if (lowerName == "modpow") { fnPtr = reinterpret_cast<uint64_t>(jit_math_modpow); retType = 0; }
                                else if (lowerName == "diff") fnPtr = reinterpret_cast<uint64_t>(jit_math_diff);
                                return emitNativeCall(fnPtr, slots, retType);
                            }
                            if (lowerName == "hypot" || lowerName == "copysign" || lowerName == "beta" ||
                                lowerName == "gcd" || lowerName == "lcm" || lowerName == "modinv" ||
                                lowerName == "perm" || lowerName == "comb") {
                                auto slots = evalTypedArgsToSlots(node.children, 2);
                                uint64_t fnPtr = 0;
                                int64_t retType = 1;
                                if (lowerName == "hypot") fnPtr = reinterpret_cast<uint64_t>(jit_math_hypot);
                                else if (lowerName == "copysign") fnPtr = reinterpret_cast<uint64_t>(jit_math_copysign);
                                else if (lowerName == "beta") fnPtr = reinterpret_cast<uint64_t>(jit_math_beta);
                                else if (lowerName == "gcd") { fnPtr = reinterpret_cast<uint64_t>(jit_math_gcd); retType = 0; }
                                else if (lowerName == "lcm") { fnPtr = reinterpret_cast<uint64_t>(jit_math_lcm); retType = 0; }
                                else if (lowerName == "modinv") { fnPtr = reinterpret_cast<uint64_t>(jit_math_modinv); retType = 0; }
                                else if (lowerName == "perm") { fnPtr = reinterpret_cast<uint64_t>(jit_math_perm); retType = 0; }
                                else if (lowerName == "comb") { fnPtr = reinterpret_cast<uint64_t>(jit_math_comb); retType = 0; }
                                return emitNativeCall(fnPtr, slots, retType);
                            }
                            if (lowerName == "isnan" || lowerName == "isinf" || lowerName == "isfinite" ||
                                lowerName == "isprime" || lowerName == "nextprime" || lowerName == "factorial" ||
                                lowerName == "popcnt" || lowerName == "clz" || lowerName == "ctz") {
                                auto slots = evalTypedArgsToSlots(node.children, 1);
                                uint64_t fnPtr = 0;
                                int64_t retType = 0;
                                if (lowerName == "isnan") { fnPtr = reinterpret_cast<uint64_t>(jit_math_isnan); retType = 2; }
                                else if (lowerName == "isinf") { fnPtr = reinterpret_cast<uint64_t>(jit_math_isinf); retType = 2; }
                                else if (lowerName == "isfinite") { fnPtr = reinterpret_cast<uint64_t>(jit_math_isfinite); retType = 2; }
                                else if (lowerName == "isprime") { fnPtr = reinterpret_cast<uint64_t>(jit_math_isprime); retType = 2; }
                                else if (lowerName == "nextprime") fnPtr = reinterpret_cast<uint64_t>(jit_math_nextprime);
                                else if (lowerName == "factorial") fnPtr = reinterpret_cast<uint64_t>(jit_math_factorial);
                                else if (lowerName == "popcnt") fnPtr = reinterpret_cast<uint64_t>(jit_math_popcnt);
                                else if (lowerName == "clz") fnPtr = reinterpret_cast<uint64_t>(jit_math_clz);
                                else if (lowerName == "ctz") fnPtr = reinterpret_cast<uint64_t>(jit_math_ctz);
                                return emitNativeCall(fnPtr, slots, retType);
                            }
                            if (lowerName == "sum" || lowerName == "mean" || lowerName == "variance" ||
                                lowerName == "stddev" || lowerName == "median" || lowerName == "norm" ||
                                lowerName == "normalize" || lowerName == "mattranspose" || lowerName == "det") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                uint64_t fnPtr = 0;
                                int64_t retType = 1;
                                if (lowerName == "sum") fnPtr = reinterpret_cast<uint64_t>(jit_math_sum);
                                else if (lowerName == "mean") fnPtr = reinterpret_cast<uint64_t>(jit_math_mean);
                                else if (lowerName == "variance") fnPtr = reinterpret_cast<uint64_t>(jit_math_variance);
                                else if (lowerName == "stddev") fnPtr = reinterpret_cast<uint64_t>(jit_math_stddev);
                                else if (lowerName == "median") fnPtr = reinterpret_cast<uint64_t>(jit_math_median);
                                else if (lowerName == "norm") fnPtr = reinterpret_cast<uint64_t>(jit_math_norm);
                                else if (lowerName == "normalize") { fnPtr = reinterpret_cast<uint64_t>(jit_math_normalize); retType = 5; }
                                else if (lowerName == "mattranspose") { fnPtr = reinterpret_cast<uint64_t>(jit_math_mattranspose); retType = 5; }
                                else if (lowerName == "det") fnPtr = reinterpret_cast<uint64_t>(jit_math_det);
                                return emitNativeCall(fnPtr, slots, retType);
                            }
                            if (lowerName == "covariance" || lowerName == "correlation" || lowerName == "dot" ||
                                lowerName == "cross" || lowerName == "matmul" || lowerName == "solve" ||
                                lowerName == "root" || lowerName == "fft" || lowerName == "ifft") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                slots.resize(2);
                                uint64_t fnPtr = 0;
                                int64_t retType = 1;
                                if (lowerName == "covariance") fnPtr = reinterpret_cast<uint64_t>(jit_math_covariance);
                                else if (lowerName == "correlation") fnPtr = reinterpret_cast<uint64_t>(jit_math_correlation);
                                else if (lowerName == "dot") fnPtr = reinterpret_cast<uint64_t>(jit_math_dot);
                                else if (lowerName == "cross") { fnPtr = reinterpret_cast<uint64_t>(jit_math_cross); retType = 5; }
                                else if (lowerName == "matmul") { fnPtr = reinterpret_cast<uint64_t>(jit_math_matmul); retType = 5; }
                                else if (lowerName == "solve") { fnPtr = reinterpret_cast<uint64_t>(jit_math_solve); retType = 5; }
                                else if (lowerName == "root") fnPtr = reinterpret_cast<uint64_t>(jit_math_root);
                                else if (lowerName == "fft") { fnPtr = reinterpret_cast<uint64_t>(jit_math_fft); retType = 6; }
                                else if (lowerName == "ifft") { fnPtr = reinterpret_cast<uint64_t>(jit_math_ifft); retType = 6; }
                                return emitNativeCall(fnPtr, slots, retType);
                            }
                            if (lowerName == "quantile") {
                                auto arrSlots = evalArgsToSlots(node.children.empty() ? std::vector<NodeIndex>{} : std::vector<NodeIndex>{node.children[0]});
                                while (arrSlots.size() < 1) padSlotZero(arrSlots);
                                auto qSlots = evalTypedArgsToSlots(node.children.size() > 1 ? std::vector<NodeIndex>{node.children[1]} : std::vector<NodeIndex>{}, 1);
                                arrSlots.insert(arrSlots.end(), qSlots.begin(), qSlots.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_math_quantile), arrSlots, 1);
                            }
                            if (lowerName == "integrate") {
                                auto arrSlots = evalArgsToSlots(node.children.empty() ? std::vector<NodeIndex>{} : std::vector<NodeIndex>{node.children[0]});
                                while (arrSlots.size() < 1) padSlotZero(arrSlots);
                                std::vector<NodeIndex> tail;
                                if (node.children.size() > 1) tail.push_back(node.children[1]);
                                if (node.children.size() > 2) tail.push_back(node.children[2]);
                                auto numSlots = evalTypedArgsToSlots(tail, 2);
                                arrSlots.insert(arrSlots.end(), numSlots.begin(), numSlots.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_math_integrate), arrSlots, 1);
                            }
                            if (lowerName == "seed") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                slots.resize(1);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_math_seed), slots, 0);
                            }
                            if (lowerName == "random") {
                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_math_random));

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 1); // Float
                                return result;
                            } else if (lowerName == "randomint") {
                                size_t nArgs = node.children.size();
                                auto slots = evalTypedArgsToSlots(node.children, 2);
                                padSlotImm(slots, static_cast<int32_t>(nArgs));
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_math_random_int), slots, 0); // Int
                            } else if (lowerName == "pow" || lowerName == "min" || lowerName == "max" || lowerName == "atan2") {
                                auto slots = evalTypedArgsToSlots(node.children, 2);
                                uint64_t fnPtr = 0;
                                if (lowerName == "pow") fnPtr = reinterpret_cast<uint64_t>(jit_math_pow);
                                else if (lowerName == "min") fnPtr = reinterpret_cast<uint64_t>(jit_math_min);
                                else if (lowerName == "max") fnPtr = reinterpret_cast<uint64_t>(jit_math_max);
                                else if (lowerName == "atan2") fnPtr = reinterpret_cast<uint64_t>(jit_math_atan2);
                                return emitNativeCall(fnPtr, slots, 1); // Float
                            } else {
                                JITValue arg = compileExpr(ast, node.children.empty() ? INVALID_NODE : node.children[0]);

                                bool isInlineScalar = (lowerName == "sqrt" || lowerName == "abs" ||
                                                       lowerName == "floor" || lowerName == "ceil" ||
                                                       lowerName == "trunc");
                                if (isInlineScalar && !node.children.empty()) {
                                    X64Reg vr = arg.valueReg;
                                    X64Reg tr = arg.typeReg;
                                    bool vHi = static_cast<uint8_t>(vr) >= 8;
                                    bool tHi = static_cast<uint8_t>(tr) >= 8;
                                    uint8_t vLo = static_cast<uint8_t>(vr) & 7;
                                    uint8_t tLo = static_cast<uint8_t>(tr) & 7;

                                    // if (type == 1) goto isFloat
                                    buf.emit8(0x48 | (tHi ? 0x01 : 0)); buf.emit8(0x83); buf.emit8(0xF8 | tLo); buf.emit8(0x01);
                                    buf.emit8(0x0F); buf.emit8(0x84);
                                    size_t jFloat = buf.getOffset(); buf.emit32(0);

                                    // if (type != 0) goto slowPath
                                    buf.emit8(0x48 | (tHi ? 0x01 : 0)); buf.emit8(0x83); buf.emit8(0xF8 | tLo); buf.emit8(0x00);
                                    buf.emit8(0x0F); buf.emit8(0x85);
                                    size_t jSlow = buf.getOffset(); buf.emit32(0);

                                    // isInt: cvtsi2sd xmm0, vr
                                    buf.emit8(0xF2); buf.emit8(0x48 | (vHi ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x2A); buf.emit8(0xC0 | vLo);
                                    buf.emit8(0xE9);
                                    size_t jDoOp = buf.getOffset(); buf.emit32(0);

                                    // isFloat: movq xmm0, vr
                                    size_t floatPos = buf.getOffset();
                                    buf.patch32(jFloat, static_cast<uint32_t>(floatPos - (jFloat + 4)));
                                    buf.emit8(0x66); buf.emit8(0x48 | (vHi ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x6E); buf.emit8(0xC0 | vLo);

                                    size_t opPos = buf.getOffset();
                                    buf.patch32(jDoOp, static_cast<uint32_t>(opPos - (jDoOp + 4)));

                                    if (lowerName == "sqrt") {
                                        buf.emit8(0xF2); buf.emit8(0x0F); buf.emit8(0x51); buf.emit8(0xC0); // sqrtsd xmm0, xmm0
                                        buf.emit8(0x66); buf.emit8(0x48 | (vHi ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x7E); buf.emit8(0xC0 | vLo);
                                    } else if (lowerName == "abs") {
                                        // movq vr, xmm0; mov tr, 0x7FFFFFFFFFFFFFFF; and vr, tr
                                        buf.emit8(0x66); buf.emit8(0x48 | (vHi ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x7E); buf.emit8(0xC0 | vLo);
                                        emitMovImm64(buf, tr, 0x7FFFFFFFFFFFFFFFULL);
                                        buf.emit8(0x48 | (tHi ? 0x04 : 0) | (vHi ? 0x01 : 0));
                                        buf.emit8(0x21);
                                        buf.emit8(0xC0 | (tLo << 3) | vLo);
                                    } else {
                                        uint8_t roundMode = (lowerName == "floor") ? 1 : (lowerName == "ceil") ? 2 : 3; // trunc = 3
                                        buf.emit8(0x66); buf.emit8(0x0F); buf.emit8(0x3A); buf.emit8(0x0B); buf.emit8(0xC0); buf.emit8(roundMode);
                                        buf.emit8(0x66); buf.emit8(0x48 | (vHi ? 0x01 : 0)); buf.emit8(0x0F); buf.emit8(0x7E); buf.emit8(0xC0 | vLo);
                                    }
                                    emitMovImm64(buf, tr, 1); // Float
                                    buf.emit8(0xE9);
                                    size_t jDone = buf.getOffset(); buf.emit32(0);

                                    // slowPath: fallback to C bridge for non-numeric error handling
                                    size_t slowPos = buf.getOffset();
                                    buf.patch32(jSlow, static_cast<uint32_t>(slowPos - (jSlow + 4)));
                                    uint64_t slowFn = 0;
                                    if (lowerName == "sqrt") slowFn = reinterpret_cast<uint64_t>(jit_math_sqrt);
                                    else if (lowerName == "abs") slowFn = reinterpret_cast<uint64_t>(jit_math_abs);
                                    else if (lowerName == "floor") slowFn = reinterpret_cast<uint64_t>(jit_math_floor);
                                    else if (lowerName == "ceil") slowFn = reinterpret_cast<uint64_t>(jit_math_ceil);
                                    else slowFn = reinterpret_cast<uint64_t>(jit_math_trunc);

                                    buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                    buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                    buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);
                                    // push vr; push tr; pop rsi; pop rdi (alias-free for any register pair)
                                    if (vHi) buf.emit8(0x41);
                                    buf.emit8(0x50 | vLo);
                                    if (tHi) buf.emit8(0x41);
                                    buf.emit8(0x50 | tLo);
                                    buf.emit8(0x5E); // pop rsi
                                    buf.emit8(0x5F); // pop rdi
                                    buf.emit8(0x53);
                                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3);
                                    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0);
                                    emitCallAddress(buf, slowFn);
                                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC);
                                    buf.emit8(0x5B);
                                    int32_t retSlot = allocateStackSlot();
                                    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85); buf.emit32(static_cast<uint32_t>(retSlot));
                                    buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                    buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                    buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);
                                    buf.emit8(0x48 | (vHi ? 0x04 : 0)); buf.emit8(0x8B); buf.emit8(0x85 | (vLo << 3)); buf.emit32(static_cast<uint32_t>(retSlot));
                                    emitMovImm64(buf, tr, 1);

                                    size_t donePos = buf.getOffset();
                                    buf.patch32(jDone, static_cast<uint32_t>(donePos - (jDone + 4)));
                                    return arg;
                                }

                                buf.emit8(0x50); buf.emit8(0x51); buf.emit8(0x52);
                                buf.emit8(0x41); buf.emit8(0x50); buf.emit8(0x41); buf.emit8(0x51);
                                buf.emit8(0x41); buf.emit8(0x52); buf.emit8(0x41); buf.emit8(0x53);

                                bool valHigh = static_cast<uint8_t>(arg.valueReg) >= 8;
                                buf.emit8(0x48 | (valHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.valueReg) & 0x7) << 3) | 7);

                                bool typeHigh = static_cast<uint8_t>(arg.typeReg) >= 8;
                                buf.emit8(0x48 | (typeHigh ? 0x04 : 0));
                                buf.emit8(0x89); buf.emit8(0xC0 | ((static_cast<uint8_t>(arg.typeReg) & 0x7) << 3) | 6);

                                uint64_t fnPtr = 0;
                                if (lowerName == "sqrt") fnPtr = reinterpret_cast<uint64_t>(jit_math_sqrt);
                                else if (lowerName == "abs") fnPtr = reinterpret_cast<uint64_t>(jit_math_abs);
                                else if (lowerName == "floor") fnPtr = reinterpret_cast<uint64_t>(jit_math_floor);
                                else if (lowerName == "ceil") fnPtr = reinterpret_cast<uint64_t>(jit_math_ceil);
                                else if (lowerName == "round") fnPtr = reinterpret_cast<uint64_t>(jit_math_round);
                                else if (lowerName == "sin") fnPtr = reinterpret_cast<uint64_t>(jit_math_sin);
                                else if (lowerName == "cos") fnPtr = reinterpret_cast<uint64_t>(jit_math_cos);
                                else if (lowerName == "tan") fnPtr = reinterpret_cast<uint64_t>(jit_math_tan);
                                else if (lowerName == "asin") fnPtr = reinterpret_cast<uint64_t>(jit_math_asin);
                                else if (lowerName == "acos") fnPtr = reinterpret_cast<uint64_t>(jit_math_acos);
                                else if (lowerName == "atan") fnPtr = reinterpret_cast<uint64_t>(jit_math_atan);
                                else if (lowerName == "log") fnPtr = reinterpret_cast<uint64_t>(jit_math_log);
                                else if (lowerName == "log10") fnPtr = reinterpret_cast<uint64_t>(jit_math_log10);
                                else if (lowerName == "exp") fnPtr = reinterpret_cast<uint64_t>(jit_math_exp);
                                else if (lowerName == "log2") fnPtr = reinterpret_cast<uint64_t>(jit_math_log2);
                                else if (lowerName == "exp2") fnPtr = reinterpret_cast<uint64_t>(jit_math_exp2);
                                else if (lowerName == "expm1") fnPtr = reinterpret_cast<uint64_t>(jit_math_expm1);
                                else if (lowerName == "log1p") fnPtr = reinterpret_cast<uint64_t>(jit_math_log1p);
                                else if (lowerName == "cbrt") fnPtr = reinterpret_cast<uint64_t>(jit_math_cbrt);
                                else if (lowerName == "trunc") fnPtr = reinterpret_cast<uint64_t>(jit_math_trunc);
                                else if (lowerName == "sign") fnPtr = reinterpret_cast<uint64_t>(jit_math_sign);
                                else if (lowerName == "sinh") fnPtr = reinterpret_cast<uint64_t>(jit_math_sinh);
                                else if (lowerName == "cosh") fnPtr = reinterpret_cast<uint64_t>(jit_math_cosh);
                                else if (lowerName == "tanh") fnPtr = reinterpret_cast<uint64_t>(jit_math_tanh);
                                else if (lowerName == "asinh") fnPtr = reinterpret_cast<uint64_t>(jit_math_asinh);
                                else if (lowerName == "acosh") fnPtr = reinterpret_cast<uint64_t>(jit_math_acosh);
                                else if (lowerName == "atanh") fnPtr = reinterpret_cast<uint64_t>(jit_math_atanh);
                                else if (lowerName == "erf") fnPtr = reinterpret_cast<uint64_t>(jit_math_erf);
                                else if (lowerName == "erfc") fnPtr = reinterpret_cast<uint64_t>(jit_math_erfc);
                                else if (lowerName == "gamma") fnPtr = reinterpret_cast<uint64_t>(jit_math_gamma);
                                else if (lowerName == "lgamma") fnPtr = reinterpret_cast<uint64_t>(jit_math_lgamma);
                                else throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'math'");

                                buf.emit8(0x53); // push rbx
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE3); // mov rbx, rsp
                                buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16

                                emitCallAddress(buf, fnPtr);

                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xDC); // mov rsp, rbx
                                buf.emit8(0x5B); // pop rbx

                                int32_t retSlot = allocateStackSlot();
                                buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                buf.emit8(0x41); buf.emit8(0x5B); buf.emit8(0x41); buf.emit8(0x5A);
                                buf.emit8(0x41); buf.emit8(0x59); buf.emit8(0x41); buf.emit8(0x58);
                                buf.emit8(0x5A); buf.emit8(0x59); buf.emit8(0x58);

                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);

                                X64Reg dst = allocateReg();
                                bool dstHigh = static_cast<uint8_t>(dst) >= 8;
                                buf.emit8(0x48 | (dstHigh ? 0x04 : 0));
                                buf.emit8(0x8B);
                                buf.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
                                buf.emit32(static_cast<uint32_t>(retSlot));

                                JITValue result;
                                result.valueReg = dst;
                                result.typeReg = allocateReg();
                                emitMovImm64(buf, result.typeReg, 1); // Float
                                return result;
                            }
                        }

                        if (moduleName == "io") {
                            jit_csv_source_dir = sourceDir;
                            if (memberName == "ReadFile" || memberName == "readFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_read_file), slots, 4);
                            }
                            if (memberName == "WriteFile" || memberName == "writeFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_write_file), slots, 0);
                            }
                            if (memberName == "AppendFile" || memberName == "appendFile") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_append_file), slots, 0);
                            }
                            if (memberName == "WriteFileAtomic" || memberName == "writeFileAtomic") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_write_file_atomic), slots, 0);
                            }
                            if (memberName == "FileExists" || memberName == "fileExists") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_fs_path_exists), slots, 0);
                            }
                            if (memberName == "ReadLine" || memberName == "readLine") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_read_line), slots, 4);
                            }
                            if (memberName == "ReadStdin" || memberName == "readStdin") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_read_stdin), slots, 4);
                            }
                            if (memberName == "Input" || memberName == "input") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_io_input), slots, 4);
                            }
                        }

                        if (moduleName == "system" || moduleName == "baremetal" || moduleName == "net" || moduleName == "lock") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (moduleName == "system") {
                                if (lowerName == "fileopen") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_open), 2, 0);
                                if (lowerName == "fileread") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_read), 2, 4);
                                if (lowerName == "filewrite") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_write), 2, 0);
                                if (lowerName == "fileseek") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_seek), 3, 0);
                                if (lowerName == "fileclose") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_close), 1, 0);
                                if (lowerName == "fileflush") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_flush), 1, 0);
                                if (lowerName == "filesize") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_size), 1, 0);
                                if (lowerName == "fileexists" || lowerName == "exists") return dispatch(reinterpret_cast<uint64_t>(jit_sys_file_exists), 1, 0);
                                if (lowerName == "isdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_is_dir), 1, 0);
                                if (lowerName == "isfile") return dispatch(reinterpret_cast<uint64_t>(jit_sys_is_file), 1, 0);
                                if (lowerName == "listdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_list_dir), 1, 5);
                                if (lowerName == "mkdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_mkdir), 1, 0);
                                if (lowerName == "mkdirall") return dispatch(reinterpret_cast<uint64_t>(jit_sys_mkdir_all), 1, 0);
                                if (lowerName == "remove") return dispatch(reinterpret_cast<uint64_t>(jit_sys_remove), 1, 0);
                                if (lowerName == "removeall") return dispatch(reinterpret_cast<uint64_t>(jit_sys_remove_all), 1, 0);
                                if (lowerName == "rename") return dispatch(reinterpret_cast<uint64_t>(jit_sys_rename), 2, 0);
                                if (lowerName == "cwd") return dispatch(reinterpret_cast<uint64_t>(jit_sys_cwd), 0, 4);
                                if (lowerName == "chdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_chdir), 1, 0);
                                if (lowerName == "join") return dispatch(reinterpret_cast<uint64_t>(jit_sys_path_join), 2, 4);
                                if (lowerName == "dirname") return dispatch(reinterpret_cast<uint64_t>(jit_sys_path_dirname), 1, 4);
                                if (lowerName == "basename") return dispatch(reinterpret_cast<uint64_t>(jit_sys_path_basename), 1, 4);
                                if (lowerName == "ext") return dispatch(reinterpret_cast<uint64_t>(jit_sys_path_ext), 1, 4);
                                if (lowerName == "normalize") return dispatch(reinterpret_cast<uint64_t>(jit_sys_path_normalize), 1, 4);
                                if (lowerName == "abs") return dispatch(reinterpret_cast<uint64_t>(jit_sys_path_abs), 1, 4);
                                if (lowerName == "copy") return dispatch(reinterpret_cast<uint64_t>(jit_sys_copy), 2, 0);
                                if (lowerName == "move") return dispatch(reinterpret_cast<uint64_t>(jit_sys_move), 2, 0);
                                if (lowerName == "tempdir") return dispatch(reinterpret_cast<uint64_t>(jit_sys_temp_dir), 0, 4);
                                if (lowerName == "tempfile") return dispatch(reinterpret_cast<uint64_t>(jit_sys_temp_file), 1, 4);
                                if (lowerName == "readlines") return dispatch(reinterpret_cast<uint64_t>(jit_sys_read_lines), 1, 5);
                                if (lowerName == "writeatomic") return dispatch(reinterpret_cast<uint64_t>(jit_sys_write_atomic), 2, 0);
                                if (lowerName == "walk") return dispatch(reinterpret_cast<uint64_t>(jit_sys_walk), 1, 5);
                                if (lowerName == "glob") return dispatch(reinterpret_cast<uint64_t>(jit_sys_glob), 1, 5);
                                if (lowerName == "parseargs") return dispatch(reinterpret_cast<uint64_t>(jit_sys_parse_args), 1, 6);
                                if (lowerName == "parsecommand") return dispatch(reinterpret_cast<uint64_t>(jit_sys_parse_command), 2, 6);
                                if (lowerName == "formathelp") return dispatch(reinterpret_cast<uint64_t>(jit_sys_format_help), 3, 4);
                                if (lowerName == "capture") return dispatch(reinterpret_cast<uint64_t>(jit_sys_capture), 3, 6);
                                if (lowerName == "args" || lowerName == "argv") return dispatch(reinterpret_cast<uint64_t>(jit_sys_args), 0, 5);
                                if (lowerName == "env" || lowerName == "getenv") return dispatch(reinterpret_cast<uint64_t>(jit_sys_env), 1, 4);
                                if (lowerName == "which") return dispatch(reinterpret_cast<uint64_t>(jit_sys_which), 1, 4);
                                if (lowerName == "setenv") return dispatch(reinterpret_cast<uint64_t>(jit_sys_set_env), 2, 0);
                                if (lowerName == "pid") return dispatch(reinterpret_cast<uint64_t>(jit_sys_pid), 0, 0);
                                if (lowerName == "waitsignal") return dispatch(reinterpret_cast<uint64_t>(jit_sys_wait_signal), 1, 0);
                                if (lowerName == "exit") return dispatch(reinterpret_cast<uint64_t>(jit_sys_exit), 1, 0);
                                if (lowerName == "runprocess") return dispatch(reinterpret_cast<uint64_t>(jit_sys_run_process), 4, 6);
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'system'");
                            }
                            if (moduleName == "baremetal") {
                                if (lowerName == "mmap") return dispatch(reinterpret_cast<uint64_t>(jit_bm_mmap), 2, 0);
                                if (lowerName == "munmap") return dispatch(reinterpret_cast<uint64_t>(jit_bm_munmap), 1, 0);
                                if (lowerName == "mprotect") return dispatch(reinterpret_cast<uint64_t>(jit_bm_mprotect), 2, 0);
                                if (lowerName == "mmapexec") return dispatch(reinterpret_cast<uint64_t>(jit_bm_mmap_exec), 1, 0);
                                if (lowerName == "protectrx") return dispatch(reinterpret_cast<uint64_t>(jit_bm_protect_rx), 1, 0);
                                if (lowerName == "protectrw") return dispatch(reinterpret_cast<uint64_t>(jit_bm_protect_rw), 1, 0);
                                if (lowerName == "munmapexec") return dispatch(reinterpret_cast<uint64_t>(jit_bm_munmap_exec), 1, 0);
                                if (lowerName == "callfn0") return dispatch(reinterpret_cast<uint64_t>(jit_bm_call_fn0), 1, 0);
                                if (lowerName == "callfn1") return dispatch(reinterpret_cast<uint64_t>(jit_bm_call_fn1), 2, 0);
                                if (lowerName == "callfn2") return dispatch(reinterpret_cast<uint64_t>(jit_bm_call_fn2), 3, 0);
                                if (lowerName == "callfn3") return dispatch(reinterpret_cast<uint64_t>(jit_bm_call_fn3), 4, 0);
                                if (lowerName == "callfn4") return dispatch(reinterpret_cast<uint64_t>(jit_bm_call_fn4), 5, 0);
                                if (lowerName == "madvise") return dispatch(reinterpret_cast<uint64_t>(jit_bm_madvise), 2, 0);
                                if (lowerName == "memfdcreate") return dispatch(reinterpret_cast<uint64_t>(jit_bm_memfd_create), 1, 0);
                                if (lowerName == "regionsize") return dispatch(reinterpret_cast<uint64_t>(jit_bm_region_size), 1, 0);
                                if (lowerName == "readbyte") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_byte), 2, 0);
                                if (lowerName == "writebyte") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_byte), 3, 0);
                                if (lowerName == "readi32") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_i32), 2, 0);
                                if (lowerName == "writei32") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_i32), 3, 0);
                                if (lowerName == "readu32") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_u32), 2, 0);
                                if (lowerName == "writeu32") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_u32), 3, 0);
                                if (lowerName == "readu64") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_u64), 2, 0);
                                if (lowerName == "writeu64") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_u64), 3, 0);
                                if (lowerName == "readf32") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_f32_bits), 2, 1);
                                if (lowerName == "writef32") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_f32_bits), 3, 0);
                                if (lowerName == "pagesize") return dispatch(reinterpret_cast<uint64_t>(jit_bm_page_size), 0, 0);
                                if (lowerName == "cpucount") return dispatch(reinterpret_cast<uint64_t>(jit_bm_cpu_count), 0, 0);
                                if (lowerName == "numanodes") return dispatch(reinterpret_cast<uint64_t>(jit_bm_numa_nodes), 0, 0);
                                if (lowerName == "getaffinity") return dispatch(reinterpret_cast<uint64_t>(jit_bm_get_affinity), 0, 5);
                                if (lowerName == "setaffinity") return dispatch(reinterpret_cast<uint64_t>(jit_bm_set_affinity), 1, 0);
                                if (lowerName == "monotonicns") return dispatch(reinterpret_cast<uint64_t>(jit_bm_monotonic_ns), 0, 0);
                                if (lowerName == "monotonicrawns") return dispatch(reinterpret_cast<uint64_t>(jit_bm_monotonic_raw_ns), 0, 0);
                                if (lowerName == "getrlimit") return dispatch(reinterpret_cast<uint64_t>(jit_bm_get_rlimit), 1, 6);
                                if (lowerName == "setrlimit") return dispatch(reinterpret_cast<uint64_t>(jit_bm_set_rlimit), 3, 0);
                                if (lowerName == "eventfd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_eventfd), 2, 0);
                                if (lowerName == "eventfdwrite") return dispatch(reinterpret_cast<uint64_t>(jit_bm_eventfd_write), 2, 0);
                                if (lowerName == "eventfdread") return dispatch(reinterpret_cast<uint64_t>(jit_bm_eventfd_read), 1, 0);
                                if (lowerName == "timerfd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_timerfd), 1, 0);
                                if (lowerName == "timerfddrain") return dispatch(reinterpret_cast<uint64_t>(jit_bm_timerfd_drain), 1, 0);
                                if (lowerName == "signalfd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_signalfd), 1, 0);
                                if (lowerName == "epollcreate") return dispatch(reinterpret_cast<uint64_t>(jit_bm_epoll_create), 0, 0);
                                if (lowerName == "epollctl") return dispatch(reinterpret_cast<uint64_t>(jit_bm_epoll_ctl), 4, 0);
                                if (lowerName == "epollwait") return dispatch(reinterpret_cast<uint64_t>(jit_bm_epoll_wait), 2, 5);
                                if (lowerName == "pipepair") return dispatch(reinterpret_cast<uint64_t>(jit_bm_pipe_pair), 0, 5);
                                if (lowerName == "writefd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_fd), 2, 0);
                                if (lowerName == "readfd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_fd), 2, 4);
                                if (lowerName == "sendfile") return dispatch(reinterpret_cast<uint64_t>(jit_bm_sendfile), 3, 0);
                                if (lowerName == "splice") return dispatch(reinterpret_cast<uint64_t>(jit_bm_splice), 3, 0);
                                if (lowerName == "closefd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_close_fd), 1, 0);
                                if (lowerName == "activeregions") return dispatch(reinterpret_cast<uint64_t>(jit_bm_active_regions), 0, 0);
                                if (lowerName == "activefds") return dispatch(reinterpret_cast<uint64_t>(jit_bm_active_fds), 0, 0);
                                if (lowerName == "readi64") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_i64), 2, 0);
                                if (lowerName == "writei64") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_i64), 3, 0);
                                if (lowerName == "readf64") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_f64_bits), 2, 1);
                                if (lowerName == "writef64") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_f64_bits), 3, 0);
                                if (lowerName == "zeroregion") return dispatch(reinterpret_cast<uint64_t>(jit_bm_zero_region), 1, 0);
                                if (lowerName == "fillregion") return dispatch(reinterpret_cast<uint64_t>(jit_bm_fill_region), 4, 0);
                                if (lowerName == "copyregion") return dispatch(reinterpret_cast<uint64_t>(jit_bm_copy_region), 5, 0);
                                if (lowerName == "writebytes") return dispatch(reinterpret_cast<uint64_t>(jit_bm_write_bytes), 3, 0);
                                if (lowerName == "readbytes") return dispatch(reinterpret_cast<uint64_t>(jit_bm_read_bytes), 3, 4);
                                if (lowerName == "cpucacheline") return dispatch(reinterpret_cast<uint64_t>(jit_bm_cpu_cache_line), 0, 0);
                                if (lowerName == "yieldcpu") return dispatch(reinterpret_cast<uint64_t>(jit_bm_yield_cpu), 0, 0);
                                if (lowerName == "realtimens") return dispatch(reinterpret_cast<uint64_t>(jit_bm_realtime_ns), 0, 0);
                                if (lowerName == "sleepns") return dispatch(reinterpret_cast<uint64_t>(jit_bm_sleep_ns), 1, 0);
                                if (lowerName == "lasterrno") return dispatch(reinterpret_cast<uint64_t>(jit_bm_last_errno), 0, 0);
                                if (lowerName == "errnoname") return dispatch(reinterpret_cast<uint64_t>(jit_bm_errno_name), 1, 4);
                                if (lowerName == "ftruncatefd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_ftruncate_fd), 2, 0);
                                if (lowerName == "lseekfd") return dispatch(reinterpret_cast<uint64_t>(jit_bm_lseek_fd), 3, 0);
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'baremetal'");
                            }
                            if (moduleName == "net") {
                                if (lowerName == "tcplisten" || lowerName == "listen") return dispatch(reinterpret_cast<uint64_t>(jit_net_tcp_listen), 2, 0);
                                if (lowerName == "tcpconnect" || lowerName == "connect") return dispatch(reinterpret_cast<uint64_t>(jit_net_tcp_connect), 2, 0);
                                if (lowerName == "tcpaccept" || lowerName == "accept") return dispatch(reinterpret_cast<uint64_t>(jit_net_tcp_accept), 1, 0);
                                if (lowerName == "unixlisten") return dispatch(reinterpret_cast<uint64_t>(jit_net_unix_listen), 1, 0);
                                if (lowerName == "unixconnect") return dispatch(reinterpret_cast<uint64_t>(jit_net_unix_connect), 1, 0);
                                if (lowerName == "unixaccept") return dispatch(reinterpret_cast<uint64_t>(jit_net_unix_accept), 1, 0);
                                if (lowerName == "send") return dispatch(reinterpret_cast<uint64_t>(jit_net_send), 2, 0);
                                if (lowerName == "recv") return dispatch(reinterpret_cast<uint64_t>(jit_net_recv), 2, 4);
                                if (lowerName == "close") return dispatch(reinterpret_cast<uint64_t>(jit_net_close), 1, 0);
                                if (lowerName == "localport") return dispatch(reinterpret_cast<uint64_t>(jit_net_local_port), 1, 0);
                                if (lowerName == "settimeout") return dispatch(reinterpret_cast<uint64_t>(jit_net_set_timeout), 2, 0);
                                if (lowerName == "udpbind") return dispatch(reinterpret_cast<uint64_t>(jit_net_udp_bind), 2, 0);
                                if (lowerName == "udpsendto") return dispatch(reinterpret_cast<uint64_t>(jit_net_udp_send_to), 4, 0);
                                if (lowerName == "udprecvfrom") return dispatch(reinterpret_cast<uint64_t>(jit_net_udp_recv_from), 2, 6);
                                throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'net'");
                            }
                            if (lowerName == "mutexcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_create), 0, 0);
                            if (lowerName == "mutexlock") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_lock), 1, 0);
                            if (lowerName == "mutexunlock") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_unlock), 1, 0);
                            if (lowerName == "mutexfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_free), 1, 0);
                            if (lowerName == "mutexislocked") return dispatch(reinterpret_cast<uint64_t>(jit_sync_mutex_is_locked), 1, 0);
                            if (lowerName == "semcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_create), 1, 0);
                            if (lowerName == "semwait") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_wait), 1, 0);
                            if (lowerName == "sempost") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_post), 1, 0);
                            if (lowerName == "semfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_sem_free), 1, 0);
                            if (lowerName == "channelcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_create), 1, 0);
                            if (lowerName == "channelsend") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_send), 2, 0);
                            if (lowerName == "channelrecv") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_recv), 1, 0);
                            if (lowerName == "channeltryrecv") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_try_recv), 1, 0);
                            if (lowerName == "channelclose") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_close), 1, 0);
                            if (lowerName == "channelfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_free), 1, 0);
                            if (lowerName == "channelsize") return dispatch(reinterpret_cast<uint64_t>(jit_sync_channel_size), 1, 0);
                            if (lowerName == "cancelcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_create), 0, 0);
                            if (lowerName == "cancel") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_set), 1, 0);
                            if (lowerName == "iscancelled" || lowerName == "isset") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_is_set), 1, 0);
                            if (lowerName == "cancelfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_cancel_free), 1, 0);
                            if (lowerName == "atomiccreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_create), 1, 0);
                            if (lowerName == "atomicadd") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_add), 2, 0);
                            if (lowerName == "atomicget") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_get), 1, 0);
                            if (lowerName == "atomicset") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_set), 2, 0);
                            if (lowerName == "atomiccas") return dispatch(reinterpret_cast<uint64_t>(jit_sync_atomic_cas), 3, 0);
                            if (lowerName == "rwlockcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_create), 0, 0);
                            if (lowerName == "rwlocklockread") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_lock_read), 1, 0);
                            if (lowerName == "rwlocklockwrite") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_lock_write), 1, 0);
                            if (lowerName == "rwlockunlockread") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_unlock_read), 1, 0);
                            if (lowerName == "rwlockunlockwrite") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_unlock_write), 1, 0);
                            if (lowerName == "rwlockfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_free), 1, 0);
                            if (lowerName == "rwlockislocked") return dispatch(reinterpret_cast<uint64_t>(jit_sync_rwlock_is_locked), 1, 0);
                            if (lowerName == "waitgroupcreate") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_create), 0, 0);
                            if (lowerName == "waitgroupadd") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_add), 2, 0);
                            if (lowerName == "waitgroupdone") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_done), 1, 0);
                            if (lowerName == "waitgroupwait") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_wait), 1, 0);
                            if (lowerName == "waitgroupcount") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_count), 1, 0);
                            if (lowerName == "waitgroupfree") return dispatch(reinterpret_cast<uint64_t>(jit_sync_waitgroup_free), 1, 0);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'lock'");
                        }

                        if (moduleName == "orchestrator") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (lowerName == "create") return dispatch(reinterpret_cast<uint64_t>(jit_orch_create), 2, 0);
                            if (lowerName == "setcwd") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_cwd), 2, 0);
                            if (lowerName == "setenv") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_env), 3, 0);
                            if (lowerName == "setcapabilities") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_capabilities), 2, 0);
                            if (lowerName == "settimeout") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_timeout), 2, 0);
                            if (lowerName == "setmaxoutputbytes") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_max_output), 2, 0);
                            if (lowerName == "setcanceltoken") return dispatch(reinterpret_cast<uint64_t>(jit_orch_set_cancel_token), 2, 0);
                            if (lowerName == "start") return dispatch(reinterpret_cast<uint64_t>(jit_orch_start), 1, 0);
                            if (lowerName == "status") return dispatch(reinterpret_cast<uint64_t>(jit_orch_status), 1, 6);
                            if (lowerName == "wait") return dispatch(reinterpret_cast<uint64_t>(jit_orch_wait), 2, 6);
                            if (lowerName == "readstdout") return dispatch(reinterpret_cast<uint64_t>(jit_orch_read_stdout), 2, 4);
                            if (lowerName == "readstderr") return dispatch(reinterpret_cast<uint64_t>(jit_orch_read_stderr), 2, 4);
                            if (lowerName == "writestdin") return dispatch(reinterpret_cast<uint64_t>(jit_orch_write_stdin), 2, 0);
                            if (lowerName == "closestdin") return dispatch(reinterpret_cast<uint64_t>(jit_orch_close_stdin), 1, 0);
                            if (lowerName == "signal") return dispatch(reinterpret_cast<uint64_t>(jit_orch_signal), 2, 0);
                            if (lowerName == "cancel") return dispatch(reinterpret_cast<uint64_t>(jit_orch_cancel), 2, 6);
                            if (lowerName == "close") return dispatch(reinterpret_cast<uint64_t>(jit_orch_close), 1, 0);
                            if (lowerName == "activecount") return dispatch(reinterpret_cast<uint64_t>(jit_orch_active_count), 0, 0);
                            if (lowerName == "health") return dispatch(reinterpret_cast<uint64_t>(jit_orch_health), 0, 6);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'orchestrator'");
                        }

