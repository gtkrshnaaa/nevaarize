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
    if (pendingDiagnosticSpans.size() >= 2000000) return;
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

void JIT::registerPendingDiagnostics(uintptr_t base, size_t size) {
    if (pendingDiagnosticSpans.empty()) return;
    std::vector<JitDiagnosticSpan> spans;
    spans.swap(pendingDiagnosticSpans);
    uint64_t id = DiagnosticRegistry::instance().registerImage(base, size, std::move(spans));
    if (id != 0) diagnosticImageIds.push_back(id);
}

void JIT::registerCachedDiagnostics(uintptr_t base, size_t size,
                                    const std::vector<JitDiagnosticSpan>& spans) {
    if (spans.empty()) return;
    std::vector<JitDiagnosticSpan> owned(spans.begin(), spans.end());
    uint64_t id = DiagnosticRegistry::instance().registerImage(base, size, std::move(owned));
    if (id != 0) diagnosticImageIds.push_back(id);
}

} // namespace nevaarize
