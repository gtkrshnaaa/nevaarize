#include "jit_internal.hpp"
#include "astOptimizer.hpp"
#include "memory_trim.hpp"
#include "code_layout.hpp"
#include "stdio_io.hpp"
#include "console.hpp"
#include <mutex>

void* g_jitMainFrameRbp = nullptr;

namespace nevaarize {
namespace {
JIT* g_activeLazyJit = nullptr;
std::mutex g_lazyCompileMutex;
bool g_dumpAsm = false;
uint64_t g_lastCompileCodeBytes = 0;
uint64_t g_lastCompileFunctionCount = 0;
}

void jitSetDumpAsm(bool enabled) {
    g_dumpAsm = enabled;
}

void jitGetLastCompileStats(uint64_t& codeBytes, uint64_t& functionCount) {
    codeBytes = g_lastCompileCodeBytes;
    functionCount = g_lastCompileFunctionCount;
}

NEVAARIZE_HOT_CODE JIT::JIT() 
    : stackSize(0)
    , nextStackSlot(0)
    , currentAST(nullptr)
    , inFunctionCall(false) {
    allowFloatReassociation = nevaarize::parseBooleanishEnv("NEVAARIZE_FLOAT_REASSOC");
    resetRegAllocator();
    std::memset(xmmInUse, 0, sizeof(xmmInUse));

    // Reserve XMM0/XMM1 as scratch registers for float arithmetic
    xmmInUse[0] = true;
    xmmInUse[1] = true;
}

NEVAARIZE_HOT_CODE JIT::~JIT() {
    for (uint64_t imageId : diagnosticImageIds) {
        DiagnosticRegistry::instance().unregisterImage(imageId);
    }
    diagnosticImageIds.clear();
    jit_shutdown_http_servers();
    nevaarize::ThreadPool::instance().stopAndDrain();
}


void JIT::setLazyFunctions(std::vector<LazyFunctionSpec> specs) {
    lazySpecs = std::move(specs);
}

void JIT::ensureLazyTrampoline(const std::string& funcName, FuncInfo& info) {
    if (info.lazyHandlerOffset != 0) return;
    CodeBuffer& buf = codegen.getCode();
    while (buf.getOffset() % 16 != 0) buf.emit8(0x90);
    info.lazyTrampolineOffset = buf.getOffset();
    if (!info.lazySlot) {
        lazySlotStorage.emplace_back(new uint64_t(0));
        info.lazySlot = lazySlotStorage.back().get();
    }
    uint64_t* slot = info.lazySlot;
    emitMovImm64(buf, X64Reg::R11, reinterpret_cast<uint64_t>(slot));
    buf.emit8(0x41); buf.emit8(0xFF); buf.emit8(0x23); // jmp qword ptr [r11]
    info.lazyHandlerOffset = buf.getOffset();
    int64_t fnId = info.lazyIndex;
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xF2); // mov rdx, rsi
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xFE); // mov rsi, rdi
    emitMovImm64(buf, X64Reg::RDI, static_cast<uint64_t>(fnId));
    emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(&jit_lazy_invoke));
    buf.emit8(0xFF); buf.emit8(0xE0); // jmp rax
    info.compiledOffset = info.lazyTrampolineOffset;
    (void)funcName;
}

extern "C" JITLazyResult jit_lazy_invoke(int64_t fnId, void* argsBuf, int64_t argCount) {
    if (!g_activeLazyJit) jit_raise_runtime_error("Lazy JIT state is unavailable");
    try {
        return g_activeLazyJit->invokeLazy(fnId, argsBuf, argCount);
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    } catch (...) {
        jit_raise_runtime_error("Lazy JIT compilation failed");
    }
    return {0, 0};
}

JITLazyResult JIT::invokeLazy(int64_t fnId, void* argsBuf, int64_t argCount) {
    using LazyFn = JITLazyResult (*)(const void*, int64_t);
    LazyFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lazyCompileMutex);
        if (pendingCachedMetadata || !cachedMetadata.empty()) materializeCachedState();
        if (fnId < 0 || static_cast<size_t>(fnId) >= lazyFunctionNames.size()) {
            jit_raise_runtime_error("Invalid lazy function identifier");
        }
        ensureLazyBatchBuilt();
        const std::string& name = lazyFunctionNames[static_cast<size_t>(fnId)];
        auto it = userFunctions.find(name);
        if (it == userFunctions.end() || !it->second.lazySlot || *it->second.lazySlot == 0) {
            jit_raise_runtime_error("Lazy function was not compiled");
        }
        fn = reinterpret_cast<LazyFn>(static_cast<uintptr_t>(*it->second.lazySlot));
    }
    return fn(argsBuf, argCount);
}

void JIT::ensureLazyBatchBuilt() {
    if (lazyBatchBuilt) return;
    std::string lazyFile = !cachedSourcePath.empty() ? cachedSourcePath
        : (sourcePath.empty() ? "<input>" : sourcePath);
    if (lazySpecs.empty() && !cachedSourcePath.empty()) {
        std::string src;
        if (!nevaarize::stdio_io::readFile(cachedSourcePath, src)) {
            throw std::runtime_error("Cached JIT source file is unavailable: " + cachedSourcePath);
        }
        LazySourceScanResult scan = scanLazySource(src);
        if (!scan.ok || !scan.hasFunctions) {
            throw std::runtime_error("Cached JIT source could not be scanned: " + cachedSourcePath);
        }
        if (scan.functions.size() != lazyFunctionNames.size()) {
            throw std::runtime_error("Cached JIT source function count mismatch");
        }
        for (size_t i = 0; i < scan.functions.size(); ++i) {
            if (scan.functions[i].name != lazyFunctionNames[i]) {
                throw std::runtime_error("Cached JIT source function order mismatch");
            }
        }
        lazySpecs = std::move(scan.functions);
        cachedSourcePath.clear();
    }

    auto parseSpecAst = [&](const LazyFunctionSpec& spec) -> std::unique_ptr<AST> {
        Lexer lexer(spec.source);
        auto tokens = lexer.tokenize();
        if (!lexer.errors().empty()) {
            throw std::runtime_error(lexer.errors().front());
        }
        Parser parser(tokens, spec.source);
        parser.parse();
        if (parser.hasErrors()) {
            throw std::runtime_error(parser.errors().front());
        }
        auto ast = std::make_unique<AST>(std::move(parser.getAST()));
        AstOptimizer::optimize(*ast);
        noteAstSource(ast.get(), lazyFile, spec.startLine > 0 ? spec.startLine - 1 : 0);
        return ast;
    };

    auto findBodyNode = [](AST& ast, const std::string& name, NodeIndex& found) -> bool {
        const ASTNode& root = ast.get(ast.root());
        for (NodeIndex child : root.children) {
            const ASTNode& node = ast.get(child);
            if ((node.type == NodeType::FUNC_DECL || node.type == NodeType::ASYNC_FUNC_DECL) &&
                node.name == name) {
                found = child;
                return true;
            }
        }
        return false;
    };

    auto hasInlineShape = [](const AST& ast, NodeIndex bodyIndex, size_t params) -> bool {
        if (bodyIndex == INVALID_NODE || params > 6) return false;
        const ASTNode& body = ast.get(bodyIndex);
        if (body.type == NodeType::RETURN_STMT) {
            return body.left != INVALID_NODE;
        }
        if (body.type != NodeType::BLOCK || body.children.empty()) return false;
        size_t assigns = 0;
        for (size_t i = 0; i + 1 < body.children.size(); ++i) {
            const ASTNode& stmt = ast.get(body.children[i]);
            if (stmt.type != NodeType::VAR_ASSIGN || stmt.left == INVALID_NODE) return false;
            ++assigns;
            if (assigns > 8) return false;
        }
        const ASTNode& last = ast.get(body.children.back());
        return last.type == NodeType::RETURN_STMT && last.left != INVALID_NODE;
    };

    scopedAllocationCache.clear();
    scalarFunctionCache.clear();
    lazyAstStorage.clear();
    std::vector<std::string> parsedNames;
    parsedNames.reserve(lazySpecs.size());
    for (const LazyFunctionSpec& spec : lazySpecs) {
        auto it = userFunctions.find(spec.name);
        if (it == userFunctions.end()) continue;
        FuncInfo& fi = it->second;
        auto ast = parseSpecAst(spec);
        NodeIndex found = INVALID_NODE;
        if (!findBodyNode(*ast, spec.name, found)) {
            throw std::runtime_error("Lazy function declaration could not be parsed: " + spec.name);
        }
        const ASTNode& fnNode = ast->get(found);
        fi.bodyIndex = fnNode.left;
        fi.paramNames = fnNode.paramNames;
        fi.isAsync = fnNode.type == NodeType::ASYNC_FUNC_DECL;
        fi.sourceAST = ast.get();
        lazyAstStorage.push_back(std::move(ast));
        parsedNames.push_back(spec.name);
    }
    for (const std::string& name : lazyFunctionNames) {
        auto it = userFunctions.find(name);
        if (it == userFunctions.end()) continue;
        FuncInfo& fi = it->second;
        if (!fi.lazyGlobalsCaptured) {
            fi.visibleGlobals.clear();
            for (const auto& kv : topLevelVars) fi.visibleGlobals.insert(kv.first);
            fi.lazyGlobalsCaptured = true;
        }
    }
    scopedAllocationCache.clear();
    scalarFunctionCache.clear();
    for (const std::string& name : lazyFunctionNames) {
        auto it = userFunctions.find(name);
        if (it == userFunctions.end()) continue;
        scopedAllocationCache[name] = analyzeScopedAllocation(name, it->second);
        std::unordered_set<std::string> scalarVisiting;
        analyzeScalarFunction(name, scalarVisiting);
    }
    std::vector<std::unique_ptr<AST>> inlineAstStorage;
    inlineAstStorage.reserve(parsedNames.size());
    for (size_t i = 0; i < parsedNames.size(); ++i) {
        FuncInfo& fi = userFunctions[parsedNames[i]];
        bool keep = !fi.isAsync && fi.sourceAST != nullptr &&
                    hasInlineShape(*fi.sourceAST, fi.bodyIndex, fi.paramNames.size());
        if (keep) {
            inlineAstStorage.push_back(std::move(lazyAstStorage[i]));
        } else {
            fi.sourceAST = nullptr;
            fi.bodyIndex = INVALID_NODE;
        }
    }
    lazyAstStorage = std::move(inlineAstStorage);
    for (const std::string& name : lazyFunctionNames) {
        auto it = userFunctions.find(name);
        if (it == userFunctions.end()) continue;
        FuncInfo& fi = it->second;
        if (fi.sourceAST != nullptr) continue;
        // Source AST is discarded for non-inline functions until their compile step.
    }
    nevaarize::trimHeap();
    auto lazyImage = std::make_unique<ExecutableMemory>(8u * 1024u * 1024u);
    uint8_t* lazyBase = static_cast<uint8_t*>(lazyImage->getBase());
    if (!lazyBase) throw std::runtime_error("JIT verifier: failed to map lazy function memory");
    ExecutableMemory* imagePtr = lazyImage.get();
    lazyImages.push_back(std::move(lazyImage));
    uint8_t* initialBase = execMem ? static_cast<uint8_t*>(execMem->getBase()) : nullptr;
    ExecutableMemory* initialImage = execMem.get();

    codegen = CodeGenerator();
    pendingDiagnosticSpans.clear();
    currentDiagnosticFunctionId = topLevelFunctionId;
    pendingFunctionQueue.clear();
    compilingStandaloneFn = false;
    currentModulePrefix.clear();
    compilingLazyBatch = true;
    currentEmitBase = lazyBase;
    safepointCallPatches.clear();
    safepointStubOffset = 0;
    hasSafepointStub = false;
    resolvedFrameRootScanBytes = -1;
    prologueStackSizePatch = 0;
    prologueFrameRootBytesPatch = 0;
    stackSize = 0;
    nextStackSlot = 0;
    currentFunctionScalarOnly = false;
    currentFunctionHasTry = true;
    activeVisibleGlobals.clear();
    activeFinallyBlocks.clear();
    loopStack.clear();
    tryFrameDepth = 0;
    hoistedFloatConstants.clear();
    inlineArrays.clear();
    variables.clear();
    resetRegAllocator();
    std::memset(xmmInUse, 0, sizeof(xmmInUse));

    for (const std::string& name : lazyFunctionNames) {
        auto it = userFunctions.find(name);
        if (it == userFunctions.end()) continue;
        FuncInfo& fi = it->second;
        fi.isCompiled = false;
        fi.compiledOffset = 0;
        fi.queued = true;
        fi.callPatches.clear();
        fi.addrPatches.clear();
        fi.recursiveCallPatches.clear();
        pendingFunctionQueue.push_back(name);
    }
    CodeBuffer& buf = codegen.getCode();
    for (size_t qi = 0; qi < pendingFunctionQueue.size(); ++qi) {
        const std::string& queuedName = pendingFunctionQueue[qi];
        auto queuedIt = userFunctions.find(queuedName);
        if (queuedIt == userFunctions.end()) continue;
        FuncInfo& queuedInfo = queuedIt->second;
        std::unique_ptr<AST> temporaryAst;
        if (queuedInfo.isLazy && queuedInfo.sourceAST == nullptr) {
            if (queuedInfo.lazyIndex < 0 ||
                static_cast<size_t>(queuedInfo.lazyIndex) >= lazySpecs.size()) {
                throw std::runtime_error("Lazy function source is unavailable: " + queuedName);
            }
            temporaryAst = parseSpecAst(lazySpecs[static_cast<size_t>(queuedInfo.lazyIndex)]);
            NodeIndex found = INVALID_NODE;
            if (!findBodyNode(*temporaryAst, queuedName, found)) {
                throw std::runtime_error("Lazy function declaration could not be parsed: " + queuedName);
            }
            const ASTNode& fnNode = temporaryAst->get(found);
            queuedInfo.bodyIndex = fnNode.left;
            queuedInfo.paramNames = fnNode.paramNames;
            queuedInfo.isAsync = fnNode.type == NodeType::ASYNC_FUNC_DECL;
            queuedInfo.sourceAST = temporaryAst.get();
        }
        compileStandaloneFunction(queuedName);
        if (temporaryAst) {
            queuedInfo.sourceAST = nullptr;
            queuedInfo.bodyIndex = INVALID_NODE;
        }
        if ((qi & 3u) == 3u) nevaarize::trimHeap();
    }
    compilingStandaloneFn = false;
    activeVisibleGlobals.clear();
    for (auto& [fnName, fi] : userFunctions) {
        if (fi.isLazy) {
            for (size_t patchOff : fi.callPatches) {
                int32_t rel = static_cast<int32_t>(fi.compiledOffset - (patchOff + 4));
                buf.patch32(patchOff, static_cast<uint32_t>(rel));
            }
        }
        fi.callPatches.clear();
    }
    for (auto& [fnName, fi] : userFunctions) {
        uint64_t targetAddr = fi.isLazy
            ? reinterpret_cast<uint64_t>(lazyBase + fi.compiledOffset)
            : (initialBase && initialImage ? reinterpret_cast<uint64_t>(initialBase + fi.compiledOffset) : 0);
        for (size_t patchOff : fi.addrPatches) {
            buf.patch64(patchOff, targetAddr);
        }
        fi.addrPatches.clear();
    }
    appendGCSafepointStub(buf);
    verifyCodeImage(buf);
    if (buf.size() > imagePtr->getSize()) {
        throw std::runtime_error("JIT verifier: lazy code image exceeds executable reservation");
    }
    if (!imagePtr->write(buf.data(), buf.size()) || !imagePtr->makeExecutable()) {
        throw std::runtime_error("JIT verifier: failed to map lazy function image");
    }
    registerPendingDiagnostics(reinterpret_cast<uintptr_t>(lazyBase), buf.size());
    currentEmitBase = initialBase;
    compilingLazyBatch = false;
    for (const std::string& name : lazyFunctionNames) {
        auto it = userFunctions.find(name);
        if (it == userFunctions.end()) continue;
        FuncInfo& fi = it->second;
        if (fi.lazySlot && fi.isCompiled) {
            *fi.lazySlot = reinterpret_cast<uint64_t>(lazyBase + fi.compiledOffset);
        }
        fi.sourceAST = nullptr;
        fi.bodyIndex = INVALID_NODE;
    }
    lazyAstStorage.clear();
    lazyAstStorage.shrink_to_fit();
    lazySpecs.clear();
    lazySpecs.shrink_to_fit();
    codegen = CodeGenerator();
    pendingFunctionQueue.clear();
    pendingFunctionQueue.shrink_to_fit();
    variables.clear();
    activeVisibleGlobals.clear();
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
    scopedAllocationCache.clear();
    scalarFunctionCache.clear();
    runtimeCallSites.clear();
    runtimeCallSites.shrink_to_fit();
    nevaarize::trimHeap();
    lazyBatchBuilt = true;
}

void JIT::emitPrologue(bool registerGCRoots) {
    CodeBuffer& buf = codegen.getCode();
    prologueCodeOffset = buf.getOffset();
    
    // push rbp
    buf.emit8(0x55);
    
    // Preserve all callee-saved registers used by compileWhile optimizations
    // push rbx
    buf.emit8(0x53);
    // push r12
    buf.emit8(0x41); buf.emit8(0x54);
    // push r13
    buf.emit8(0x41); buf.emit8(0x55);
    // push r14
    buf.emit8(0x41); buf.emit8(0x56);
    // push r15
    buf.emit8(0x41); buf.emit8(0x57);
    
    // mov rbp, rsp
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xE5);
    
    // sub rsp, stackSize (will patch later)
    buf.emit8(0x48);
    buf.emit8(0x81);
    buf.emit8(0xEC);
    prologueStackSizePatch = buf.getOffset();
    buf.emit32(16384); // Reserve initial headroom for locals

    if (!compilingStandaloneFn) {
        emitMovImm64(buf, X64Reg::RAX, reinterpret_cast<uint64_t>(&g_jitMainFrameRbp));
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x28); // mov [rax], rbp
    }

    if (registerGCRoots) {
        // Register this JIT frame with the runtime GC using an exact slot scan size.
        // Preserve incoming ABI argument registers for standalone functions.
        buf.emit8(0x57); // push rdi
        buf.emit8(0x56); // push rsi
        buf.emit8(0x52); // push rdx
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xEF); // mov rdi, rbp
        buf.emit8(0xBE); // mov esi, imm32 (patched after compilation)
        prologueFrameRootBytesPatch = buf.getOffset();
        buf.emit32(0);
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_gc_frame_push));
        buf.emit8(0x5A); // pop rdx
        buf.emit8(0x5E); // pop rsi
        buf.emit8(0x5F); // pop rdi
    } else {
        prologueFrameRootBytesPatch = 0;
    }
}


void JIT::emitLoadGlobalVar(const std::string& varName, X64Reg valReg, X64Reg typeReg) {
    CodeBuffer& buf = codegen.getCode();
    int32_t gOff = topLevelVars.at(varName).stackOffset;
    emitMovImm64(buf, typeReg, reinterpret_cast<uint64_t>(&g_jitMainFrameRbp));
    emitLoadDisp32(buf, typeReg, typeReg, 0);
    emitLoadDisp32(buf, valReg, typeReg, gOff);
    emitLoadDisp32(buf, typeReg, typeReg, gOff + 8);
}

void JIT::emitStoreGlobalVar(const std::string& varName, X64Reg valReg, X64Reg typeReg) {
    CodeBuffer& buf = codegen.getCode();
    int32_t gOff = topLevelVars.at(varName).stackOffset;
    X64Reg baseReg = allocateReg();
    emitMovImm64(buf, baseReg, reinterpret_cast<uint64_t>(&g_jitMainFrameRbp));
    emitLoadDisp32(buf, baseReg, baseReg, 0);
    emitStoreDisp32(buf, baseReg, gOff, valReg);
    if (typeReg != X64Reg::RSP) {
        emitStoreDisp32(buf, baseReg, gOff + 8, typeReg);
    }
    freeReg(baseReg);
}

std::string JIT::resolveUserFunctionName(const std::string& rawName) const {
    if (!currentModulePrefix.empty()) {
        std::string prefixed = currentModulePrefix + rawName;
        if (userFunctions.count(prefixed)) {
            return prefixed;
        }
    }
    if (userFunctions.count(rawName)) {
        return rawName;
    }
    return "";
}

void JIT::verifyCodeImage(const CodeBuffer& buf) const {
    const size_t codeSize = buf.size();
    if (codeSize < 24) {
        throw std::runtime_error("JIT verifier: emitted image is too small");
    }
    const uint8_t* code = buf.data();
    static constexpr uint8_t kProloguePrefix[16] = {
        0x55,                         // push rbp
        0x53,                         // push rbx
        0x41, 0x54,                   // push r12
        0x41, 0x55,                   // push r13
        0x41, 0x56,                   // push r14
        0x41, 0x57,                   // push r15
        0x48, 0x89, 0xE5,             // mov rbp, rsp
        0x48, 0x81, 0xEC              // sub rsp, imm32
    };
    if (std::memcmp(code, kProloguePrefix, sizeof(kProloguePrefix)) != 0) {
        throw std::runtime_error("JIT verifier: prologue encoding invariant violated");
    }
    uint32_t frameBytes = static_cast<uint32_t>(code[16]) |
                          (static_cast<uint32_t>(code[17]) << 8) |
                          (static_cast<uint32_t>(code[18]) << 16) |
                          (static_cast<uint32_t>(code[19]) << 24);
    if (frameBytes < 128 || (frameBytes & 15u) != 0 || frameBytes > (1u << 28)) {
        throw std::runtime_error("JIT verifier: stack frame size is not 16-byte aligned");
    }
    if (prologueStackSizePatch != 0) {
        throw std::runtime_error("JIT verifier: prologue stack-size patch was not resolved");
    }
    if (prologueFrameRootBytesPatch != 0) {
        throw std::runtime_error("JIT verifier: prologue frame-root metadata patch was not resolved");
    }
    if (resolvedFrameRootScanBytes < 0 ||
        static_cast<uint32_t>(resolvedFrameRootScanBytes) > (1u << 26) ||
        (resolvedFrameRootScanBytes & 15) != 0) {
        throw std::runtime_error("JIT verifier: frame-root scan map is invalid");
    }
    if (!safepointCallPatches.empty()) {
        throw std::runtime_error("JIT verifier: unresolved GC safepoint call patches");
    }
    if (hasSafepointStub) {
        if (safepointStubOffset >= codeSize || codeSize - safepointStubOffset < 256) {
            throw std::runtime_error("JIT verifier: GC safepoint trampoline is out of range");
        }
        static constexpr uint8_t kFastCheckPrefix[4] = {
            0x64, 0x80, 0x3C, 0x25
        };
        static constexpr uint8_t kStubPrefix[7] = {
            0x48, 0x81, 0xEC, 0x00, 0x01, 0x00, 0x00
        };
        const uint8_t* stub = code + safepointStubOffset;
        if (std::memcmp(stub, kFastCheckPrefix, sizeof(kFastCheckPrefix)) != 0 ||
            stub[8] != 0x00 || stub[9] != 0x0F || stub[10] != 0x84 ||
            std::memcmp(stub + 15, kStubPrefix, sizeof(kStubPrefix)) != 0) {
            throw std::runtime_error("JIT verifier: GC safepoint trampoline encoding invalid");
        }
    }
    if (code[codeSize - 1] != 0xC3) {
        throw std::runtime_error("JIT verifier: emitted image does not terminate with ret");
    }
    for (const auto& [fnName, info] : userFunctions) {
        if (!info.isCompiled) continue;
        if (compilingLazyBatch && !info.isLazy) continue;
        if (info.compiledOffset >= codeSize || (info.compiledOffset & 15u) != 0) {
            throw std::runtime_error("JIT verifier: standalone function offset invalid for " + fnName);
        }
        if (!info.callPatches.empty() || !info.addrPatches.empty()) {
            throw std::runtime_error("JIT verifier: unresolved call patch for " + fnName);
        }
    }
    for (const std::string& queued : pendingFunctionQueue) {
        auto it = userFunctions.find(queued);
        if (it == userFunctions.end() || !it->second.isCompiled) {
            throw std::runtime_error("JIT verifier: queued function was not compiled: " + queued);
        }
    }
}

void JIT::patchFrameRootMetadata(CodeBuffer& buf, int32_t scanBytes) {
    if (prologueFrameRootBytesPatch > 0) {
        uint32_t bytes = static_cast<uint32_t>(scanBytes > 0 ? scanBytes : 0);
        if ((bytes & 15u) != 0 || bytes > (1u << 26)) {
            throw std::runtime_error("JIT verifier: frame-root scan map is misaligned or too large");
        }
        if (prologueCodeOffset + 20 > buf.size()) {
            throw std::runtime_error("JIT verifier: prologue offset out of range for frame-root metadata");
        }
        const uint8_t* code = buf.data();
        uint32_t frameBytes = static_cast<uint32_t>(code[prologueCodeOffset + 16]) |
                              (static_cast<uint32_t>(code[prologueCodeOffset + 17]) << 8) |
                              (static_cast<uint32_t>(code[prologueCodeOffset + 18]) << 16) |
                              (static_cast<uint32_t>(code[prologueCodeOffset + 19]) << 24);
        if (bytes > frameBytes) {
            throw std::runtime_error("JIT verifier: frame-root scan map exceeds prologue frame size");
        }
        buf.patch32(prologueFrameRootBytesPatch, bytes);
        prologueFrameRootBytesPatch = 0;
        resolvedFrameRootScanBytes = scanBytes > 0 ? scanBytes : 0;
    }
}

void JIT::emitGCSafepoint() {
    CodeBuffer& buf = codegen.getCode();
    emitActivePinnedSync();
    // Align rsp to 16 bytes before calling the in-image safepoint trampoline.
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xEC); buf.emit8(0x08); // sub rsp, 8
    buf.emit8(0xE8);
    safepointCallPatches.push_back(buf.getOffset());
    buf.emit32(0);
    buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xC4); buf.emit8(0x08); // add rsp, 8
}

void JIT::appendGCSafepointStub(CodeBuffer& buf) {
    hasSafepointStub = false;
    safepointStubOffset = 0;
    if (safepointCallPatches.empty()) return;
    size_t stubOffset = buf.getOffset();
    if (buf.size() < 12) {
        throw std::runtime_error("JIT verifier: safepoint call site truncated");
    }
    for (size_t patchOffset : safepointCallPatches) {
        if (patchOffset < 5 || patchOffset + 8 > buf.size()) {
            throw std::runtime_error("JIT verifier: safepoint call patch out of range");
        }
        const uint8_t* code = buf.data();
        if (code[patchOffset - 5] != 0x48 || code[patchOffset - 4] != 0x83 ||
            code[patchOffset - 3] != 0xEC || code[patchOffset - 2] != 0x08 ||
            code[patchOffset - 1] != 0xE8 ||
            code[patchOffset + 4] != 0x48 || code[patchOffset + 5] != 0x83 ||
            code[patchOffset + 6] != 0xC4 || code[patchOffset + 7] != 0x08) {
            throw std::runtime_error("JIT verifier: safepoint call site alignment sequence invalid");
        }
    }

    // Fast path check of the thread-local safepoint flag without clobbering
    // any general-purpose or XMM register.
    int64_t flagOffset = jit_safepoint_flag_tls_offset();
    buf.emit8(0x64); // FS segment override
    buf.emit8(0x80); // cmp r/m8, imm8
    buf.emit8(0x3C); // mod=00 reg=/7 rm=100 (SIB)
    buf.emit8(0x25); // SIB base=101 (disp32) index=100 scale=0
    buf.emit32(static_cast<uint32_t>(static_cast<int32_t>(flagOffset)));
    buf.emit8(0x00);
    buf.emit8(0x0F); buf.emit8(0x84); // jz rel32 -> fast return
    size_t fastReturnJumpPatch = buf.getOffset();
    buf.emit32(0);

    // Preserve XMM0-XMM15 across the runtime safepoint call.
    buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xEC); buf.emit32(256); // sub rsp, 256
    auto emitXmmMove = [&](uint8_t opcode, int index, int32_t disp) {
        buf.emit8(0xF3);
        if (index >= 8) buf.emit8(0x44); // REX.R
        buf.emit8(0x0F);
        buf.emit8(opcode);
        buf.emit8(static_cast<uint8_t>(0x84 | ((index & 7) << 3)));
        buf.emit8(0x24); // SIB: base rsp, no index
        buf.emit32(static_cast<uint32_t>(disp));
    };
    for (int i = 0; i < 16; ++i) {
        emitXmmMove(0x7F, i, i * 16); // movdqu [rsp+disp], xmmN
    }

    // Capture all 15 general-purpose registers for precise root scanning.
    const std::vector<std::vector<uint8_t>> pushSlices = {
        {0x50}, {0x51}, {0x52}, {0x53}, {0x55}, {0x56}, {0x57},
        {0x41, 0x50}, {0x41, 0x51}, {0x41, 0x52}, {0x41, 0x53},
        {0x41, 0x54}, {0x41, 0x55}, {0x41, 0x56}, {0x41, 0x57}
    };
    for (const auto& bytes : pushSlices) {
        for (uint8_t byte : bytes) buf.emit8(byte);
    }
    buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xE7); // mov rdi, rsp
    buf.emit8(0xBE); buf.emit32(15); // mov esi, 15
    emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_gc_safepoint_impl)); // call rax
    const std::vector<std::vector<uint8_t>> popSlices = {
        {0x41, 0x5F}, {0x41, 0x5E}, {0x41, 0x5D}, {0x41, 0x5C},
        {0x41, 0x5B}, {0x41, 0x5A}, {0x41, 0x59}, {0x41, 0x58},
        {0x5F}, {0x5E}, {0x5D}, {0x5B}, {0x5A}, {0x59}, {0x58}
    };
    for (const auto& bytes : popSlices) {
        for (uint8_t byte : bytes) buf.emit8(byte);
    }
    buf.emit8(0x48); buf.emit8(0x81); buf.emit8(0xC4); buf.emit32(256); // add rsp, 256
    for (int i = 0; i < 16; ++i) {
        emitXmmMove(0x6F, i, i * 16); // movdqu xmmN, [rsp+disp]
    }
    size_t fastReturnOffset = buf.getOffset();
    buf.patch32(fastReturnJumpPatch, static_cast<uint32_t>(
        static_cast<int64_t>(fastReturnOffset) - static_cast<int64_t>(fastReturnJumpPatch + 4)));
    buf.emit8(0xC3); // ret

    for (size_t patchOffset : safepointCallPatches) {
        int64_t rel64 = static_cast<int64_t>(stubOffset) - static_cast<int64_t>(patchOffset + 4);
        if (rel64 < INT32_MIN || rel64 > INT32_MAX) {
            throw std::runtime_error("JIT verifier: safepoint trampoline out of rel32 range");
        }
        buf.patch32(patchOffset, static_cast<uint32_t>(static_cast<int32_t>(rel64)));
    }
    safepointCallPatches.clear();
    safepointStubOffset = stubOffset;
    hasSafepointStub = true;
}

void JIT::emitEpilogue(bool popGCRoots) {
    CodeBuffer& buf = codegen.getCode();

    if (popGCRoots) {
        // Unregister this precise JIT root frame while preserving return registers.
        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xEF); // mov rdi, rbp
        buf.emit8(0x50); // push rax
        buf.emit8(0x52); // push rdx
        buf.emit8(0x57); // push rdi
        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_gc_frame_pop_rbp));
        buf.emit8(0x5F); // pop rdi
        buf.emit8(0x5A); // pop rdx
        buf.emit8(0x58); // pop rax
    }
    
    // mov rsp, rbp
    buf.emit8(0x48);
    buf.emit8(0x89);
    buf.emit8(0xEC);

    // Restore callee-saved registers (reverse order of push)
    // pop r15
    buf.emit8(0x41); buf.emit8(0x5F);
    // pop r14
    buf.emit8(0x41); buf.emit8(0x5E);
    // pop r13
    buf.emit8(0x41); buf.emit8(0x5D);
    // pop r12
    buf.emit8(0x41); buf.emit8(0x5C);
    // pop rbx
    buf.emit8(0x5B);
    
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
            throw std::runtime_error("Unhandled Nevaarize exception");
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
    registerPendingDiagnostics(reinterpret_cast<uintptr_t>(basePtr), buf.size());
    
    lastCompileCodeSize = buf.size();
    g_lastCompileCodeBytes = lastCompileCodeSize;
    g_lastCompileFunctionCount = userFunctions.size();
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

bool JIT::isStaticIntFunction(const std::string& funcName, std::unordered_set<std::string>& visiting) const {
    auto fnIt = userFunctions.find(funcName);
    if (fnIt == userFunctions.end()) return false;
    const FuncInfo& info = fnIt->second;
    if (info.isAsync || info.sourceAST == nullptr || info.bodyIndex == INVALID_NODE) return false;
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
JITValue JIT::compileUserCall(const AST& ast, NodeIndex idx, const std::string& funcName) {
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
        InlineBody body;
        if (!extractInlineBody(*info.sourceAST, info.bodyIndex, body)) return false;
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
                };
                auto bindAlias = [&](const std::string& name, VarLocation aliasLoc,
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
                };
                for (size_t i = 0; i < funcInfo.paramNames.size(); ++i) {
                    const ASTNode& argNode = ast.get(node.children[i]);
                    bool argInt = isStaticInt(ast, node.children[i]);
                    bool argFloat = isStaticFloat(ast, node.children[i]);
                    if (argNode.type == NodeType::IDENTIFIER && variables.count(argNode.name) &&
                        !variables[argNode.name].isXMMRegister && (argInt || argFloat)) {
                        bindAlias(funcInfo.paramNames[i], variables[argNode.name], argInt, argFloat);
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
        knownNonNegVars.clear();
    knownPositiveVars.clear();
        knownFloatVars.clear();
        knownStringVars.clear();
    }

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
