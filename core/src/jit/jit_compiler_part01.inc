#include "jit_internal.hpp"
#include "astOptimizer.hpp"
#include "memory_trim.hpp"
#include "code_layout.hpp"
#include "stdio_io.hpp"
#include "console.hpp"
#include "profile.hpp"
#include <mutex>

void* g_jitMainFrameRbp = nullptr;

namespace nevaarize {
JIT* g_activeLazyJit = nullptr;
namespace {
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
    delete execMem;
    execMem = nullptr;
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
    char error[160];
    error[0] = '\0';
    JITLazyResult result{0, 0};
    try {
        result = g_activeLazyJit->invokeLazy(fnId, argsBuf, argCount);
    } catch (const std::exception& e) {
        size_t pos = 0;
        const char* source = e.what();
        while (source && *source && pos + 1 < sizeof(error)) error[pos++] = *source++;
        error[pos] = '\0';
    } catch (...) {
        const char* source = "Lazy JIT compilation failed";
        size_t pos = 0;
        while (*source && pos + 1 < sizeof(error)) error[pos++] = *source++;
        error[pos] = '\0';
    }
    if (error[0]) jit_raise_runtime_error(error);
    return result;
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
    ExecutableMemory* initialImage = execMem;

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
        nevaarize::trimExecutableCodePages();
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
    if (nevaarize::profile::g_profileActive.load(std::memory_order_relaxed)) {
        std::vector<std::pair<std::string, uint64_t>> profileOffsets;
        for (const std::string& lazyName : lazyFunctionNames) {
            auto lazyIt = userFunctions.find(lazyName);
            if (lazyIt != userFunctions.end() && lazyIt->second.isCompiled) {
                profileOffsets.emplace_back(lazyName, static_cast<uint64_t>(lazyIt->second.compiledOffset));
            }
        }
        nevaarize::profile::registerJitSymbols(
            reinterpret_cast<uintptr_t>(lazyBase), buf.size(), profileOffsets);
    }
    registerPendingDiagnostics(reinterpret_cast<uintptr_t>(lazyBase), buf.size());
    currentEmitBase = initialBase;
    compilingLazyBatch = false;
    g_jitPublicationEpoch.fetch_add(1, std::memory_order_seq_cst);
    for (const std::string& name : lazyFunctionNames) {
        auto it = userFunctions.find(name);
        if (it == userFunctions.end()) continue;
        FuncInfo& fi = it->second;
        if (fi.lazySlot && fi.isCompiled) {
            __atomic_store_n(fi.lazySlot,
                reinterpret_cast<uint64_t>(lazyBase + fi.compiledOffset),
                __ATOMIC_RELEASE);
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
    jitOwnedPtrVars.clear();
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
    nevaarize::trimExecutableCodePages();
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
    size_t prologueOff = 0;
    static constexpr uint8_t kFastPathLead[5] = {
        0x48, 0x85, 0xF6, // test rsi, rsi
        0x0F, 0x84        // je rel32
    };
    static constexpr uint8_t kFastPathMid[9] = {
        0x48, 0x8B, 0x4F, 0x08, // mov rcx, [rdi + 8]
        0x48, 0x85, 0xC9,       // test rcx, rcx
        0x0F, 0x85              // jne rel32
    };
    if (codeSize >= 46 &&
        std::memcmp(code, kFastPathLead, sizeof(kFastPathLead)) == 0 &&
        std::memcmp(code + 9, kFastPathMid, sizeof(kFastPathMid)) == 0) {
        int32_t d1 = 0;
        int32_t d2 = 0;
        std::memcpy(&d1, code + 5, sizeof(d1));
        std::memcpy(&d2, code + 18, sizeof(d2));
        const int64_t t1 = 9 + static_cast<int64_t>(d1);
        const int64_t t2 = 22 + static_cast<int64_t>(d2);
        if (t1 == t2 && t1 > 22 && static_cast<size_t>(t1) + 24 <= codeSize) {
            prologueOff = static_cast<size_t>(t1);
        }
    }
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
    if (std::memcmp(code + prologueOff, kProloguePrefix, sizeof(kProloguePrefix)) != 0) {
        throw std::runtime_error("JIT verifier: prologue encoding invariant violated");
    }
    uint32_t frameBytes = static_cast<uint32_t>(code[prologueOff + 16]) |
                          (static_cast<uint32_t>(code[prologueOff + 17]) << 8) |
                          (static_cast<uint32_t>(code[prologueOff + 18]) << 16) |
                          (static_cast<uint32_t>(code[prologueOff + 19]) << 24);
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
    
