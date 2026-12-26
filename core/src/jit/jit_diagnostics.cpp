#include "jit_internal.hpp"

namespace nevaarize {

JIT::DiagnosticSpanGuard::DiagnosticSpanGuard(JIT& owner, const AST& sourceAst,
                                              const ASTNode& sourceNode)
    : jit(owner)
    , ast(sourceAst)
    , node(sourceNode)
    , startOffset(jit.codegen.getCode().getOffset()) {}

JIT::DiagnosticSpanGuard::~DiagnosticSpanGuard() {
    jit.recordDiagnosticSpan(ast, node, startOffset, jit.codegen.getCode().getOffset());
}

void JIT::noteAstSource(const AST* ast, const std::string& path, int32_t lineOffset) {
    if (!ast) return;
    auto& registry = DiagnosticRegistry::instance();
    astFileIds[ast] = registry.internFile(path.empty() ? "<unknown>" : path);
    astLineOffsets[ast] = lineOffset;
}

uint32_t JIT::functionDiagnosticId(const std::string& name) {
    std::string key = name.empty() ? "<unknown>" : name;
    auto found = functionNameIds.find(key);
    if (found != functionNameIds.end()) return found->second;
    uint32_t id = DiagnosticRegistry::instance().internFunction(key);
    functionNameIds.emplace(key, id);
    return id;
}

void JIT::resetDiagnosticImageState() {
    for (uint64_t imageId : diagnosticImageIds) {
        DiagnosticRegistry::instance().unregisterImage(imageId);
    }
    diagnosticImageIds.clear();
    pendingDiagnosticSpans.clear();
    lastDiagnosticSpans.clear();
    pendingCachedDiagnosticBlob.clear();
    pendingCachedDiagnostics = false;
    pendingCachedDiagnosticBase = 0;
    pendingCachedDiagnosticSize = 0;
    const std::string path = sourcePath.empty() ? "<input>" : sourcePath;
    mainFileId = DiagnosticRegistry::instance().internFile(path);
    topLevelFunctionId = functionDiagnosticId("<top-level>");
    currentDiagnosticFunctionId = topLevelFunctionId;
    currentInlineContextId = 0;
}

uint32_t JIT::fileIdForAst(const AST& ast) {
    auto found = astFileIds.find(&ast);
    if (found != astFileIds.end()) return found->second;
    const std::string path = sourcePath.empty() ? "<input>" : sourcePath;
    uint32_t id = DiagnosticRegistry::instance().internFile(path);
    astFileIds[&ast] = id;
    return id;
}

int32_t JIT::lineOffsetForAst(const AST& ast) {
    auto found = astLineOffsets.find(&ast);
    return found != astLineOffsets.end() ? found->second : 0;
}

std::string JIT::sourceLocationFor(const AST& ast, const ASTNode& node) {
    uint32_t fileId = fileIdForAst(ast);
    std::string file = DiagnosticRegistry::instance().fileName(fileId);
    std::string out = file;
    out += ":";
    out += std::to_string(node.line + lineOffsetForAst(ast));
    out += ":";
    out += std::to_string(node.column);
    return out;
}

void JIT::recordDiagnosticSpan(const AST& ast, const ASTNode& node, size_t startOffset,
                               size_t endOffset) {
    if (endOffset <= startOffset) return;
    if (pendingDiagnosticSpans.size() >= 1024) return;
    auto fileIt = astFileIds.find(&ast);
    uint32_t fileId = fileIt != astFileIds.end() ? fileIt->second : mainFileId;
    if (fileId == 0) {
        const std::string path = sourcePath.empty() ? "<input>" : sourcePath;
        fileId = DiagnosticRegistry::instance().internFile(path);
        mainFileId = fileId;
    }
    auto lineIt = astLineOffsets.find(&ast);
    int32_t lineOffset = lineIt != astLineOffsets.end() ? lineIt->second : 0;
    uint32_t functionId = currentDiagnosticFunctionId != 0 ? currentDiagnosticFunctionId
                                                           : topLevelFunctionId;
    JitDiagnosticSpan span;
    span.startOffset = static_cast<uint32_t>(startOffset);
    span.endOffset = static_cast<uint32_t>(endOffset);
    span.line = node.line + lineOffset;
    span.column = node.column;
    span.fileId = fileId;
    span.functionId = functionId;
    span.inlineContextId = currentInlineContextId;
    pendingDiagnosticSpans.push_back(span);
}

void JIT::registerPendingDiagnostics(uintptr_t base, size_t size, bool keepSpansForCache) {
    if (pendingDiagnosticSpans.empty()) return;
    if (keepSpansForCache) lastDiagnosticSpans = pendingDiagnosticSpans;
    std::vector<JitDiagnosticSpan> spans;
    spans.swap(pendingDiagnosticSpans);
    spans.shrink_to_fit();
    uint64_t id = DiagnosticRegistry::instance().registerImage(base, size, std::move(spans));
    if (id != 0) diagnosticImageIds.push_back(id);
}

void JIT::materializeCachedDiagnostics() {
    if (!pendingCachedDiagnostics || materializingCachedDiagnostics) return;
    materializingCachedDiagnostics = true;
    auto clearPending = [&]() {
        pendingCachedDiagnosticBlob.clear();
        pendingCachedDiagnosticBlob.shrink_to_fit();
        pendingCachedDiagnostics = false;
        pendingCachedDiagnosticBase = 0;
        pendingCachedDiagnosticSize = 0;
        materializingCachedDiagnostics = false;
    };
    try {
        const uint8_t* data = pendingCachedDiagnosticBlob.data();
        const size_t endPos = pendingCachedDiagnosticBlob.size();
        size_t q = 0;
        auto pod = [&](auto& value) -> bool {
            using T = std::remove_reference_t<decltype(value)>;
            if (q > endPos || endPos - q < sizeof(T)) return false;
            std::memcpy(&value, data + q, sizeof(T));
            q += sizeof(T);
            return true;
        };
        uint32_t serializedFunctionCount = 0;
        if (!pod(serializedFunctionCount) || serializedFunctionCount == 0 ||
            serializedFunctionCount > 4096) {
            clearPending();
            return;
        }
        auto& diagnosticRegistry = DiagnosticRegistry::instance();
        uint32_t mainFileId = diagnosticRegistry.internFile(
            sourcePath.empty() ? "<input>" : sourcePath);
        std::vector<uint32_t> serializedFunctionIds;
        serializedFunctionIds.reserve(serializedFunctionCount);
        for (uint32_t i = 0; i < serializedFunctionCount; ++i) {
            uint32_t nameLength = 0;
            if (!pod(nameLength) || nameLength > 4096 || q > endPos || endPos - q < nameLength) {
                clearPending();
                return;
            }
            std::string name(reinterpret_cast<const char*>(data + q), nameLength);
            q += nameLength;
            serializedFunctionIds.push_back(diagnosticRegistry.internFunction(name));
        }
        uint32_t serializedContextCount = 0;
        if (!pod(serializedContextCount) || serializedContextCount > 200000) {
            clearPending();
            return;
        }
        std::vector<uint32_t> serializedContextIds(serializedContextCount + 1, 0);
        for (uint32_t i = 1; i <= serializedContextCount; ++i) {
            uint32_t parentIndex = 0, functionIndex = 0;
            int32_t line = 0, column = 0;
            if (!pod(parentIndex) || !pod(functionIndex) || !pod(line) || !pod(column) ||
                parentIndex >= i || functionIndex >= serializedFunctionCount) {
                clearPending();
                return;
            }
            uint32_t parentId = parentIndex == 0 ? 0 : serializedContextIds[parentIndex];
            serializedContextIds[i] = diagnosticRegistry.internInlineContext(
                parentId, serializedFunctionIds[functionIndex], line, column, mainFileId);
        }
        uint32_t diagnosticSpanCount = 0;
        if (!pod(diagnosticSpanCount) || diagnosticSpanCount > 2000000) {
            clearPending();
            return;
        }
        std::vector<JitDiagnosticSpan> cachedSpans;
        cachedSpans.reserve(diagnosticSpanCount);
        for (uint32_t i = 0; i < diagnosticSpanCount; ++i) {
            JitDiagnosticSpan span;
            uint32_t functionIndex = 0, contextIndex = 0;
            if (!pod(span.startOffset) || !pod(span.endOffset) ||
                !pod(span.line) || !pod(span.column) ||
                !pod(functionIndex) || !pod(contextIndex)) {
                clearPending();
                return;
            }
            if (span.endOffset <= span.startOffset ||
                span.endOffset > pendingCachedDiagnosticSize ||
                functionIndex >= serializedFunctionCount ||
                contextIndex > serializedContextCount) {
                clearPending();
                return;
            }
            span.fileId = mainFileId;
            span.functionId = serializedFunctionIds[functionIndex];
            span.inlineContextId = contextIndex == 0 ? 0 : serializedContextIds[contextIndex];
            cachedSpans.push_back(span);
        }
        if (q != endPos) {
            clearPending();
            return;
        }
        uintptr_t base = pendingCachedDiagnosticBase;
        size_t codeSize = pendingCachedDiagnosticSize;
        if (!cachedSpans.empty()) {
            uint64_t id = diagnosticRegistry.registerImage(base, codeSize, std::move(cachedSpans));
            if (id != 0) diagnosticImageIds.push_back(id);
        }
    } catch (...) {
    }
    clearPending();
}

void jitMaterializeDeferredDiagnostics() {
    if (g_activeLazyJit) g_activeLazyJit->materializeCachedDiagnostics();
}

} // namespace nevaarize
