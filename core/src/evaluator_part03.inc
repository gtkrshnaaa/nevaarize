    if (moduleName == "net") {
        auto& runtime = nevaarize::stdlib::NetRuntime::instance();
        if (lowerMethod == "tcplisten" || lowerMethod == "listen") return Value::fromInt(runtime.tcpListen(argString(0), argInt(1)));
        if (lowerMethod == "tcpconnect" || lowerMethod == "connect") return Value::fromInt(runtime.tcpConnect(argString(0), argInt(1)));
        if (lowerMethod == "tcpaccept" || lowerMethod == "accept") return Value::fromInt(runtime.tcpAccept(argInt(0)));
        if (lowerMethod == "unixlisten") return Value::fromInt(runtime.unixListen(argString(0)));
        if (lowerMethod == "unixconnect") return Value::fromInt(runtime.unixConnect(argString(0)));
        if (lowerMethod == "unixaccept") return Value::fromInt(runtime.unixAccept(argInt(0)));
        if (lowerMethod == "send") return Value::fromInt(runtime.sendData(argInt(0), argString(1)));
        if (lowerMethod == "recv") return Value::fromString(runtime.recvData(argInt(0), argInt(1)));
        if (lowerMethod == "close") return Value::fromInt(runtime.closeSocket(argInt(0)));
        if (lowerMethod == "localport") return Value::fromInt(runtime.localPort(argInt(0)));
        if (lowerMethod == "settimeout") return Value::fromInt(runtime.setTimeout(argInt(0), argInt(1)));
        if (lowerMethod == "udpbind") return Value::fromInt(runtime.udpBind(argString(0), argInt(1)));
        if (lowerMethod == "udpsendto") return Value::fromInt(runtime.udpSendTo(argInt(0), argString(1), argInt(2), argString(3)));
        if (lowerMethod == "udprecvfrom") {
            auto packet = runtime.udpRecvFrom(argInt(0), argInt(1));
            auto map = makeValueMap();
            map->entries[Value::fromString("data")] = Value::fromString(packet.data);
            map->entries[Value::fromString("host")] = Value::fromString(packet.host);
            map->entries[Value::fromString("port")] = Value::fromInt(packet.port);
            return Value::fromMap(std::move(map));
        }
        throw RuntimeError("Unknown net method: " + method);
    }

    if (moduleName == "websocket") {
        if (lowerMethod == "client" || lowerMethod == "connect") return Value::fromInt(nevaarize::stdlib::wsClientConnect(argString(0), argInt(1), argString(2), argInt(3)));
        if (lowerMethod == "listen") return Value::fromInt(nevaarize::stdlib::wsListen(argInt(0), argString(1), argInt(2)));
        if (lowerMethod == "accept") return Value::fromInt(nevaarize::stdlib::wsAccept(argInt(0)));
        if (lowerMethod == "send") return Value::fromInt(nevaarize::stdlib::wsSend(argInt(0), argString(1), 1));
        if (lowerMethod == "sendbinary") return Value::fromInt(nevaarize::stdlib::wsSend(argInt(0), argString(1), 2));
        if (lowerMethod == "recv") return Value::fromString(nevaarize::stdlib::wsRecv(argInt(0), argInt(1)));
        if (lowerMethod == "ping") return Value::fromInt(nevaarize::stdlib::wsPing(argInt(0), argString(1)));
        if (lowerMethod == "close") return Value::fromInt(nevaarize::stdlib::wsClose(argInt(0), argInt(1), argString(2)));
        if (lowerMethod == "closehandle") return Value::fromInt(nevaarize::stdlib::wsCloseHandle(argInt(0)));
        if (lowerMethod == "lastopcode") return Value::fromInt(nevaarize::stdlib::wsLastOpcode(argInt(0)));
        if (lowerMethod == "lasterror") return Value::fromString(nevaarize::stdlib::wsLastError());
        throw RuntimeError("Unknown websocket method: " + method);
    }

    if (moduleName == "lock") {
        auto& runtime = nevaarize::stdlib::SyncRuntime::instance();
        if (lowerMethod == "mutexcreate") return Value::fromInt(runtime.mutexCreate());
        if (lowerMethod == "mutexlock") return Value::fromInt(runtime.mutexLock(argInt(0)));
        if (lowerMethod == "mutexunlock") return Value::fromInt(runtime.mutexUnlock(argInt(0)));
        if (lowerMethod == "mutexfree") return Value::fromInt(runtime.mutexFree(argInt(0)));
        if (lowerMethod == "mutexislocked") return Value::fromInt(runtime.mutexIsLocked(argInt(0)));
        if (lowerMethod == "semcreate") return Value::fromInt(runtime.semCreate(argInt(0)));
        if (lowerMethod == "semwait") return Value::fromInt(runtime.semWait(argInt(0)));
        if (lowerMethod == "sempost") return Value::fromInt(runtime.semPost(argInt(0)));
        if (lowerMethod == "semfree") return Value::fromInt(runtime.semFree(argInt(0)));
        if (lowerMethod == "channelcreate") return Value::fromInt(runtime.channelCreate(argInt(0)));
        if (lowerMethod == "channelsend") return Value::fromInt(runtime.channelSend(argInt(0), argInt(1)));
        if (lowerMethod == "channelrecv") {
            auto result = runtime.channelRecv(argInt(0), true);
            return Value::fromInt(result.first ? result.second : 0);
        }
        if (lowerMethod == "channeltryrecv") {
            auto result = runtime.channelRecv(argInt(0), false);
            return Value::fromInt(result.first ? result.second : -1);
        }
        if (lowerMethod == "channelclose") return Value::fromInt(runtime.channelClose(argInt(0)));
        if (lowerMethod == "channelfree") return Value::fromInt(runtime.channelFree(argInt(0)));
        if (lowerMethod == "channelsize") return Value::fromInt(runtime.channelSize(argInt(0)));
        if (lowerMethod == "cancelcreate") return Value::fromInt(runtime.cancelCreate());
        if (lowerMethod == "cancel") return Value::fromInt(runtime.cancelSet(argInt(0)));
        if (lowerMethod == "iscancelled" || lowerMethod == "isset") return Value::fromInt(runtime.cancelIsSet(argInt(0)));
        if (lowerMethod == "cancelfree") return Value::fromInt(runtime.cancelFree(argInt(0)));
        if (lowerMethod == "atomiccreate") return Value::fromInt(runtime.atomicCreate(argInt(0)));
        if (lowerMethod == "atomicadd") return Value::fromInt(runtime.atomicAdd(argInt(0), argInt(1)));
        if (lowerMethod == "atomicget") return Value::fromInt(runtime.atomicGet(argInt(0)));
        if (lowerMethod == "atomicset") return Value::fromInt(runtime.atomicSet(argInt(0), argInt(1)));
        if (lowerMethod == "atomiccas") return Value::fromInt(runtime.atomicCompareSwap(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "rwlockcreate") return Value::fromInt(runtime.rwlockCreate());
        if (lowerMethod == "rwlocklockread") return Value::fromInt(runtime.rwlockLockRead(argInt(0)));
        if (lowerMethod == "rwlocklockwrite") return Value::fromInt(runtime.rwlockLockWrite(argInt(0)));
        if (lowerMethod == "rwlockunlockread") return Value::fromInt(runtime.rwlockUnlockRead(argInt(0)));
        if (lowerMethod == "rwlockunlockwrite") return Value::fromInt(runtime.rwlockUnlockWrite(argInt(0)));
        if (lowerMethod == "rwlockfree") return Value::fromInt(runtime.rwlockFree(argInt(0)));
        if (lowerMethod == "rwlockislocked") return Value::fromInt(runtime.rwlockIsLocked(argInt(0)));
        if (lowerMethod == "waitgroupcreate") return Value::fromInt(runtime.waitGroupCreate());
        if (lowerMethod == "waitgroupadd") return Value::fromInt(runtime.waitGroupAdd(argInt(0), argInt(1)));
        if (lowerMethod == "waitgroupdone") return Value::fromInt(runtime.waitGroupDone(argInt(0)));
        if (lowerMethod == "waitgroupwait") return Value::fromInt(runtime.waitGroupWait(argInt(0)));
        if (lowerMethod == "waitgroupcount") return Value::fromInt(runtime.waitGroupCount(argInt(0)));
        if (lowerMethod == "waitgroupfree") return Value::fromInt(runtime.waitGroupFree(argInt(0)));
        throw RuntimeError("Unknown sync method: " + method);
    }

    if (moduleName == "orchestrator") {
        auto& runtime = nevaarize::stdlib::OrchestratorRuntime::instance();
        auto statusToValue = [&](const nevaarize::stdlib::OrchestratorStatus& st) -> Value {
            auto map = makeValueMap();
            map->entries[Value::fromString("handle")] = Value::fromInt(st.handle);
            map->entries[Value::fromString("state")] = Value::fromString(st.state);
            map->entries[Value::fromString("finished")] = Value::fromBool(st.finished);
            map->entries[Value::fromString("running")] = Value::fromBool(st.running);
            map->entries[Value::fromString("pid")] = Value::fromInt(st.pid);
            map->entries[Value::fromString("exitCode")] = Value::fromInt(st.exitCode);
            map->entries[Value::fromString("signal")] = Value::fromInt(st.signal);
            map->entries[Value::fromString("timedOut")] = Value::fromBool(st.timedOut);
            map->entries[Value::fromString("cancelled")] = Value::fromBool(st.cancelled);
            map->entries[Value::fromString("outputTruncated")] = Value::fromBool(st.outputTruncated);
            map->entries[Value::fromString("outputDroppedBytes")] = Value::fromInt(st.outputDroppedBytes);
            map->entries[Value::fromString("stdoutBytes")] = Value::fromInt(st.stdoutBytes);
            map->entries[Value::fromString("stderrBytes")] = Value::fromInt(st.stderrBytes);
            map->entries[Value::fromString("stdoutBuffered")] = Value::fromInt(st.stdoutBuffered);
            map->entries[Value::fromString("stderrBuffered")] = Value::fromInt(st.stderrBuffered);
            map->entries[Value::fromString("elapsedMs")] = Value::fromInt(st.elapsedMs);
            map->entries[Value::fromString("error")] = Value::fromString(st.error);
            return Value::fromMap(std::move(map));
        };
        auto healthToValue = [&](const nevaarize::stdlib::OrchestratorHealth& health) -> Value {
            auto map = makeValueMap();
            map->entries[Value::fromString("healthy")] = Value::fromBool(health.healthy);
            map->entries[Value::fromString("activeJobs")] = Value::fromInt(health.activeJobs);
            map->entries[Value::fromString("runningJobs")] = Value::fromInt(health.runningJobs);
            map->entries[Value::fromString("openJobs")] = Value::fromInt(health.openJobs);
            map->entries[Value::fromString("maxJobs")] = Value::fromInt(health.maxJobs);
            map->entries[Value::fromString("maxOutputBytes")] = Value::fromInt(health.maxOutputBytes);
            map->entries[Value::fromString("defaultTimeoutMs")] = Value::fromInt(health.defaultTimeoutMs);
            map->entries[Value::fromString("shutdownGraceMs")] = Value::fromInt(health.shutdownGraceMs);
            map->entries[Value::fromString("totalStarted")] = Value::fromInt(health.totalStarted);
            map->entries[Value::fromString("totalFinished")] = Value::fromInt(health.totalFinished);
            map->entries[Value::fromString("totalTimedOut")] = Value::fromInt(health.totalTimedOut);
            map->entries[Value::fromString("totalCancelled")] = Value::fromInt(health.totalCancelled);
            map->entries[Value::fromString("droppedOutputBytes")] = Value::fromInt(health.droppedOutputBytes);
            return Value::fromMap(std::move(map));
        };
        if (lowerMethod == "create") {
            std::vector<std::string> processArgs;
            if (args.size() > 1 && args[1].isArray() && args[1].arrayVal) {
                for (const auto& item : *args[1].arrayVal) {
                    if (item.isString() && item.stringVal) processArgs.push_back(*item.stringVal);
                }
            }
            return Value::fromInt(runtime.create(argString(0), processArgs));
        }
        if (lowerMethod == "setcwd") return Value::fromInt(runtime.setCwd(argInt(0), argString(1)));
        if (lowerMethod == "setenv") return Value::fromInt(runtime.setEnv(argInt(0), argString(1), argString(2)));
        if (lowerMethod == "setcapabilities") return Value::fromInt(runtime.setCapabilities(argInt(0), argInt(1)));
        if (lowerMethod == "settimeout") return Value::fromInt(runtime.setTimeout(argInt(0), argInt(1)));
        if (lowerMethod == "setmaxoutputbytes") return Value::fromInt(runtime.setMaxOutputBytes(argInt(0), argInt(1)));
        if (lowerMethod == "setcanceltoken") return Value::fromInt(runtime.setCancelToken(argInt(0), argInt(1)));
        if (lowerMethod == "start") return Value::fromInt(runtime.start(argInt(0)));
        if (lowerMethod == "status") return statusToValue(runtime.status(argInt(0)));
        if (lowerMethod == "wait") return statusToValue(runtime.wait(argInt(0), argInt(1)));
        if (lowerMethod == "readstdout") return Value::fromString(runtime.readStdout(argInt(0), argInt(1)));
        if (lowerMethod == "readstderr") return Value::fromString(runtime.readStderr(argInt(0), argInt(1)));
        if (lowerMethod == "writestdin") return Value::fromInt(runtime.writeStdin(argInt(0), argString(1)));
        if (lowerMethod == "closestdin") return Value::fromInt(runtime.closeStdin(argInt(0)));
        if (lowerMethod == "signal") return Value::fromInt(runtime.signal(argInt(0), argInt(1)));
        if (lowerMethod == "cancel") return statusToValue(runtime.cancel(argInt(0), argInt(1)));
        if (lowerMethod == "close") return Value::fromInt(runtime.close(argInt(0)));
        if (lowerMethod == "activecount") return Value::fromInt(runtime.activeCount());
        if (lowerMethod == "health") return healthToValue(runtime.health());
        throw RuntimeError("Unknown orchestrator method: " + method);
    }

    if (moduleName == "buffer") {
        auto& buffers = nevaarize::stdlib::BufferManager::instance();
        if (lowerMethod == "create") return Value::fromInt(buffers.create(argInt(0)));
        if (lowerMethod == "free") return Value::fromInt(buffers.release(argInt(0)));
        if (lowerMethod == "clear") return Value::fromInt(buffers.clear(argInt(0)));
        if (lowerMethod == "reserve") return Value::fromInt(buffers.reserve(argInt(0), argInt(1)));
        if (lowerMethod == "append") {
            if (args.size() < 2 || !args[1].isString() || !args[1].stringVal) return Value::fromInt(-1);
            return Value::fromInt(buffers.appendBytes(argInt(0), args[1].stringVal->data(), args[1].stringVal->size()));
        }
        if (lowerMethod == "appendint") {
            std::string text = nevaarize::formatDecimal(argInt(1));
            return Value::fromInt(buffers.appendBytes(argInt(0), text.data(), text.size()));
        }
        if (lowerMethod == "appendchar") return Value::fromInt(buffers.appendChar(argInt(0), argInt(1)));
        if (lowerMethod == "appendline") return Value::fromInt(buffers.appendLine(argInt(0)));
        if (lowerMethod == "appendspaces") return Value::fromInt(buffers.appendSpaces(argInt(0), argInt(1)));
        if (lowerMethod == "length") return Value::fromInt(buffers.length(argInt(0)));
        if (lowerMethod == "capacity") return Value::fromInt(buffers.capacity(argInt(0)));
        if (lowerMethod == "getbyte") return Value::fromInt(buffers.getByte(argInt(0), argInt(1)));
        if (lowerMethod == "tostring") {
            std::string out;
            if (!buffers.copyToString(argInt(0), out)) return Value::fromString("");
            return Value::fromString(std::move(out));
        }
        if (lowerMethod == "activecount") return Value::fromInt(buffers.activeCount());
        throw RuntimeError("Unknown buffer method: " + method);
    }

    if (moduleName == "harness") {
        auto& harness = nevaarize::stdlib::HarnessRuntime::instance();
        if (lowerMethod == "readline") {
            std::string line;
            if (!harness.readLine(line)) return Value::fromString("");
            return Value::fromString(std::move(line));
        }
        if (lowerMethod == "eof") return Value::fromInt(harness.eof() ? 1 : 0);
        if (lowerMethod == "lastlinetruncated") return Value::fromInt(harness.lastLineTruncated() ? 1 : 0);
        if (lowerMethod == "writeline") { std::string data = argString(0); return Value::fromInt(harness.writeLine(data.data(), data.size())); }
        if (lowerMethod == "write") { std::string data = argString(0); return Value::fromInt(harness.writeRaw(data.data(), data.size())); }
        if (lowerMethod == "flush") return Value::fromInt(harness.flushStreams());
        if (lowerMethod == "log") { std::string data = argString(0); return Value::fromInt(harness.logLine(data.data(), data.size())); }
        if (lowerMethod == "logevent") {
            std::string fieldsJson = "{}";
            if (args.size() > 2 && !args[2].isNil()) fieldsJson = evaluatorJsonStringify(args[2]);
            return Value::fromInt(harness.logEvent(argString(0), argString(1), fieldsJson));
        }
        if (lowerMethod == "metricadd") return Value::fromInt(harness.metricAdd(argString(0), argInt(1)));
        if (lowerMethod == "metricset") return Value::fromInt(harness.metricSet(argString(0), argInt(1)));
        if (lowerMethod == "metricget") return Value::fromInt(harness.metricGet(argString(0)));
        if (lowerMethod == "metricrender") return Value::fromString(harness.metricRender());
        if (lowerMethod == "metricreset") return Value::fromInt(harness.metricReset());
        if (lowerMethod == "tracestart") return Value::fromString(harness.traceStart(argString(0)));
        if (lowerMethod == "traceend") return Value::fromInt(harness.traceEnd(argString(0), argString(1)));
        if (lowerMethod == "traceparent") return Value::fromInt(harness.traceParent(argString(0)));
        if (lowerMethod == "tracecurrent") return Value::fromString(harness.traceCurrent());
        if (lowerMethod == "tracerender") return Value::fromString(harness.traceRender());
        if (lowerMethod == "tracereset") return Value::fromInt(harness.traceReset());
        if (lowerMethod == "bytesread") return Value::fromInt(harness.bytesRead());
        if (lowerMethod == "byteswritten") return Value::fromInt(harness.bytesWritten());
        if (lowerMethod == "linesread") return Value::fromInt(harness.linesRead());
        if (lowerMethod == "resetmetrics") return Value::fromInt(harness.resetMetrics());
        if (lowerMethod == "listenunix") return Value::fromInt(harness.listenUnix(argString(0)));
        if (lowerMethod == "acceptunix") return Value::fromInt(harness.acceptUnix());
        if (lowerMethod == "closeunix") return Value::fromInt(harness.closeUnix());
        if (lowerMethod == "env") return Value::fromString(harness.env(argString(0)));
        if (lowerMethod == "setcapabilities") return Value::fromInt(harness.setCapabilities(argInt(0)));
        if (lowerMethod == "capabilities") return Value::fromInt(harness.capabilities());
        if (lowerMethod == "jobopen") return Value::fromInt(harness.jobOpen(argString(0)));
        if (lowerMethod == "jobclose") return Value::fromInt(harness.jobClose(argString(0)));
        if (lowerMethod == "jobcancel") return Value::fromInt(harness.jobCancel(argString(0)));
        if (lowerMethod == "jobiscancelled") return Value::fromInt(harness.jobIsCancelled(argString(0)));
        if (lowerMethod == "jobactivecount") return Value::fromInt(harness.jobActiveCount());
        if (lowerMethod == "setmaxjobs") return Value::fromInt(harness.setMaxJobs(argInt(0)));
        if (lowerMethod == "sessionopen") return Value::fromInt(harness.sessionOpen(argString(0)));
        if (lowerMethod == "sessionclose") return Value::fromInt(harness.sessionClose(argString(0)));
        if (lowerMethod == "sessionexists") return Value::fromInt(harness.sessionExists(argString(0)));
        if (lowerMethod == "sessioncount") return Value::fromInt(harness.sessionCount());
        if (lowerMethod == "jobstoreinit") {
            return Value::fromInt(nevaarize::stdlib::JobStore::instance().init(argString(0)));
        }
        if (lowerMethod == "jobstoresubmit") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().submit(
                argString(0), argString(1), argInt(2)));
        }
        if (lowerMethod == "jobstoreget") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().get(argString(0)));
        }
        if (lowerMethod == "jobstorelist") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().list(
                argInt(0), argInt(1)));
        }
        if (lowerMethod == "jobstorecancel") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().cancel(
                argString(0), argInt(1)));
        }
        if (lowerMethod == "jobstorehealth") {
            return Value::fromString(nevaarize::stdlib::JobStore::instance().health());
        }
        if (lowerMethod == "runworker") {
            auto result = harness.runWorker(argString(0), argString(1), argInt(2));
            auto map = makeValueMap();
            map->entries[Value::fromString("exitCode")] = Value::fromInt(result.exitCode);
            map->entries[Value::fromString("timedOut")] = Value::fromBool(result.timedOut);
            map->entries[Value::fromString("stdout")] = Value::fromString(result.stdoutText);
            map->entries[Value::fromString("stderr")] = Value::fromString(result.stderrText);
            return Value::fromMap(std::move(map));
        }
        throw RuntimeError("Unknown harness method: " + method);
    }

    if (moduleName == "task") {
        if (lowerMethod == "await") return args.empty() ? Value::nil() : args[0];
        if (lowerMethod == "spawn" || lowerMethod == "isTask" || lowerMethod == "istask") {
            if (lowerMethod == "spawn" && !args.empty() && args[0].isFunction() && args[0].funcVal) {
                std::vector<Value> callArgs(args.begin() + 1, args.end());
                return invokeFunction(*args[0].funcVal, callArgs);
            }
            if (lowerMethod == "spawn" && !args.empty() && args[0].isNative() && args[0].nativeVal) {
                std::vector<Value> callArgs(args.begin() + 1, args.end());
                return (*args[0].nativeVal)(*this, callArgs);
            }
            return Value::fromInt(lowerMethod == "spawn" ? 0 : 0);
        }
        if (lowerMethod == "status") return Value::fromString("ready");
        if (lowerMethod == "free") return Value::fromInt(0);
    }

    static const std::unordered_map<std::string, std::unordered_map<std::string, NativeFunction>> libraries = []() {
        std::unordered_map<std::string, std::unordered_map<std::string, NativeFunction>> result;
        result["io"] = nevaarize::stdlib::getIOLibrary();
        result["math"] = nevaarize::stdlib::getMathLibrary();
        result["time"] = nevaarize::stdlib::getTimeLibrary();
        result["string"] = nevaarize::stdlib::getStringLibrary();
        result["json"] = nevaarize::stdlib::getJSONLibrary();
        result["csv"] = nevaarize::stdlib::getCSVLibrary();
        result["claw"] = nevaarize::stdlib::getClawLibrary();
        result["ai"] = nevaarize::stdlib::getAILibrary();
        return result;
    }();
    auto moduleIt = libraries.find(moduleName);
    if (moduleIt != libraries.end()) {
        auto fnIt = moduleIt->second.find(method);
        if (fnIt == moduleIt->second.end()) {
            std::string lowered = evaluatorLower(method);
            for (const auto& [name, fn] : moduleIt->second) {
                if (evaluatorLower(name) == lowered) { fnIt = moduleIt->second.find(name); break; }
            }
        }
        if (fnIt != moduleIt->second.end()) {
            return fnIt->second(*this, args);
        }
    }
    if (moduleName == "io" || moduleName == "time" || moduleName == "math") {
        throw RuntimeError("Unsupported method in reference evaluator: " + moduleName + "." + method);
    }
    throw RuntimeError("Unknown stdlib method '" + method + "' on module '" + moduleName + "'");
}

Value Evaluator::evalCall(const AST& ast, const ASTNode& node, const std::shared_ptr<Environment>& env) {
    updateLocation(ast, node);
    if (node.left == INVALID_NODE) {
        throw RuntimeError("Invalid call expression with missing callee");
    }
    const ASTNode& callee = ast.get(node.left);

    if (callee.type == NodeType::MEMBER_ACCESS) {
        if (callee.left != INVALID_NODE) {
            const ASTNode& receiver = ast.get(callee.left);
            if (receiver.type == NodeType::IDENTIFIER) {
                auto aliasIt = stdlibAliases.find(receiver.name);
                if (aliasIt != stdlibAliases.end()) {
                    return evalStdlibCall(ast, node, aliasIt->second, callee.name, env);
                }
                if (receiver.name == "simd") {
                    return evalStdlibCall(ast, node, "simd", callee.name, env);
                }
                if (importedASTs.count(receiver.name)) {
                    Value fnVal = env->get(receiver.name + "_" + callee.name);
                    std::vector<Value> callArgs;
                    std::vector<std::pair<std::string, Value>> borrowWriteBacks;
                    callArgs.reserve(node.children.size());
                    for (NodeIndex argIdx : node.children) {
                        const ASTNode& argNode = ast.get(argIdx);
                        if (argNode.type == NodeType::UNARY_OP && argNode.unaryOp == UnaryOp::ADDR_OF &&
                            argNode.left != INVALID_NODE && ast.get(argNode.left).type == NodeType::IDENTIFIER) {
                            const std::string& targetName = ast.get(argNode.left).name;
                            Value cur = env->get(targetName);
                            if (cur.isArray() && cur.arrayVal && cur.arrayVal->size() == 1) {
                                callArgs.push_back(cur);
                            } else {
                                Value cell = Value::fromArray({cur});
                                borrowWriteBacks.emplace_back(targetName, cell);
                                callArgs.push_back(std::move(cell));
                            }
                        } else {
                            callArgs.push_back(evaluateExpression(ast, argIdx, env));
                        }
                    }
                    Value retVal = Value::nil();
                    if (fnVal.isFunction() && fnVal.funcVal) retVal = invokeFunction(*fnVal.funcVal, callArgs);
                    else if (fnVal.isNative() && fnVal.nativeVal) retVal = (*fnVal.nativeVal)(*this, callArgs);
                    for (const auto& [targetName, cell] : borrowWriteBacks) {
                        if (cell.isArray() && cell.arrayVal && !cell.arrayVal->empty()) {
                            env->set(targetName, (*cell.arrayVal)[0]);
                        }
                    }
                    return retVal;
                }
            }
        }
        bool handled = false;
        Value res = evalMemberCall(ast, node, callee, env, handled);
        if (handled) return res;
        throw RuntimeError("Unsupported method in reference evaluator: " + callee.name);
    }

    if (callee.type != NodeType::IDENTIFIER) {
        throw RuntimeError("Unsupported callee expression in reference evaluator");
    }

    const std::string& fnName = callee.name;
    if (fnName == "print") {
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (i > 0) nevaarize::console::out << ' ';
            Value v = evaluateExpression(ast, node.children[i], env);
            nevaarize::console::out << formatValue(v);
        }
        nevaarize::console::out << nevaarize::console::endl;
        return Value::nil();
    }
    if (fnName == "write") {
        for (NodeIndex ch : node.children) {
            Value v = evaluateExpression(ast, ch, env);
            nevaarize::console::out << formatValue(v);
        }
        nevaarize::console::out << nevaarize::console::flush;
        return Value::nil();
    }
    if (fnName == "len") {
        if (node.children.empty()) return Value::fromInt(0);
        Value arg = evaluateExpression(ast, node.children[0], env);
        if (arg.isArray() && arg.arrayVal) return Value::fromInt(static_cast<int64_t>(arg.arrayVal->size()));
        if (arg.isMap() && arg.mapVal) return Value::fromInt(static_cast<int64_t>(arg.mapVal->entries.size()));
        if (arg.isString() && arg.stringVal) return Value::fromInt(static_cast<int64_t>(arg.stringVal->size()));
        return Value::fromInt(0);
    }
    if (fnName == "int" || fnName == "float" || fnName == "str") {
        if (node.children.empty()) throw RuntimeError("Builtin '" + fnName + "' requires an argument");
        return convertBuiltin(fnName, evaluateExpression(ast, node.children[0], env));
    }
    if (fnName == "type") {
        if (node.children.empty()) return Value::fromInt(0);
        Value arg = evaluateExpression(ast, node.children[0], env);
        int64_t tag = 3;
        switch (arg.type) {
            case ValueType::INT: tag = 0; break;
            case ValueType::FLOAT: tag = 1; break;
            case ValueType::BOOL: tag = 2; break;
            case ValueType::NIL: tag = 3; break;
            case ValueType::STRING: tag = 4; break;
            case ValueType::ARRAY: tag = 5; break;
            case ValueType::MAP: tag = 6; break;
            case ValueType::STRUCT_INSTANCE: tag = 7; break;
            case ValueType::FUNCTION: tag = 8; break;
            case ValueType::NATIVE_FUNCTION: tag = 9; break;
            case ValueType::ASYNC_HANDLE: tag = 10; break;
        }
        return Value::fromInt(tag);
    }
    if (fnName == "stdinLines") {
        std::string all;
        char buf[4096];
        for (;;) {
            ssize_t n = ::read(0, buf, sizeof(buf));
            if (n <= 0) break;
            all.append(buf, static_cast<size_t>(n));
        }
        std::vector<Value> lines;
        size_t pos = 0;
        while (pos < all.size()) {
            size_t nl = all.find('\n', pos);
            std::string line = (nl == std::string::npos) ? all.substr(pos) : all.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(Value::fromString(std::move(line)));
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
        return Value::fromArray(std::move(lines));
    }
    if (fnName == "Range") {
        if (node.children.size() < 2) return Value::fromArray({});
        int64_t start = evaluateExpression(ast, node.children[0], env).intVal;
        int64_t end = evaluateExpression(ast, node.children[1], env).intVal;
        std::vector<Value> items;
        if (end > start) {
            if (static_cast<uint64_t>(end - start) > (1ull << 32)) {
                throw RuntimeError("Range size exceeds addressable memory");
            }
            items.reserve(static_cast<size_t>(end - start));
            for (int64_t i = start; i < end; ++i) items.push_back(Value::fromInt(i));
        }
        return Value::fromArray(std::move(items));
    }

    auto structIt = context.structs.find(fnName);
    if (structIt != context.structs.end()) {
        StructInstance si;
        si.typeName = structIt->second.name;
        for (size_t i = 0; i < structIt->second.fields.size(); ++i) {
            Value val = (i < node.children.size())
                ? evaluateExpression(ast, node.children[i], env)
                : Value::nil();
            si.fields[structIt->second.fields[i]] = std::move(val);
        }
        return Value::fromStruct(si);
    }

    Value fnVal = env->get(fnName);
    std::vector<Value> args;
    std::vector<std::pair<std::string, Value>> borrowWriteBacks;
    args.reserve(node.children.size());
    for (NodeIndex argIdx : node.children) {
        const ASTNode& argNode = ast.get(argIdx);
        if (argNode.type == NodeType::UNARY_OP && argNode.unaryOp == UnaryOp::ADDR_OF &&
            argNode.left != INVALID_NODE && ast.get(argNode.left).type == NodeType::IDENTIFIER) {
            const std::string& targetName = ast.get(argNode.left).name;
            Value cur = env->get(targetName);
            if (cur.isArray() && cur.arrayVal && cur.arrayVal->size() == 1) {
                args.push_back(cur);
            } else {
                Value cell = Value::fromArray({cur});
                borrowWriteBacks.emplace_back(targetName, cell);
                args.push_back(std::move(cell));
            }
        } else {
            args.push_back(evaluateExpression(ast, argIdx, env));
        }
    }
    Value callRet = Value::nil();
    if (fnVal.isFunction() && fnVal.funcVal) {
        callRet = invokeFunction(*fnVal.funcVal, args);
    } else if (fnVal.isNative() && fnVal.nativeVal) {
        callRet = (*fnVal.nativeVal)(*this, args);
    } else {
        throw RuntimeError("Attempted to call non-callable value: " + fnName);
    }
    for (const auto& [targetName, cell] : borrowWriteBacks) {
        if (cell.isArray() && cell.arrayVal && !cell.arrayVal->empty()) {
            env->set(targetName, (*cell.arrayVal)[0]);
        }
    }
    return callRet;
}

Value Evaluator::evaluateExpression(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env) {
    if (idx == INVALID_NODE) return Value::nil();
    const ASTNode& node = ast.get(idx);
    updateLocation(ast, node);

    switch (node.type) {
        case NodeType::LITERAL_INT:
            return Value::fromInt(std::get<int64_t>(node.literal.data));
        case NodeType::LITERAL_FLOAT:
            return Value::fromFloat(std::get<double>(node.literal.data));
        case NodeType::LITERAL_BOOL:
            return Value::fromBool(std::get<bool>(node.literal.data));
        case NodeType::LITERAL_STRING:
            return Value::fromString(std::get<std::string>(node.literal.data));
        case NodeType::LITERAL_NIL:
            return Value::nil();
        case NodeType::IDENTIFIER:
            if (node.name == "nil" && !env->hasLocal("nil") &&
                (env == context.globalEnv || !context.globalEnv->hasLocal("nil"))) {
                return Value::nil();
            }
            if (env != context.globalEnv && !env->hasLocal(node.name) &&
                context.globalEnv->hasLocal(node.name) && !activeGlobalReads.empty()) {
                activeGlobalReads.back().insert(node.name);
            }
            return env->get(node.name);
        case NodeType::UNARY_OP: {
            if (node.unaryOp == UnaryOp::ADDR_OF) {
                Value target = evaluateExpression(ast, node.left, env);
                if (target.isArray() && target.arrayVal && target.arrayVal->size() == 1) {
                    return target;
                }
                return Value::fromArray({target});
            }
            if (node.unaryOp == UnaryOp::DEREF) {
                Value ptr = evaluateExpression(ast, node.left, env);
                if (ptr.isArray() && ptr.arrayVal && !ptr.arrayVal->empty()) {
                    return (*ptr.arrayVal)[0];
                }
                return ptr;
            }
            return evalUnary(node.unaryOp, evaluateExpression(ast, node.left, env));
        }
        case NodeType::BINARY_OP: {
            if (node.binaryOp == BinaryOp::AND) {
                Value l = evaluateExpression(ast, node.left, env);
                if (!l.isTruthy()) return Value::fromInt(0);
                Value r = evaluateExpression(ast, node.right, env);
                return Value::fromInt(r.isTruthy() ? 1 : 0);
            }
            if (node.binaryOp == BinaryOp::OR) {
                Value l = evaluateExpression(ast, node.left, env);
                if (l.isTruthy()) return Value::fromInt(1);
                Value r = evaluateExpression(ast, node.right, env);
                return Value::fromInt(r.isTruthy() ? 1 : 0);
            }
            Value lhs = evaluateExpression(ast, node.left, env);
            Value rhs = evaluateExpression(ast, node.right, env);
            return evalBinary(node.binaryOp, lhs, rhs);
        }
        case NodeType::ARRAY_LITERAL: {
            std::vector<Value> elems;
            elems.reserve(node.children.size());
            for (NodeIndex ch : node.children) {
                const ASTNode& cn = ast.get(ch);
                if (cn.type == NodeType::SPREAD) {
                    Value sv = evaluateExpression(ast, cn.left, env);
                    if (sv.isArray() && sv.arrayVal) {
                        for (const auto& item : *sv.arrayVal) elems.push_back(item);
                    } else {
                        throw RuntimeError("Array spread requires array operand");
                    }
                } else {
                    elems.push_back(evaluateExpression(ast, ch, env));
                }
            }
            return Value::fromArray(std::move(elems));
        }
        case NodeType::MAP_LITERAL: {
            auto m = std::make_shared<MapInstance>();
            for (size_t i = 0; i + 1 < node.children.size(); i += 2) {
                const ASTNode& kn = ast.get(node.children[i]);
                if (kn.type == NodeType::SPREAD) {
                    Value sv = evaluateExpression(ast, kn.left, env);
                    if (sv.isMap() && sv.mapVal) {
                        for (const auto& [ek, ev] : sv.mapVal->entries) m->entries[ek] = ev;
                    } else {
                        throw RuntimeError("Map spread requires map operand");
                    }
                } else {
                    Value k = evaluateExpression(ast, node.children[i], env);
                    Value v = evaluateExpression(ast, node.children[i + 1], env);
                    m->entries[k] = std::move(v);
                }
            }
            return Value::fromMap(std::move(m));
        }
        case NodeType::INDEX_ACCESS: {
            Value container = evaluateExpression(ast, node.left, env);
            Value index = evaluateExpression(ast, node.right, env);
            if (container.isString() && container.stringVal) {
                int64_t len = static_cast<int64_t>(container.stringVal->size());
                int64_t i = index.intVal;
                if (i < 0) i += len;
                if (i < 0 || i >= len) return Value::fromString("");
                return Value::fromString(container.stringVal->substr(static_cast<size_t>(i), 1));
            }
            if (container.isArray() && container.arrayVal) {
                int64_t len = static_cast<int64_t>(container.arrayVal->size());
                int64_t i = index.intVal;
                if (i < 0) i += len;
                if (i < 0 || i >= len) return Value::nil();
                return (*container.arrayVal)[static_cast<size_t>(i)];
            }
            if (container.isMap() && container.mapVal) {
                auto it = container.mapVal->entries.find(index);
                return it != container.mapVal->entries.end() ? it->second : Value::nil();
            }
            throw RuntimeError("Index access requires array or map");
        }
        case NodeType::SLICE_ACCESS: {
            Value container = evaluateExpression(ast, node.left, env);
            if (container.isString() && container.stringVal) {
                int64_t len = static_cast<int64_t>(container.stringVal->size());
                int64_t st = (node.right != INVALID_NODE) ? evaluateExpression(ast, node.right, env).intVal : 0;
                int64_t en = (node.extra != INVALID_NODE) ? evaluateExpression(ast, node.extra, env).intVal : len;
                if (st < 0) st += len;
                if (en < 0) en += len;
                if (st < 0) st = 0;
                if (en > len) en = len;
                if (en <= st) return Value::fromString("");
                return Value::fromString(container.stringVal->substr(static_cast<size_t>(st), static_cast<size_t>(en - st)));
            }
            if (container.isArray() && container.arrayVal) {
                int64_t len = static_cast<int64_t>(container.arrayVal->size());
                int64_t st = (node.right != INVALID_NODE) ? evaluateExpression(ast, node.right, env).intVal : 0;
                int64_t en = (node.extra != INVALID_NODE) ? evaluateExpression(ast, node.extra, env).intVal : len;
                if (st < 0) st += len;
                if (en < 0) en += len;
                if (st < 0) st = 0;
                if (en > len) en = len;
                if (en <= st) return Value::fromArray({});
                std::vector<Value> sliced(container.arrayVal->begin() + st, container.arrayVal->begin() + en);
                return Value::fromArray(std::move(sliced));
            }
            throw RuntimeError("Slice access requires string or array");
        }
        case NodeType::TERNARY: {
            Value cond = evaluateExpression(ast, node.left, env);
            return cond.isTruthy() ? evaluateExpression(ast, node.right, env)
                                   : evaluateExpression(ast, node.extra, env);
        }
        case NodeType::MEMBER_ACCESS: {
            if (node.left != INVALID_NODE) {
                const ASTNode& left = ast.get(node.left);
                if (left.type == NodeType::IDENTIFIER) {
                    auto aliasIt = stdlibAliases.find(left.name);
                    if (aliasIt != stdlibAliases.end() && aliasIt->second == "math") {
                        std::string lowerConst = node.name;
                        std::transform(lowerConst.begin(), lowerConst.end(), lowerConst.begin(),
                                       [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                        double constVal = 0.0;
                        if (nevaarize::stdlib::math_arsenal::lookupConstant(lowerConst, constVal)) {
                            return Value::fromFloat(constVal);
                        }
                    }
                }
            }
            Value obj = evaluateExpression(ast, node.left, env);
            if (node.name == "length" && obj.isArray() && obj.arrayVal) {
                return Value::fromInt(static_cast<int64_t>(obj.arrayVal->size()));
            }
            while (obj.isArray() && obj.arrayVal && obj.arrayVal->size() == 1 &&
                   ((*obj.arrayVal)[0].isStruct() || (*obj.arrayVal)[0].isArray())) {
                Value inner = (*obj.arrayVal)[0];
                obj = std::move(inner);
            }
            if (!obj.isStruct() || !obj.structVal) {
                throw RuntimeError("Member access requires struct instance for field: " + node.name);
            }
            auto it = obj.structVal->fields.find(node.name);
            return it != obj.structVal->fields.end() ? it->second : Value::nil();
        }
        case NodeType::AWAIT_EXPR:
            return evaluateExpression(ast, node.left, env);
        case NodeType::CALL:
            return evalCall(ast, node, env);
        default:
            throw RuntimeError(std::string("Unsupported expression node type in reference evaluator: ") +
                               nodeTypeToString(node.type));
    }
}

void Evaluator::assignMember(const AST& ast, const ASTNode& node, const Value& rhs,
                             const std::shared_ptr<Environment>& env) {
    Value obj = evaluateExpression(ast, node.left, env);
    while (obj.isArray() && obj.arrayVal && obj.arrayVal->size() == 1 &&
           ((*obj.arrayVal)[0].isStruct() || (*obj.arrayVal)[0].isArray())) {
        Value inner = (*obj.arrayVal)[0];
        obj = std::move(inner);
    }
    if (!obj.isStruct() || !obj.structVal) {
        throw RuntimeError("Member assignment requires struct instance");
    }
    obj.structVal->fields[node.name] = rhs;
}

void Evaluator::assignIndex(const AST& ast, const ASTNode& node, const Value& rhs,
                            const std::shared_ptr<Environment>& env) {
    Value container = evaluateExpression(ast, node.left, env);
    Value key = evaluateExpression(ast, node.right, env);
    if (container.isArray() && container.arrayVal) {
        int64_t i = key.intVal;
        if (i < 0) throw RuntimeError("Negative array index");
        if (static_cast<size_t>(i) >= container.arrayVal->size()) {
            container.arrayVal->resize(static_cast<size_t>(i) + 1);
        }
        (*container.arrayVal)[static_cast<size_t>(i)] = rhs;
        return;
    }
    if (container.isMap() && container.mapVal) {
        container.mapVal->entries[key] = rhs;
        return;
    }
    throw RuntimeError("Index assignment requires array or map");
}

std::vector<Evaluator::DebugFrame> Evaluator::stackSnapshot() const {
    std::vector<DebugFrame> result;
    for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
        result.push_back({it->function, it->file, it->line, it->column});
    }
    return result;
}

void Evaluator::executeStatement(const AST& ast, NodeIndex idx, const std::shared_ptr<Environment>& env) {
    if (idx == INVALID_NODE) return;
    const ASTNode& node = ast.get(idx);
    updateLocation(ast, node);
    if (debugHook && !frames.empty()) {
        const EvalFrame& frame = frames.back();
        debugHook(frame.file, frame.function, frame.line, frame.column, env);
    }

    switch (node.type) {
        case NodeType::PROGRAM:
        case NodeType::BLOCK:
            for (NodeIndex ch : node.children) {
                executeStatement(ast, ch, env);
            }
            break;

        case NodeType::EXPR_STMT:
            evaluateExpression(ast, node.left, env);
            break;

        case NodeType::VAR_ASSIGN: {
            Value val = evaluateExpression(ast, node.left, env);
            if (node.hasTypeAnnotations && node.declaredType.isSpecified() &&
                node.declaredType.kind != TypeKind::ANY && node.declaredType.kind != TypeKind::UNKNOWN &&
                !node.declaredType.nullable && node.declaredType.kind != TypeKind::VOID) {
                bool ok = true;
                switch (node.declaredType.kind) {
                    case TypeKind::INT:
                    case TypeKind::I32:
                    case TypeKind::U32:
                    case TypeKind::U64:
                    case TypeKind::BYTE:
                        ok = (val.type == ValueType::INT);
                        break;
                    case TypeKind::FLOAT:
                    case TypeKind::F32:
                        ok = (val.type == ValueType::FLOAT || val.type == ValueType::INT);
                        break;
                    case TypeKind::BOOL: {
                        bool isBoolProducer = false;
                        if (node.left != INVALID_NODE) {
                            const ASTNode& rhs = ast.get(node.left);
                            if (rhs.type == NodeType::LITERAL_BOOL ||
                                (rhs.type == NodeType::UNARY_OP && rhs.unaryOp == UnaryOp::NOT) ||
                                (rhs.type == NodeType::BINARY_OP &&
                                 (rhs.binaryOp == BinaryOp::EQ || rhs.binaryOp == BinaryOp::NEQ ||
                                  rhs.binaryOp == BinaryOp::LT || rhs.binaryOp == BinaryOp::LTE ||
                                  rhs.binaryOp == BinaryOp::GT || rhs.binaryOp == BinaryOp::GTE ||
                                  rhs.binaryOp == BinaryOp::AND || rhs.binaryOp == BinaryOp::OR))) {
                                isBoolProducer = true;
                            }
                        }
                        ok = (val.type == ValueType::BOOL ||
                              (isBoolProducer && val.type == ValueType::INT &&
                               (val.intVal == 0 || val.intVal == 1)));
                        break;
                    }
                    case TypeKind::STRING: ok = (val.type == ValueType::STRING); break;
                    case TypeKind::NIL: ok = (val.type == ValueType::NIL); break;
                    case TypeKind::ARRAY:
                    case TypeKind::RESULT:
                    case TypeKind::TUPLE:
                    case TypeKind::ENUM:
                        ok = (val.type == ValueType::ARRAY);
                        break;
                    case TypeKind::MAP: ok = (val.type == ValueType::MAP); break;
                    case TypeKind::TASK: ok = true; break; // eval-oracle executes async eagerly
                    case TypeKind::FUNC: ok = (val.type == ValueType::FUNCTION); break;
                    case TypeKind::STRUCT: ok = (val.type == ValueType::STRUCT_INSTANCE); break;
                    case TypeKind::PTR:
                    case TypeKind::REF:
                        ok = true;
                        break;
                    default: break;
                }
                if (ok && node.declaredType.kind == TypeKind::PTR &&
                    !(val.type == ValueType::ARRAY && val.arrayVal && val.arrayVal->size() == 1)) {
                    val = Value::fromArray({std::move(val)});
                }
                if (!ok) {
                    throw ThrownValueSignal(
                        Value::fromString("Runtime type boundary violation: expected '" +
                                          node.declaredType.toString() + "'"),
                        formatTrace());
                }
            }
            if (env == context.globalEnv) {
                env->set(node.name, std::move(val));
            } else if (!env->hasLocal(node.name) && context.globalEnv->hasLocal(node.name) &&
                       !activeGlobalReads.empty() &&
                       activeGlobalReads.back().count(node.name) > 0) {
                context.globalEnv->set(node.name, std::move(val));
            } else {
                env->define(node.name, std::move(val));
            }
            break;
        }

        case NodeType::MEMBER_ASSIGN:
            assignMember(ast, node, evaluateExpression(ast, node.right, env), env);
            break;

        case NodeType::INDEX_ASSIGN:
            assignIndex(ast, node, evaluateExpression(ast, node.extra, env), env);
            break;

        case NodeType::DEREF_ASSIGN: {
            Value ptr = evaluateExpression(ast, node.left, env);
            Value rhs = evaluateExpression(ast, node.right, env);
            if (!ptr.isArray() || !ptr.arrayVal || ptr.arrayVal->empty()) {
                throw RuntimeError("Cannot dereference non-pointer value in assignment");
            }
            (*ptr.arrayVal)[0] = std::move(rhs);
            break;
        }

        case NodeType::CALL:
            evalCall(ast, node, env);
            break;

        case NodeType::IF_STMT: {
            Value cond = evaluateExpression(ast, node.left, env);
            if (cond.isTruthy()) {
                executeStatement(ast, node.right, env);
            } else if (node.extra != INVALID_NODE) {
                executeStatement(ast, node.extra, env);
            }
            break;
        }

        case NodeType::WHILE_STMT: {
            while (evaluateExpression(ast, node.left, env).isTruthy()) {
                try {
                    executeStatement(ast, node.right, env);
                } catch (const BreakSignal&) {
                    break;
                } catch (const ContinueSignal&) {
                    continue;
                }
            }
            break;
        }

        case NodeType::FOR_STMT: {
            const ASTNode& iterable = ast.get(node.left);
            if (iterable.type == NodeType::CALL && iterable.left != INVALID_NODE &&
                ast.get(iterable.left).name == "Range" && iterable.children.size() >= 2) {
                int64_t start = evaluateExpression(ast, iterable.children[0], env).intVal;
                int64_t end = evaluateExpression(ast, iterable.children[1], env).intVal;
                for (int64_t i = start; i < end; ++i) {
                    env->define(node.name, Value::fromInt(i));
                    try {
                        executeStatement(ast, node.right, env);
                    } catch (const BreakSignal&) {
                        break;
                    } catch (const ContinueSignal&) {
                        continue;
                    }
                }
            } else {
                Value seq = evaluateExpression(ast, node.left, env);
                if (seq.isMap() && seq.mapVal) {
                    for (const auto& [k, _] : seq.mapVal->entries) {
                        env->define(node.name, k);
                        try {
                            executeStatement(ast, node.right, env);
                        } catch (const BreakSignal&) {
                            break;
                        } catch (const ContinueSignal&) {
                            continue;
                        }
                    }
                } else {
                    ensureArray(seq, "for loop");
                    for (const Value& elem : *seq.arrayVal) {
                        env->define(node.name, elem);
                        try {
                            executeStatement(ast, node.right, env);
                        } catch (const BreakSignal&) {
                            break;
                        } catch (const ContinueSignal&) {
                            continue;
                        }
                    }
                }
            }
            break;
        }

        case NodeType::BREAK_STMT:
            throw BreakSignal{};

        case NodeType::CONTINUE_STMT:
            throw ContinueSignal{};

        case NodeType::RETURN_STMT: {
            Value v = (node.left != INVALID_NODE) ? evaluateExpression(ast, node.left, env) : Value::nil();
            throw ReturnException(std::move(v));
        }

        case NodeType::THROW_STMT: {
            Value v = (node.left != INVALID_NODE) ? evaluateExpression(ast, node.left, env) : Value::nil();
            throw ThrownValueSignal(std::move(v), formatTrace());
        }

        case NodeType::TRY_STMT: {
            auto runFinally = [&]() {
                if (!node.children.empty() && node.children[0] != INVALID_NODE) {
                    executeStatement(ast, node.children[0], env);
                }
            };
            try {
                try {
                    executeStatement(ast, node.left, env);
                } catch (const ThrownValueSignal& sig) {
                    if (node.right != INVALID_NODE) {
                        if (!node.name.empty()) env->define(node.name, sig.value);
                        executeStatement(ast, node.right, env);
                    } else {
                        throw;
                    }
                } catch (const RuntimeError& err) {
                    if (node.right != INVALID_NODE) {
                        if (!node.name.empty()) env->define(node.name, Value::fromString(err.what()));
                        executeStatement(ast, node.right, env);
                    } else {
                        throw;
                    }
                }
            } catch (...) {
                runFinally();
                throw;
            }
            runFinally();
            break;
        }

        case NodeType::FUNC_DECL:
        case NodeType::ASYNC_FUNC_DECL: {
            FunctionDef def;
            def.name = node.name;
            def.params = node.paramNames;
            def.defaultArgs = node.defaultArgs;
            def.bodyIndex = node.left;
            def.isAsync = (node.type == NodeType::ASYNC_FUNC_DECL);
            def.closure = env;
            def.moduleAST = std::shared_ptr<const AST>(&ast, [](const AST*) {});
            env->define(node.name, Value::fromFunction(def));
            break;
        }

        case NodeType::STRUCT_DECL: {
            StructDef sd;
            sd.name = node.name;
            sd.fields = node.paramNames;
            context.structs[node.name] = std::move(sd);
            break;
        }

        case NodeType::IMPORT_STDLIB: {
            if (!nevaarize::isKnownStdlibModuleName(node.name)) {
                throw RuntimeError("Unknown stdlib module '" + node.name + "'");
            }
            stdlibAliases[node.name] = node.name;
            if (!node.paramNames.empty()) {
                stdlibAliases[node.paramNames[0]] = node.name;
            }
            break;
        }

        case NodeType::IMPORT_FILE: {
            if (node.paramNames.empty()) break;
            std::string filePath = node.name;
            std::string alias = node.paramNames[0];
            std::string resolvedPath = filePath;
            if (!nevaarize::path_util::isAbsolute(resolvedPath)) {
                std::string baseDir;
                if (!frames.empty()) {
                    baseDir = nevaarize::path_util::parentPath(frames.back().file);
                }
                if (baseDir.empty()) baseDir = nevaarize::path_util::currentPath();
                if (!nevaarize::path_util::isAbsolute(baseDir)) {
                    baseDir = nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), baseDir);
                }
                resolvedPath = nevaarize::path_util::joinPath(baseDir, resolvedPath);
            }
            std::string source;
            if (!nevaarize::stdio_io::readFile(resolvedPath, source)) {
                throw RuntimeError("Imported file not found: " + filePath);
            }
            Lexer lexer(source);
            auto tokens = lexer.tokenize();
            if (!lexer.errors().empty()) throw RuntimeError("Lexical error in imported file: " + filePath);
            Parser parser(tokens, source);
            parser.parse();
            if (parser.hasErrors()) throw RuntimeError("Parse error in imported file: " + filePath);
            auto imported = std::make_shared<AST>(std::move(parser.getAST()));
            importedASTs[alias] = imported;
            astFiles[imported.get()] = resolvedPath;
            const ASTNode& root = imported->get(imported->root());
            for (NodeIndex childIdx : root.children) {
                const ASTNode& child = imported->get(childIdx);
                if (child.type == NodeType::IMPORT_STDLIB) {
                    if (!nevaarize::isKnownStdlibModuleName(child.name)) {
                        throw RuntimeError("Unknown stdlib module '" + child.name + "'");
                    }
                    stdlibAliases[child.name] = child.name;
                    if (!child.paramNames.empty()) stdlibAliases[child.paramNames[0]] = child.name;
                } else if (child.type == NodeType::FUNC_DECL || child.type == NodeType::ASYNC_FUNC_DECL) {
                    FunctionDef def;
                    def.name = child.name;
                    def.params = child.paramNames;
                    def.defaultArgs = child.defaultArgs;
                    def.bodyIndex = child.left;
                    def.isAsync = child.type == NodeType::ASYNC_FUNC_DECL;
                    def.closure = context.globalEnv;
                    def.moduleAST = imported;
                    context.globalEnv->define(alias + "_" + child.name, Value::fromFunction(def));
                    if (!context.globalEnv->has(child.name)) context.globalEnv->define(child.name, Value::fromFunction(def));
                } else if (child.type == NodeType::STRUCT_DECL) {
                    StructDef sd;
                    sd.name = child.name;
                    sd.fields = child.paramNames;
                    context.structs[child.name] = sd;
                    context.structs[alias + "_" + child.name] = sd;
                } else if (child.type == NodeType::IMPORT_FILE) {
                    executeStatement(*imported, childIdx, context.globalEnv);
                }
            }
            break;
        }

        default:
            throw RuntimeError(std::string("Unsupported statement node type in reference evaluator: ") +
                               nodeTypeToString(node.type));
    }
}

} // namespace nevaarize
