#ifndef NEVAARIZE_DIAGNOSTICS_HPP
#define NEVAARIZE_DIAGNOSTICS_HPP

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nevaarize {

struct JitDiagnosticSpan {
    uint32_t startOffset = 0;
    uint32_t endOffset = 0;
    int32_t line = 0;
    int32_t column = 0;
    uint32_t fileId = 0;
    uint32_t functionId = 0;
    uint32_t inlineContextId = 0;
};

struct InlineDiagnosticContext {
    uint32_t parentId = 0;
    uint32_t functionId = 0;
    uint32_t fileId = 0;
    int32_t line = 0;
    int32_t column = 0;
};

struct RuntimeDiagnosticFrame {
    std::string file;
    std::string function;
    int32_t line = 0;
    int32_t column = 0;

    bool valid() const {
        return !function.empty() || line > 0;
    }
};

void jitMaterializeDeferredDiagnostics();

class DiagnosticRegistry {
public:
    static DiagnosticRegistry& instance();

    uint32_t internFile(const std::string& path);
    uint32_t internFunction(const std::string& name);
    uint32_t internInlineContext(uint32_t parentId, uint32_t functionId,
                                 int32_t line, int32_t column, uint32_t fileId);
    bool getInlineContext(uint32_t id, InlineDiagnosticContext& out) const;
    std::string functionName(uint32_t id) const;
    std::string fileName(uint32_t id) const;

    uint64_t registerImage(uintptr_t base, size_t size,
                           std::vector<JitDiagnosticSpan> spans);
    void unregisterImage(uint64_t id);

    bool lookupAddress(uintptr_t address, RuntimeDiagnosticFrame& out) const;
    std::vector<RuntimeDiagnosticFrame> captureStack(uintptr_t pcHint, uintptr_t spHint) const;
    std::string formatTrace(const std::vector<RuntimeDiagnosticFrame>& frames,
                            size_t maxFrames = 16) const;
    std::string diagnosticSuffix(uintptr_t pcHint, uintptr_t spHint) const;

private:
    DiagnosticRegistry();

    struct Image {
        uint64_t id = 0;
        uintptr_t base = 0;
        size_t size = 0;
        std::vector<JitDiagnosticSpan> spans;
    };

    mutable std::mutex mutex_;
    std::vector<std::string> files_;
    std::vector<std::string> functions_;
    std::vector<InlineDiagnosticContext> inlineContexts_;
    std::unordered_map<std::string, uint32_t> fileIds_;
    std::unordered_map<std::string, uint32_t> functionIds_;
    std::vector<Image> images_;
    uint64_t nextImageId_ = 1;

    bool appendFrameChainLocked(uintptr_t address,
                                std::vector<RuntimeDiagnosticFrame>& frames,
                                size_t limit) const;
};

} // namespace nevaarize

#endif // NEVAARIZE_DIAGNOSTICS_HPP
