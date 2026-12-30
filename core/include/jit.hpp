/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * JIT.hpp - Nevaarize Native Compiler
 *
 * Compiles Nevaarize AST directly to Linux x86-64 machine code.
 * This is the default execution engine for Nevaarize.
 */

#ifndef NEVAARIZE_JIT_HPP
#define NEVAARIZE_JIT_HPP

#include "ast.hpp"
#include "diagnostics.hpp"
#include "codeGen.hpp"
#include "value.hpp"
#include "gc.hpp"
#include "lazySource.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace nevaarize {
void jitSetDumpAsm(bool enabled);
void jitGetLastCompileStats(uint64_t& codeBytes, uint64_t& functionCount);
}

namespace nevaarize {

/**
 * Compiled function type.
 */
using CompiledFunc = int64_t (*)();

struct JITLazyResult {
    int64_t value;
    int64_t type;
};

/**
 * Variable location in compiled code.
 * Supports GPR pinning (isRegister) and XMM pinning (isXMMRegister).
 */
struct VarLocation {
    int32_t stackOffset = 0;      // Base offset (value at offset, type at offset+8)
    bool isRegister = false;      // Pinned to a general-purpose register
    bool isXMMRegister = false;   // Pinned to an XMM register (for float variables)
    X64Reg reg = X64Reg::RAX;     // GPR or XMM register depending on which flag is set
    std::string structType;       // Known struct type name if bound to a struct variable
};

/**
 * JIT Value representation during compilation.
 * Holds register for value bits and register for type tag.
 */
struct JITValue {
    X64Reg valueReg = X64Reg::RSP;
    X64Reg typeReg = X64Reg::RSP;
};

/**
 * Native Compiler for Nevaarize.
 * Compiles AST directly to executable Linux x86-64 machine code.
 */
class JIT {
public:
    JIT();
    ~JIT();

    /**
     * Compile a full program to native code.
     * This is the main entry point for compilation.
     */
    CompiledFunc compile(const AST& ast);

    /**
     * Compile a for loop to native code.
     */
    CompiledFunc compileForLoop(const AST& ast, NodeIndex forNode,
                                 int64_t start, int64_t end);

    /**
     * Compile an expression to native code.
     */
    CompiledFunc compileExpression(const AST& ast, NodeIndex exprNode);

    /**
     * Execute compiled code and return result.
     */
    int64_t execute(CompiledFunc fn);

    /**
     * Set the source file directory for resolving relative import paths.
     */
    void setSourceDir(const std::string& dir) { sourceDir = dir; }
    void setSourcePath(const std::string& path) { sourcePath = path; }
    friend void jitSetDumpAsm(bool enabled);
    friend void jitGetLastCompileStats(uint64_t& codeBytes, uint64_t& functionCount);
    friend void jitMaterializeDeferredDiagnostics();

    void setLazyFunctions(std::vector<LazyFunctionSpec> specs);

    JITLazyResult invokeLazy(int64_t fnId, void* argsBuf, int64_t argCount);

    bool loadTopLevelCache(const std::string& scriptPath);
    bool saveTopLevelCache(const std::string& scriptPath);
    CompiledFunc cachedEntryPoint() const {
        return execMem ? execMem->getFunction<CompiledFunc>(0) : nullptr;
    }

    /**
     * Check if a loop can be compiled directly.
     */
    bool canCompileLoop(const AST& ast, NodeIndex forNode);

    /**
     * Enable or disable interactive REPL execution mode.
     */
    void setReplMode(bool enable) { isReplMode = enable; }
    bool getReplMode() const { return isReplMode; }

    /**
     * Reset all persistent REPL state (variables, functions, aliases).
     */
    void resetReplState();

    /**
     * Retain an AST to keep function AST nodes alive across REPL turns.
     */
    void retainReplAST(std::shared_ptr<AST> ast) { replASTHistory.push_back(std::move(ast)); }

    /**
     * Toggle compiler optimization passes (constant folding, static type specialization, loop pinning).
     */
    void setDisableOptimizations(bool disabled) { disableOptimizations = disabled; }

private:
    ExecutableMemory* execMem = nullptr;
    std::vector<std::unique_ptr<char[]>> mapLiteralImages;
    CodeGenerator codegen;
    struct InlineArrayInfo {
        int maxLen = 0;
        bool allInt = false;
        bool slotsAllocated = false;
        std::vector<std::pair<int32_t, int32_t>> slots;
        int32_t lenSlot = 0;
    };
    std::unordered_map<std::string, InlineArrayInfo> inlineArrays;
    std::unordered_map<std::string, VarLocation> variables;
    int32_t stackSize;
    int32_t nextStackSlot;
    size_t prologueStackSizePatch = 0;
    size_t prologueFrameRootBytesPatch = 0;
    size_t prologueCodeOffset = 0;
    int32_t resolvedFrameRootScanBytes = -1;
    size_t safepointStubOffset = 0;
    bool hasSafepointStub = false;
    std::vector<size_t> safepointCallPatches;

    // REPL state
    bool isReplMode = false;
    struct REPLVariable {
        int64_t value = 0;
        int64_t type = 3; // NIL
    };
    std::unordered_map<std::string, std::shared_ptr<REPLVariable>> replVariables;
    std::vector<std::shared_ptr<AST>> replASTHistory;

    void emitReplPrint(JITValue val);
    
    // User function storage
    struct FuncInfo {
        NodeIndex bodyIndex = INVALID_NODE;
        std::vector<std::string> paramNames;
        std::vector<TypeExpr> paramTypes;
        TypeExpr returnType;
        bool isTyped = false;
        size_t compiledOffset = 0;
        bool isCompiled = false;
        bool isAsync = false;
        bool queued = false;
        bool scalarOnly = false;
        bool isLazy = false;
        int lazyIndex = -1;
        bool lazyGlobalsCaptured = false;
        size_t lazyTrampolineOffset = 0;
        size_t lazyHandlerOffset = 0;
        uint64_t* lazySlot = nullptr;
        const AST* sourceAST = nullptr;  // Which AST contains this function (nullptr = currentAST)
        std::string modulePrefix;
        std::vector<size_t> callPatches; // rel32 CALL offsets for standalone calls
        std::vector<size_t> addrPatches; // 64-bit address patches for async spawns
        std::vector<size_t> recursiveCallPatches;
        std::unordered_set<std::string> visibleGlobals;
        int32_t startStackSlot = 0;
        uint8_t requestFieldMask = 0x3F;
        bool hasConstantReturn = false;
        std::string constantReturn;
    };
    std::unordered_map<std::string, FuncInfo> userFunctions;
    std::unordered_map<std::string, VarLocation> topLevelVars;
    std::unordered_set<std::string> activeVisibleGlobals;
    std::unordered_set<std::string> visibleGlobalReads;
    std::vector<std::string> pendingFunctionQueue;
    std::vector<std::unique_ptr<char[]>> mapLiteralTemplates;
    bool compilingStandaloneFn = false;
    bool currentFunctionScalarOnly = false;
    bool currentFunctionHasTry = true;
    bool disableOptimizations = false;
    bool allowFloatReassociation = false;
    std::string currentModulePrefix;
    std::vector<LazyFunctionSpec> lazySpecs;
    std::string cachedSourcePath;
    std::vector<std::string> lazyFunctionNames;
    std::unique_ptr<uint64_t[]> lazyBulkSlots;
    std::vector<std::unique_ptr<uint64_t>> lazySlotStorage;
    std::vector<std::unique_ptr<AST>> lazyAstStorage;
    std::vector<std::unique_ptr<ExecutableMemory>> lazyImages;
    uint8_t* currentEmitBase = nullptr;
    bool compilingLazyBatch = false;
    bool lazyBatchBuilt = false;
    void ensureLazyTrampoline(const std::string& funcName, FuncInfo& info);
    void ensureLazyBatchBuilt();
    
    // Struct storage
    struct StructInfo {
        int64_t structId = 0;
        std::vector<std::string> fieldNames;
        std::vector<TypeExpr> fieldTypes;
        size_t size = 0;
    };
    std::unordered_map<std::string, StructInfo> structs;
    int64_t nextStructId = 1;
    
    // Module storage (for IMPORT_FILE)
    struct ModuleInfo {
        std::string filePath;
        std::unordered_map<std::string, NodeIndex> exportedFunctions;
        std::unordered_map<std::string, int32_t> exportedVariables;
    };
    std::unordered_map<std::string, ModuleInfo> modules;
    std::unordered_set<std::string> importedFiles;
    std::unordered_map<std::string, AST> importedASTs;  // Store imported ASTs
    
    std::unordered_map<std::string, std::string> stdlibAliases;
    std::unordered_set<std::string> currentlyCompiling;
    const AST* currentAST;
    bool inFunctionCall;

    // Compile-time type tracking for optimization
    std::unordered_set<std::string> knownIntVars;
    std::unordered_set<std::string> knownNonNegVars;
    std::unordered_set<std::string> jitOwnedPtrVars;
    std::unordered_set<std::string> knownPositiveVars;
    std::unordered_set<std::string> knownArrayVars;
    std::unordered_set<std::string> knownIntArrayVars;
    std::unordered_set<std::string> knownPackedIntArrayVars;
    std::unordered_set<std::string> knownInt64ArrayVars;
    std::unordered_set<std::string> knownMapVars;
    std::unordered_set<std::string> knownFloatVars;
    std::unordered_set<std::string> knownStringVars;
    std::unordered_map<std::string, std::string> knownStructVars;
    std::function<void()> activePinnedSync;

    // Source file directory for resolving relative import paths
    std::string sourceDir;
    std::string sourcePath;

    struct DiagnosticSpanGuard {
        JIT& jit;
        const AST& ast;
        const ASTNode& node;
        size_t startOffset;
        DiagnosticSpanGuard(JIT& owner, const AST& sourceAst, const ASTNode& sourceNode);
        ~DiagnosticSpanGuard();
    };
    uint32_t mainFileId = 0;
    uint32_t topLevelFunctionId = 0;
    uint32_t currentDiagnosticFunctionId = 0;
    uint32_t currentInlineContextId = 0;
    std::unordered_map<const AST*, uint32_t> astFileIds;
    std::unordered_map<const AST*, int32_t> astLineOffsets;
    std::unordered_map<std::string, uint32_t> functionNameIds;
    std::vector<JitDiagnosticSpan> pendingDiagnosticSpans;
    std::vector<JitDiagnosticSpan> lastDiagnosticSpans;
    std::vector<uint64_t> diagnosticImageIds;
    std::vector<uint8_t> pendingCachedDiagnosticBlob;
    uintptr_t pendingCachedDiagnosticBase = 0;
    size_t pendingCachedDiagnosticSize = 0;
    bool pendingCachedDiagnostics = false;
    bool materializingCachedDiagnostics = false;
    void materializeCachedDiagnostics();
    void resetDiagnosticImageState();
    void noteAstSource(const AST* ast, const std::string& path, int32_t lineOffset);
    uint32_t functionDiagnosticId(const std::string& name);
    uint32_t fileIdForAst(const AST& ast);
    int32_t lineOffsetForAst(const AST& ast);
    std::string sourceLocationFor(const AST& ast, const ASTNode& node);
    void recordDiagnosticSpan(const AST& ast, const ASTNode& node, size_t startOffset,
                              size_t endOffset);
    void registerPendingDiagnostics(uintptr_t base, size_t size, bool keepSpansForCache = false);

    // Jump patches for return statements inside inlined function bodies
    std::vector<size_t> inlinedReturnPatches;
    std::vector<NodeIndex> activeFinallyBlocks;
    size_t tryFrameDepth = 0;

    struct LoopContext {
        std::vector<size_t> breakPatches;
        std::vector<size_t> continuePatches;
        size_t finallyDepth = 0;
        size_t tryDepth = 0;
    };
    std::vector<LoopContext> loopStack;

    // XMM register pinning for float variables in hot loops
    bool xmmInUse[8];  // XMM0-XMM7 usage tracking
    std::unordered_map<std::string, X64Reg> hoistedFloatConstants; // constant value -> pinned XMM reg

    // Code generation helpers
    void emitPrologue(bool registerGCRoots = true);
    void emitEpilogue(bool popGCRoots = true);
    void emitGCSafepoint();
    void emitActivePinnedSync() {
        if (activePinnedSync) activePinnedSync();
    }
    void appendGCSafepointStub(CodeBuffer& buf);
    void patchFrameRootMetadata(CodeBuffer& buf, int32_t scanBytes);
    void verifyCodeImage(const CodeBuffer& buf) const;
    X64Reg allocateReg();
    void freeReg(X64Reg reg);
    bool allocateXMMReg(X64Reg& out);
    void emitMovRegReg(X64Reg dst, X64Reg src);
    void freeXMMReg(X64Reg reg);
    int32_t allocateStackSlot();

    // AST compilation - expressions
    JITValue compileExpr(const AST& ast, NodeIndex idx);
    bool isStaticInt(const AST& ast, NodeIndex idx) const;
    bool isStaticNonNegative(const AST& ast, NodeIndex idx) const;
    bool isStaticPositive(const AST& ast, NodeIndex idx) const;
    bool isStaticFloat(const AST& ast, NodeIndex idx) const;
    void invalidateLoopStaticTypes(const AST& ast, NodeIndex bodyIdx);
    bool isPureAdditiveFloatAccum(const AST& ast, NodeIndex bodyIdx, const std::string& varName) const;
    
    // AST compilation - statements
    void compileStatement(const AST& ast, NodeIndex idx);
    void compileAssignment(const AST& ast, NodeIndex idx);
    void compileBlock(const AST& ast, NodeIndex idx);
    void compileIf(const AST& ast, NodeIndex idx);
    void compileWhile(const AST& ast, NodeIndex idx);
    void compileFor(const AST& ast, NodeIndex idx);
    void compileBreakOrContinue(const AST& ast, bool isBreak);
    void compileReturn(const AST& ast, NodeIndex idx);
    void compileTryCatch(const AST& ast, NodeIndex idx);
    void compileThrow(const AST& ast, NodeIndex idx);
    void compileCall(const AST& ast, NodeIndex idx);
    void compileFuncDecl(const AST& ast, NodeIndex idx, bool isAsync = false);
    JITValue compileUserCall(const AST& ast, NodeIndex idx, const std::string& funcName,
                         bool emitEntrySafepoint = false);
    void compileStandaloneFunction(const std::string& funcName);
    void emitLoadGlobalVar(const std::string& varName, X64Reg valReg, X64Reg typeReg);
    void emitStoreGlobalVar(const std::string& varName, X64Reg valReg, X64Reg typeReg);
    bool isVisibleGlobal(const std::string& name) const {
        return compilingStandaloneFn && activeVisibleGlobals.count(name) > 0 && topLevelVars.count(name) > 0;
    }
    std::string resolveUserFunctionName(const std::string& rawName) const;
    bool analyzeScalarFunction(const std::string& funcName, std::unordered_set<std::string>& visiting);
    bool analyzeScopedAllocation(const std::string& funcName, const FuncInfo& info);
    void analyzeInlineArrays(const AST& ast, NodeIndex bodyIndex, const std::vector<std::string>& params);
    void ensureInlineArraySlots(const std::string& name);
    bool isPureInlineFunction(const std::string& funcName, std::unordered_set<std::string>& visiting);
    bool isStaticIntFunction(const std::string& funcName, std::unordered_set<std::string>& visiting) const;
    std::unordered_map<std::string, bool> scalarFunctionCache;
    std::unordered_map<std::string, bool> scopedAllocationCache;
    JITValue emitNativeCall(uint64_t fnPtr, const std::vector<int32_t>& argSlots, int64_t returnType, bool needSafepoint = true);
    bool emitRuntimeCall(CodeBuffer& buf, uint64_t fnPtr);
    void emitCallAddress(CodeBuffer& buf, uint64_t fnPtr);
    
    // Native function call emission
    void emitPrintInt(X64Reg valueReg);
    void emitPrintIntNoNewline(X64Reg valueReg);
    void emitPrintMapNoNewline(X64Reg valueReg);
    void emitPrintArrayNoNewline(X64Reg valueReg);
    void emitPrintString(const std::string& str);
    void emitPrintStringNoNewline(const std::string& str);
    void emitPrintSpace();
    void emitPrintNewline();

    struct SpilledRegEntry {
        X64Reg reg;
        int32_t stackSlot;
    };

    // Register allocation state
    bool regInUse[16];
    bool regPinned[16];
    std::vector<X64Reg> regAllocOrder;
    std::vector<SpilledRegEntry> spilledRegStack;
    void resetRegAllocator();
    size_t lastCompileCodeSize = 0;
    std::vector<std::string> lastImmortalStrings;
    uint64_t lastArenaUsedAfter = 0;
    std::vector<std::pair<size_t, uint64_t>> runtimeCallSites;
    bool topLevelFunctionAddressRefs = false;
    std::vector<uint8_t> cachedMetadata;
    bool pendingCachedMetadata = false;
    void materializeCachedState();
    bool readCachedMetadataBlob(std::vector<uint8_t>& out) const;
};

} // namespace nevaarize

// Global JIT runtime state
extern thread_local bool in_jit_execution;

// Hardware trap initialization (called from main)
void setup_hardware_traps();

/**
 * RAII guard to safely transition from JIT execution to C++ runtime.
 * This prevents siglongjmp from bypassing C++ destructors and leaking memory.
 */
inline std::atomic<uint64_t> g_jitPublicationEpoch{0};

struct JITExecutionGuard {
    bool was_in_jit;
    JITExecutionGuard() {
        was_in_jit = in_jit_execution;
        in_jit_execution = false;
        nevaarize::nvaGcRuntimeGuardDepth++;
        const uint64_t epoch = g_jitPublicationEpoch.load(std::memory_order_acquire);
#if defined(__GNUC__) || defined(__clang__)
        __asm__ __volatile__("" : : "r"(epoch));
#else
        (void)epoch;
#endif
    }
    ~JITExecutionGuard() {
        if (nevaarize::nvaGcRuntimeGuardDepth > 0) {
            nevaarize::nvaGcRuntimeGuardDepth--;
        }
        in_jit_execution = was_in_jit;
    }
};

#endif // NEVAARIZE_JIT_HPP
