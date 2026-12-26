#include "diagnostics.hpp"
#include "thread_stack.hpp"
#include <algorithm>
#include <cstring>

namespace nevaarize {

DiagnosticRegistry::DiagnosticRegistry() {
    files_.emplace_back("<unknown>");
    functions_.emplace_back("<unknown>");
    inlineContexts_.emplace_back();
}

DiagnosticRegistry& DiagnosticRegistry::instance() {
    static DiagnosticRegistry registry;
    return registry;
}

uint32_t DiagnosticRegistry::internFile(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = fileIds_.find(path);
    if (found != fileIds_.end()) return found->second;
    uint32_t id = static_cast<uint32_t>(files_.size());
    files_.push_back(path);
    fileIds_.emplace(path, id);
    return id;
}

uint32_t DiagnosticRegistry::internFunction(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = functionIds_.find(name);
    if (found != functionIds_.end()) return found->second;
    uint32_t id = static_cast<uint32_t>(functions_.size());
    functions_.push_back(name);
    functionIds_.emplace(name, id);
    return id;
}

uint32_t DiagnosticRegistry::internInlineContext(uint32_t parentId, uint32_t functionId,
                                                 int32_t line, int32_t column, uint32_t fileId) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 1; i < inlineContexts_.size(); ++i) {
        const InlineDiagnosticContext& existing = inlineContexts_[i];
        if (existing.parentId == parentId && existing.functionId == functionId &&
            existing.line == line && existing.column == column && existing.fileId == fileId) {
            return static_cast<uint32_t>(i);
        }
    }
    InlineDiagnosticContext context;
    context.parentId = parentId;
    context.functionId = functionId;
    context.fileId = fileId;
    context.line = line;
    context.column = column;
    uint32_t id = static_cast<uint32_t>(inlineContexts_.size());
    inlineContexts_.push_back(context);
    return id;
}

bool DiagnosticRegistry::getInlineContext(uint32_t id, InlineDiagnosticContext& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (id == 0 || id >= inlineContexts_.size()) return false;
    out = inlineContexts_[id];
    return true;
}

std::string DiagnosticRegistry::functionName(uint32_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return id < functions_.size() ? functions_[id] : std::string("<unknown>");
}

std::string DiagnosticRegistry::fileName(uint32_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return id < files_.size() ? files_[id] : std::string("<unknown>");
}

uint64_t DiagnosticRegistry::registerImage(uintptr_t base, size_t size,
                                           std::vector<JitDiagnosticSpan> spans) {
    if (base == 0 || size == 0) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    Image image;
    image.id = nextImageId_++;
    image.base = base;
    image.size = size;
    image.spans = std::move(spans);
    images_.push_back(std::move(image));
    return images_.back().id;
}

void DiagnosticRegistry::unregisterImage(uint64_t id) {
    if (id == 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    images_.erase(std::remove_if(images_.begin(), images_.end(),
                                 [id](const Image& image) { return image.id == id; }),
                  images_.end());
}

bool DiagnosticRegistry::appendFrameChainLocked(uintptr_t address,
                                                std::vector<RuntimeDiagnosticFrame>& frames,
                                                size_t limit) const {
    if (address == 0) return false;
    const JitDiagnosticSpan* matchedSpan = nullptr;
    uint32_t matchedWidth = UINT32_MAX;
    for (const Image& image : images_) {
        if (address < image.base) continue;
        uintptr_t delta = address - image.base;
        if (delta > image.size) continue;
        uint32_t offset = static_cast<uint32_t>(delta);
        for (const JitDiagnosticSpan& span : image.spans) {
            if (span.endOffset <= span.startOffset) continue;
            if (offset < span.startOffset || offset > span.endOffset) continue;
            uint32_t width = span.endOffset - span.startOffset;
            if (width < matchedWidth) {
                matchedWidth = width;
                matchedSpan = &span;
            }
        }
    }
    if (!matchedSpan) return false;
    auto appendFrame = [&](uint32_t functionId, uint32_t fileId, int32_t line, int32_t column) {
        if (frames.size() >= limit) return;
        RuntimeDiagnosticFrame frame;
        frame.file = fileId < files_.size() ? files_[fileId] : std::string("<unknown>");
        frame.function = functionId < functions_.size()
            ? functions_[functionId] : std::string("<unknown>");
        frame.line = line;
        frame.column = column;
        if (!frame.valid()) return;
        for (const RuntimeDiagnosticFrame& existing : frames) {
            if (existing.file == frame.file && existing.function == frame.function &&
                existing.line == frame.line && existing.column == frame.column) return;
        }
        frames.push_back(std::move(frame));
    };
    appendFrame(matchedSpan->functionId, matchedSpan->fileId, matchedSpan->line, matchedSpan->column);
    uint32_t contextId = matchedSpan->inlineContextId;
    size_t guard = 0;
    while (contextId != 0 && contextId < inlineContexts_.size() && guard++ < 32) {
        const InlineDiagnosticContext& context = inlineContexts_[contextId];
        appendFrame(context.functionId, context.fileId, context.line, context.column);
        contextId = context.parentId;
    }
    return true;
}

bool DiagnosticRegistry::lookupAddress(uintptr_t address, RuntimeDiagnosticFrame& out) const {
    jitMaterializeDeferredDiagnostics();
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RuntimeDiagnosticFrame> frames;
    if (!appendFrameChainLocked(address, frames, 1) || frames.empty()) return false;
    out = std::move(frames.front());
    return true;
}

static void appendUniqueFrame(std::vector<RuntimeDiagnosticFrame>& frames,
                              const RuntimeDiagnosticFrame& frame, size_t limit) {
    if (!frame.valid() || frames.size() >= limit) return;
    for (const RuntimeDiagnosticFrame& existing : frames) {
        if (existing.file == frame.file && existing.function == frame.function &&
            existing.line == frame.line && existing.column == frame.column) {
            return;
        }
    }
    frames.push_back(frame);
}

std::vector<RuntimeDiagnosticFrame> DiagnosticRegistry::captureStack(uintptr_t pcHint,
                                                                      uintptr_t spHint) const {
    jitMaterializeDeferredDiagnostics();
    constexpr size_t kMaxFrames = 16;
    constexpr uintptr_t kMaxScanBytes = 128 * 1024;
    std::vector<RuntimeDiagnosticFrame> frames;
    frames.reserve(kMaxFrames);

    std::lock_guard<std::mutex> lock(mutex_);
    auto addAddress = [&](uintptr_t address) {
        if (address == 0 || frames.size() >= kMaxFrames) return;
        std::vector<RuntimeDiagnosticFrame> expanded;
        expanded.reserve(4);
        if (!appendFrameChainLocked(address, expanded, kMaxFrames)) return;
        for (const RuntimeDiagnosticFrame& frame : expanded) {
            appendUniqueFrame(frames, frame, kMaxFrames);
        }
    };
    if (pcHint != 0) addAddress(pcHint);

    void* stackBase = nullptr;
    size_t stackSize = 0;
    uintptr_t currentMarker = reinterpret_cast<uintptr_t>(&stackBase);
    if (!queryCurrentThreadStack(stackBase, stackSize) || stackBase == nullptr || stackSize == 0) {
        return frames;
    }
    uintptr_t stackLow = reinterpret_cast<uintptr_t>(stackBase);
    uintptr_t stackHigh = stackLow + stackSize;
    uintptr_t scan = spHint != 0 ? spHint : currentMarker;
    if (scan < stackLow || scan >= stackHigh) {
        if (currentMarker < stackLow || currentMarker >= stackHigh) return frames;
        scan = currentMarker;
    }
    uintptr_t scanEnd = stackHigh;
    if (scanEnd - scan > kMaxScanBytes) scanEnd = scan + kMaxScanBytes;
    scan = (scan + 7u) & ~static_cast<uintptr_t>(7u);
    for (; scan + sizeof(uintptr_t) <= scanEnd && frames.size() < kMaxFrames; scan += sizeof(uintptr_t)) {
        uintptr_t candidate = 0;
        std::memcpy(&candidate, reinterpret_cast<const void*>(scan), sizeof(candidate));
        addAddress(candidate);
    }
    return frames;
}

std::string DiagnosticRegistry::formatTrace(const std::vector<RuntimeDiagnosticFrame>& frames,
                                            size_t maxFrames) const {
    std::string out;
    size_t count = 0;
    for (const RuntimeDiagnosticFrame& frame : frames) {
        if (count >= maxFrames) break;
        std::string function = frame.function.empty() ? "<unknown>" : frame.function;
        std::string file = frame.file.empty() ? "<unknown>" : frame.file;
        out += "  at ";
        out += function;
        out += " (";
        out += file;
        if (frame.line > 0) {
            out += ":";
            out += std::to_string(frame.line);
            if (frame.column > 0) {
                out += ":";
                out += std::to_string(frame.column);
            }
        }
        out += ")\n";
        ++count;
    }
    return out;
}

std::string DiagnosticRegistry::diagnosticSuffix(uintptr_t pcHint, uintptr_t spHint) const {
    std::vector<RuntimeDiagnosticFrame> frames = captureStack(pcHint, spHint);
    if (frames.empty()) return "";
    return "\n" + formatTrace(frames);
}

} // namespace nevaarize
