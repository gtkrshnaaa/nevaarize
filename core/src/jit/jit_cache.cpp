/*
 * Persistent top-level JIT code cache keyed by script metadata and compiler fingerprint.
 * Entries are validated before use; per-function metadata is materialized only when lazy code is needed.
 */
#include "jit_internal.hpp"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>
#include <functional>
#include "code_layout.hpp"

namespace nevaarize {

namespace {

constexpr uint64_t kCacheEpoch = 14;
constexpr uint8_t kMagic[8] = {'N','V','J','C','A','C','H','E'};
constexpr uint32_t kFormatVersion = 4;
constexpr size_t kPrefixMaxBytes = 8192;
constexpr size_t kMaxCacheBytes = 65536;

NEVAARIZE_HOT_CODE uint64_t mix64(uint64_t v) {
    v ^= v >> 30;
    v *= 0xbf58476d1ce4e5b9ull;
    v ^= v >> 27;
    v *= 0x94d049bb133111ebull;
    v ^= v >> 31;
    return v;
}

NEVAARIZE_HOT_CODE uint64_t checksumBytes(const uint8_t* data, size_t size) {
    uint64_t h = 0x9e3779b97f4a7c15ull ^ static_cast<uint64_t>(size);
    size_t i = 0;
    while (i + 8 <= size) {
        uint64_t word;
        std::memcpy(&word, data + i, 8);
        h ^= mix64(word + 0x9e3779b97f4a7c15ull);
        h = (h << 13) | (h >> 51);
        i += 8;
    }
    while (i < size) {
        h ^= static_cast<uint64_t>(data[i]) << ((i & 7) * 8);
        h = (h << 11) | (h >> 53);
        ++i;
    }
    return mix64(h);
}

NEVAARIZE_HOT_CODE uint64_t compilerFingerprint(bool allowFloatReassociation) {
    uint64_t h = mix64(kCacheEpoch ^ (allowFloatReassociation ? 0x100000001b3ull : 1ull));
    auto mixPtr = [&](const void* ptr) { h = mix64(h ^ reinterpret_cast<uintptr_t>(ptr)); };
    mixPtr(reinterpret_cast<const void*>(&jit_string_concat));
    mixPtr(reinterpret_cast<const void*>(&jit_harness_read_line));
    mixPtr(reinterpret_cast<const void*>(&jit_harness_write_line));
    mixPtr(reinterpret_cast<const void*>(&jit_time_nanos));
    mixPtr(reinterpret_cast<const void*>(&jit_string_starts_with));
    mixPtr(reinterpret_cast<const void*>(&jit_string_split));
    mixPtr(reinterpret_cast<const void*>(&jit_raise_runtime_error));
    return h;
}

struct Writer {
    std::vector<uint8_t> data;
    template <typename T>
    void put(T value) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&value);
        data.insert(data.end(), p, p + sizeof(T));
    }
    void putString(const std::string& s) {
        if (s.size() > 0xFFFFFFu) throw std::runtime_error("JIT cache string too large");
        put<uint32_t>(static_cast<uint32_t>(s.size()));
        const uint8_t* p = reinterpret_cast<const uint8_t*>(s.data());
        data.insert(data.end(), p, p + s.size());
    }
};

struct Reader {
    const uint8_t* base;
    size_t size;
    size_t pos = 0;
    template <typename T>
    bool get(T& value) {
        if (pos > size || size - pos < sizeof(T)) return false;
        std::memcpy(&value, base + pos, sizeof(T));
        pos += sizeof(T);
        return true;
    }
    bool getString(std::string& out, size_t maxLen = 1u << 20) {
        uint32_t len = 0;
        if (!get(len) || len > maxLen || pos > size || size - pos < len) return false;
        out.assign(reinterpret_cast<const char*>(base + pos), len);
        pos += len;
        return true;
    }
};

NEVAARIZE_HOT_CODE bool readCachePrefix(const char* path, uint8_t* out, size_t cap, size_t& len) {
    int fd = ::open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    size_t got = 0;
    while (got < cap) {
        ssize_t n = ::read(fd, out + got, cap - got);
        if (n > 0) {
            got += static_cast<size_t>(n);
            if (got == cap) break;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ::close(fd); return false; }
        break;
    }
    ::close(fd);
    if (got == 0) return false;
    len = got;
    return true;
}

bool writeWholeFileAtomic(const std::string& dir, const std::string& cachePath,
                          const std::vector<uint8_t>& data) {
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return false;
    struct stat dst;
    if (::lstat(dir.c_str(), &dst) != 0 || !S_ISDIR(dst.st_mode) || dst.st_uid != ::getuid() ||
        (dst.st_mode & (S_IWGRP | S_IWOTH)) != 0) return false;
    static uint64_t seq = 0;
    std::string tmp = cachePath + ".tmp." + std::to_string(::getpid()) + "." + std::to_string(++seq);
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    size_t written = 0;
    bool ok = true;
    while (written < data.size()) {
        ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n > 0) { written += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        ok = false;
        break;
    }
    if (::close(fd) != 0) ok = false;
    if (!ok) { ::unlink(tmp.c_str()); return false; }
    if (::rename(tmp.c_str(), cachePath.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }
    return true;
}

NEVAARIZE_HOT_CODE std::string cacheDirectory() {
    return "/tmp/nevaarize-jit-cache-" + std::to_string(static_cast<unsigned long>(::getuid()));
}

NEVAARIZE_HOT_CODE bool formatCachePath(const struct stat& st, char* out, size_t cap) {
    const char* prefix = "/tmp/nevaarize-jit-cache-";
    size_t p = 0;
    for (const char* c = prefix; *c && p + 40 < cap; ++c) out[p++] = *c;
    char digits[24];
    int dn = 0;
    unsigned long uid = static_cast<unsigned long>(::getuid());
    do { digits[dn++] = static_cast<char>('0' + (uid % 10)); uid /= 10; } while (uid != 0 && dn < 20);
    while (dn > 0 && p + 40 < cap) out[p++] = digits[--dn];
    if (p + 40 >= cap) return false;
    out[p++] = '/';
    uint64_t h = mix64(static_cast<uint64_t>(st.st_dev));
    h = mix64(h ^ static_cast<uint64_t>(st.st_ino));
    h = mix64(h ^ kCacheEpoch);
    uint64_t lo = h;
    uint64_t hi = mix64(h + 0x9e3779b97f4a7c15ull);
    static const char hex[] = "0123456789abcdef";
    for (int shift = 60; shift >= 0; shift -= 4) out[p++] = hex[(lo >> shift) & 0xF];
    for (int shift = 60; shift >= 0; shift -= 4) out[p++] = hex[(hi >> shift) & 0xF];
    out[p] = '\0';
    return true;
}

std::string cachePathFor(const struct stat& st) {
    uint64_t h = mix64(static_cast<uint64_t>(st.st_dev));
    h = mix64(h ^ static_cast<uint64_t>(st.st_ino));
    h = mix64(h ^ kCacheEpoch);
    uint64_t lo = h;
    uint64_t hi = mix64(h + 0x9e3779b97f4a7c15ull);
    static const char hex[] = "0123456789abcdef";
    std::string name;
    name.reserve(64);
    for (int i = 15; i >= 0; --i) name.push_back(hex[(lo >> (i * 4)) & 0xF]);
    for (int i = 15; i >= 0; --i) name.push_back(hex[(hi >> (i * 4)) & 0xF]);
    return cacheDirectory() + "/" + name;
}

void putStatKey(Writer& w, const struct stat& st) {
    w.put<uint64_t>(static_cast<uint64_t>(st.st_dev));
    w.put<uint64_t>(static_cast<uint64_t>(st.st_ino));
    w.put<int64_t>(static_cast<int64_t>(st.st_size));
    w.put<int64_t>(static_cast<int64_t>(st.st_mtim.tv_sec));
    w.put<int64_t>(static_cast<int64_t>(st.st_mtim.tv_nsec));
    w.put<int64_t>(static_cast<int64_t>(st.st_ctim.tv_sec));
    w.put<int64_t>(static_cast<int64_t>(st.st_ctim.tv_nsec));
}

bool matchStatKey(Reader& r, const struct stat& st) {
    uint64_t dev = 0, ino = 0;
    int64_t size = 0, mts = 0, mtn = 0, cts = 0, ctn = 0;
    if (!r.get(dev) || !r.get(ino) || !r.get(size) || !r.get(mts) || !r.get(mtn) ||
        !r.get(cts) || !r.get(ctn)) return false;
    return dev == static_cast<uint64_t>(st.st_dev) && ino == static_cast<uint64_t>(st.st_ino) &&
           size == static_cast<int64_t>(st.st_size) &&
           mts == static_cast<int64_t>(st.st_mtim.tv_sec) &&
           mtn == static_cast<int64_t>(st.st_mtim.tv_nsec) &&
           cts == static_cast<int64_t>(st.st_ctim.tv_sec) &&
           ctn == static_cast<int64_t>(st.st_ctim.tv_nsec);
}

} // namespace

bool JIT::readCachedMetadataBlob(std::vector<uint8_t>& out) const {
    if (cachedSourcePath.empty()) return false;
    struct stat st;
    if (::stat(cachedSourcePath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    char cachePath[128];
    if (!formatCachePath(st, cachePath, sizeof(cachePath))) return false;
    int fd = ::open(cachePath, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    constexpr size_t headerSize = sizeof(kMagic) + 4 + 4 + 8 + 7 * 8 + 8 + 8 + 8 + 8;
    uint8_t header[headerSize];
    size_t got = 0;
    while (got < headerSize) {
        ssize_t n = ::read(fd, header + got, headerSize - got);
        if (n > 0) { got += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        ::close(fd);
        return false;
    }
    if (std::memcmp(header, kMagic, sizeof(kMagic)) != 0) { ::close(fd); return false; }
    size_t pos = sizeof(kMagic);
    auto take = [&](auto& word) -> bool {
        using T = std::remove_reference_t<decltype(word)>;
        if (pos + sizeof(T) > headerSize) return false;
        std::memcpy(&word, header + pos, sizeof(T));
        pos += sizeof(T);
        return true;
    };
    uint32_t version = 0, flags = 0;
    uint64_t fingerprint = 0, prefixSize = 0, prefixChecksum = 0, metaSize = 0, metaChecksum = 0;
    if (!take(version) || version != kFormatVersion ||
        !take(flags) || flags != (allowFloatReassociation ? 1u : 0u) ||
        !take(fingerprint) || fingerprint != compilerFingerprint(allowFloatReassociation)) {
        ::close(fd);
        return false;
    }
    uint64_t dev = 0, ino = 0;
    int64_t sz = 0, mts = 0, mtn = 0, cts = 0, ctn = 0;
    if (!take(dev) || !take(ino) || !take(sz) || !take(mts) || !take(mtn) || !take(cts) || !take(ctn) ||
        !take(prefixSize) || !take(prefixChecksum) || !take(metaSize) || !take(metaChecksum)) {
        ::close(fd);
        return false;
    }
    if (dev != static_cast<uint64_t>(st.st_dev) || ino != static_cast<uint64_t>(st.st_ino) ||
        sz != static_cast<int64_t>(st.st_size) ||
        mts != static_cast<int64_t>(st.st_mtim.tv_sec) || mtn != static_cast<int64_t>(st.st_mtim.tv_nsec) ||
        cts != static_cast<int64_t>(st.st_ctim.tv_sec) || ctn != static_cast<int64_t>(st.st_ctim.tv_nsec) ||
        metaSize == 0 || metaSize > kMaxCacheBytes || prefixSize > kMaxCacheBytes) {
        ::close(fd);
        return false;
    }
    out.resize(static_cast<size_t>(metaSize));
    size_t total = 0;
    off_t offset = static_cast<off_t>(headerSize + prefixSize);
    while (total < out.size()) {
        ssize_t n = ::pread(fd, out.data() + total, out.size() - total, offset + static_cast<off_t>(total));
        if (n > 0) { total += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        ::close(fd);
        return false;
    }
    ::close(fd);
    if (total != out.size() || checksumBytes(out.data(), out.size()) != metaChecksum) return false;
    (void)prefixChecksum;
    return true;
}

void JIT::materializeCachedState() {
    if (cachedMetadata.empty()) {
        if (!pendingCachedMetadata) return;
        if (!readCachedMetadataBlob(cachedMetadata)) {
            throw std::runtime_error("Cached JIT metadata is unavailable");
        }
        pendingCachedMetadata = false;
    }
    std::vector<uint8_t> blob = std::move(cachedMetadata);
    cachedMetadata.clear();
    Reader r{blob.data(), blob.size(), 0};
    std::string dir;
    if (!r.getString(dir, 1u << 16)) throw std::runtime_error("Cached JIT metadata is corrupt");
    sourceDir = std::move(dir);
    uint32_t varCount = 0;
    if (!r.get(varCount) || varCount > 65536) throw std::runtime_error("Cached JIT variable table is corrupt");
    topLevelVars.clear();
    variables.clear();
    for (uint32_t i = 0; i < varCount; ++i) {
        std::string name, structType;
        int32_t stackOffset = 0;
        uint8_t isReg = 0, isXmm = 0, reg = 0;
        if (!r.getString(name, 1u << 12) || !r.get(stackOffset) || !r.get(isReg) ||
            !r.get(isXmm) || !r.get(reg) || !r.getString(structType, 1u << 16) ||
            reg >= 24 || isReg > 1 || isXmm > 1) {
            throw std::runtime_error("Cached JIT variable entry is corrupt");
        }
        VarLocation loc;
        loc.stackOffset = stackOffset;
        loc.isRegister = isReg != 0;
        loc.isXMMRegister = isXmm != 0;
        loc.reg = static_cast<X64Reg>(reg);
        loc.structType = std::move(structType);
        topLevelVars[name] = loc;
        variables[name] = loc;
    }
    uint32_t aliasCount = 0;
    if (!r.get(aliasCount) || aliasCount > 4096) throw std::runtime_error("Cached JIT alias table is corrupt");
    stdlibAliases.clear();
    for (uint32_t i = 0; i < aliasCount; ++i) {
        std::string a, b;
        if (!r.getString(a, 1u << 10) || !r.getString(b, 1u << 10)) {
            throw std::runtime_error("Cached JIT alias entry is corrupt");
        }
        stdlibAliases[a] = b;
    }
    uint32_t lazyCount = 0;
    if (!r.get(lazyCount) || lazyCount == 0 || lazyCount > 4096 ||
        !lazyBulkSlots) throw std::runtime_error("Cached JIT lazy table is corrupt");
    userFunctions.clear();
    userFunctions.reserve(lazyCount + 16);
    lazyFunctionNames.clear();
    lazyFunctionNames.reserve(lazyCount);
    lazySpecs.clear();
    for (uint32_t i = 0; i < lazyCount; ++i) {
        std::string name;
        uint8_t isAsync = 0, captured = 0;
        int32_t lazyIndex = -1;
        uint64_t compiledOffset = 0, trampolineOffset = 0, handlerOffset = 0;
        if (!r.getString(name, 1u << 12) || !r.get(isAsync) || !r.get(lazyIndex) ||
            !r.get(compiledOffset) || !r.get(trampolineOffset) || !r.get(handlerOffset) ||
            !r.get(captured) || isAsync > 1 || captured > 1 || lazyIndex != static_cast<int32_t>(i)) {
            throw std::runtime_error("Cached JIT lazy entry is corrupt");
        }
        uint32_t globalCount = 0;
        if (!r.get(globalCount) || globalCount > 65536) {
            throw std::runtime_error("Cached JIT global table is corrupt");
        }
        FuncInfo info;
        info.bodyIndex = INVALID_NODE;
        info.compiledOffset = static_cast<size_t>(compiledOffset);
        info.isCompiled = false;
        info.isAsync = isAsync != 0;
        info.queued = false;
        info.isLazy = true;
        info.lazyIndex = lazyIndex;
        info.lazyGlobalsCaptured = captured != 0;
        info.lazyTrampolineOffset = static_cast<size_t>(trampolineOffset);
        info.lazyHandlerOffset = static_cast<size_t>(handlerOffset);
        info.lazySlot = &lazyBulkSlots[i];
        info.sourceAST = nullptr;
        info.visibleGlobals.clear();
        for (uint32_t g = 0; g < globalCount; ++g) {
            std::string s;
            if (!r.getString(s, 1u << 12)) throw std::runtime_error("Cached JIT global entry is corrupt");
            info.visibleGlobals.insert(std::move(s));
        }
        userFunctions.emplace(name, std::move(info));
        lazyFunctionNames.push_back(name);
    }
    if (r.pos != r.size) throw std::runtime_error("Cached JIT metadata has trailing bytes");
}

bool JIT::saveTopLevelCache(const std::string& scriptPath) {
    if (disableOptimizations || isReplMode || !execMem || lastCompileCodeSize < 24 ||
        lastCompileCodeSize > (1u << 24) || topLevelFunctionAddressRefs) return false;
    if (!structs.empty() || !modules.empty() || !importedASTs.empty() || !importedFiles.empty() ||
        !mapLiteralTemplates.empty() || !mapLiteralImages.empty() || !inlineArrays.empty()) return false;
    if (lazySpecs.empty() || lazyFunctionNames.size() != lazySpecs.size() ||
        lazyFunctionNames.size() > 4096) return false;
    for (const auto& [name, info] : userFunctions) {
        if (!info.isLazy || info.isCompiled || info.sourceAST != nullptr ||
            info.bodyIndex != INVALID_NODE || info.lazyIndex < 0 ||
            static_cast<size_t>(info.lazyIndex) >= lazySpecs.size()) return false;
    }
    struct stat st;
    if (::stat(scriptPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;

    try {
        Writer payload;
        payload.put<uint64_t>(lastArenaUsedAfter);
        payload.put<uint32_t>(static_cast<uint32_t>(lastImmortalStrings.size()));
        for (const std::string& s : lastImmortalStrings) payload.putString(s);
        const uint8_t* code = static_cast<const uint8_t*>(execMem->getBase());
        if (!code) return false;
        payload.put<uint32_t>(static_cast<uint32_t>(lastCompileCodeSize));
        payload.data.insert(payload.data.end(), code, code + lastCompileCodeSize);
        payload.put<uint32_t>(static_cast<uint32_t>(runtimeCallSites.size()));
        for (const auto& [off, target] : runtimeCallSites) {
            payload.put<uint64_t>(static_cast<uint64_t>(off));
            payload.put<uint64_t>(target);
        }
        std::vector<std::tuple<uint64_t, uint64_t, uint32_t>> trampolines;
        for (const auto& [name, info] : userFunctions) {
            if (info.lazyHandlerOffset == 0) continue;
            if (info.lazyIndex < 0 || static_cast<size_t>(info.lazyIndex) >= lazyFunctionNames.size()) return false;
            trampolines.emplace_back(static_cast<uint64_t>(info.lazyTrampolineOffset),
                                     static_cast<uint64_t>(info.lazyHandlerOffset),
                                     static_cast<uint32_t>(info.lazyIndex));
        }
        std::sort(trampolines.begin(), trampolines.end(), [](const auto& a, const auto& b) {
            return std::get<2>(a) < std::get<2>(b);
        });
        payload.put<uint32_t>(static_cast<uint32_t>(lazySpecs.size()));
        payload.put<uint32_t>(static_cast<uint32_t>(trampolines.size()));
        for (const auto& [off, handler, slot] : trampolines) {
            payload.put<uint64_t>(off);
            payload.put<uint64_t>(handler);
            payload.put<uint32_t>(slot);
        }
        std::vector<JitDiagnosticSpan> cachedSpans;
        std::vector<uint32_t> serializedFunctions;
        std::unordered_map<uint32_t, uint32_t> functionIndex;
        std::vector<uint32_t> serializedContexts;
        std::unordered_map<uint32_t, uint32_t> contextIndex;
        auto& diagnosticRegistry = DiagnosticRegistry::instance();
        auto addFunction = [&](uint32_t functionId) {
            if (functionIndex.count(functionId)) return;
            uint32_t index = static_cast<uint32_t>(serializedFunctions.size());
            functionIndex.emplace(functionId, index);
            serializedFunctions.push_back(functionId);
        };
        std::function<void(uint32_t)> addContext = [&](uint32_t contextId) {
            if (contextId == 0 || contextIndex.count(contextId)) return;
            InlineDiagnosticContext context;
            if (!diagnosticRegistry.getInlineContext(contextId, context)) return;
            addContext(context.parentId);
            uint32_t index = static_cast<uint32_t>(serializedContexts.size()) + 1;
            contextIndex.emplace(contextId, index);
            serializedContexts.push_back(contextId);
            addFunction(context.functionId);
        };
        for (const JitDiagnosticSpan& span : lastDiagnosticSpans) {
            if (span.endOffset <= span.startOffset || span.endOffset > lastCompileCodeSize) continue;
            cachedSpans.push_back(span);
            addFunction(span.functionId);
            addContext(span.inlineContextId);
        }
        std::vector<std::string> functionNames(serializedFunctions.size());
        for (size_t i = 0; i < serializedFunctions.size(); ++i) {
            functionNames[i] = diagnosticRegistry.functionName(serializedFunctions[i]);
        }
        payload.put<uint32_t>(static_cast<uint32_t>(functionNames.size()));
        for (const std::string& name : functionNames) payload.putString(name);
        payload.put<uint32_t>(static_cast<uint32_t>(serializedContexts.size()));
        for (uint32_t oldContextId : serializedContexts) {
            InlineDiagnosticContext context;
            diagnosticRegistry.getInlineContext(oldContextId, context);
            uint32_t parentNew = context.parentId ? contextIndex[context.parentId] : 0;
            uint32_t functionNew = functionIndex[context.functionId];
            payload.put<uint32_t>(parentNew);
            payload.put<uint32_t>(functionNew);
            payload.put<int32_t>(context.line);
            payload.put<int32_t>(context.column);
        }
        payload.put<uint32_t>(static_cast<uint32_t>(cachedSpans.size()));
        for (const JitDiagnosticSpan& span : cachedSpans) {
            payload.put<uint32_t>(span.startOffset);
            payload.put<uint32_t>(span.endOffset);
            payload.put<int32_t>(span.line);
            payload.put<int32_t>(span.column);
            payload.put<uint32_t>(functionIndex[span.functionId]);
            payload.put<uint32_t>(span.inlineContextId ? contextIndex[span.inlineContextId] : 0);
        }
        lastDiagnosticSpans.clear();
        lastDiagnosticSpans.shrink_to_fit();
        constexpr size_t headerSize = sizeof(kMagic) + 4 + 4 + 8 + 7 * 8 + 8 + 8 + 8 + 8;
        if (headerSize + payload.data.size() > kPrefixMaxBytes) return false;

        Writer meta;
        meta.putString(sourceDir);
        std::vector<std::pair<std::string, VarLocation>> vars(topLevelVars.begin(), topLevelVars.end());
        std::sort(vars.begin(), vars.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        meta.put<uint32_t>(static_cast<uint32_t>(vars.size()));
        for (const auto& [name, loc] : vars) {
            meta.putString(name);
            meta.put<int32_t>(loc.stackOffset);
            meta.put<uint8_t>(loc.isRegister ? 1 : 0);
            meta.put<uint8_t>(loc.isXMMRegister ? 1 : 0);
            meta.put<uint8_t>(static_cast<uint8_t>(loc.reg));
            meta.putString(loc.structType);
        }
        std::vector<std::pair<std::string, std::string>> aliases(stdlibAliases.begin(), stdlibAliases.end());
        std::sort(aliases.begin(), aliases.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        meta.put<uint32_t>(static_cast<uint32_t>(aliases.size()));
        for (const auto& [alias, module] : aliases) {
            meta.putString(alias);
            meta.putString(module);
        }
        meta.put<uint32_t>(static_cast<uint32_t>(lazySpecs.size()));
        for (size_t i = 0; i < lazySpecs.size(); ++i) {
            const std::string& name = lazySpecs[i].name;
            auto it = userFunctions.find(name);
            if (it == userFunctions.end()) return false;
            const FuncInfo& info = it->second;
            meta.putString(name);
            meta.put<uint8_t>(info.isAsync ? 1 : 0);
            meta.put<int32_t>(info.lazyIndex);
            meta.put<uint64_t>(static_cast<uint64_t>(info.compiledOffset));
            meta.put<uint64_t>(static_cast<uint64_t>(info.lazyTrampolineOffset));
            meta.put<uint64_t>(static_cast<uint64_t>(info.lazyHandlerOffset));
            meta.put<uint8_t>(info.lazyGlobalsCaptured ? 1 : 0);
            std::vector<std::string> globals(info.visibleGlobals.begin(), info.visibleGlobals.end());
            std::sort(globals.begin(), globals.end());
            meta.put<uint32_t>(static_cast<uint32_t>(globals.size()));
            for (const std::string& g : globals) meta.putString(g);
        }
        if (headerSize + payload.data.size() + meta.data.size() > kMaxCacheBytes) return false;

        Writer file;
        file.data.insert(file.data.end(), kMagic, kMagic + sizeof(kMagic));
        file.put<uint32_t>(kFormatVersion);
        file.put<uint32_t>(allowFloatReassociation ? 1u : 0u);
        file.put<uint64_t>(compilerFingerprint(allowFloatReassociation));
        putStatKey(file, st);
        file.put<uint64_t>(static_cast<uint64_t>(payload.data.size()));
        file.put<uint64_t>(checksumBytes(payload.data.data(), payload.data.size()));
        file.put<uint64_t>(static_cast<uint64_t>(meta.data.size()));
        file.put<uint64_t>(checksumBytes(meta.data.data(), meta.data.size()));
        file.data.insert(file.data.end(), payload.data.begin(), payload.data.end());
        file.data.insert(file.data.end(), meta.data.begin(), meta.data.end());
        return writeWholeFileAtomic(cacheDirectory(), cachePathFor(st), file.data);
    } catch (...) {
        return false;
    }
}


NEVAARIZE_HOT_CODE inline bool nvaReadPod(const uint8_t* data, size_t limit,
                                          size_t& pos, void* out, size_t bytes) {
    if (pos > limit || limit - pos < bytes) return false;
    std::memcpy(out, data + pos, bytes);
    pos += bytes;
    return true;
}

NEVAARIZE_HOT_CODE ExecutableMemory* nvaCreateExecutableMemory(size_t size) {
    return new ExecutableMemory(size);
}

NEVAARIZE_HOT_CODE bool JIT::loadTopLevelCache(const std::string& scriptPath) {
    if (isReplMode || disableOptimizations) return false;
    struct stat st;
    if (::stat(scriptPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    char cachePath[128];
    if (!formatCachePath(st, cachePath, sizeof(cachePath))) return false;
    uint8_t raw[kPrefixMaxBytes];
    size_t rawLen = 0;
    if (!readCachePrefix(cachePath, raw, sizeof(raw), rawLen)) return false;
    constexpr size_t headerSize = sizeof(kMagic) + 4 + 4 + 8 + 7 * 8 + 8 + 8 + 8 + 8;
    if (rawLen < headerSize || std::memcmp(raw, kMagic, sizeof(kMagic)) != 0) return false;
    size_t pos = sizeof(kMagic);
    uint32_t version = 0, flags = 0;
    uint64_t fingerprint = 0, prefixSize = 0, prefixChecksum = 0, metaSize = 0, metaChecksum = 0;
    if (!nvaReadPod(raw, rawLen, pos, &version, sizeof(version)) || version != kFormatVersion) return false;
    if (!nvaReadPod(raw, rawLen, pos, &flags, sizeof(flags)) || flags != (allowFloatReassociation ? 1u : 0u)) return false;
    if (!nvaReadPod(raw, rawLen, pos, &fingerprint, sizeof(fingerprint)) || fingerprint != compilerFingerprint(allowFloatReassociation)) return false;
    uint64_t dev = 0, ino = 0;
    int64_t sz = 0, mts = 0, mtn = 0, cts = 0, ctn = 0;
    if (!nvaReadPod(raw, rawLen, pos, &dev, sizeof(dev)) || !nvaReadPod(raw, rawLen, pos, &ino, sizeof(ino)) || !nvaReadPod(raw, rawLen, pos, &sz, sizeof(sz)) || !nvaReadPod(raw, rawLen, pos, &mts, sizeof(mts)) || !nvaReadPod(raw, rawLen, pos, &mtn, sizeof(mtn)) ||
        !nvaReadPod(raw, rawLen, pos, &cts, sizeof(cts)) || !nvaReadPod(raw, rawLen, pos, &ctn, sizeof(ctn)) || !nvaReadPod(raw, rawLen, pos, &prefixSize, sizeof(prefixSize)) || !nvaReadPod(raw, rawLen, pos, &prefixChecksum, sizeof(prefixChecksum)) ||
        !nvaReadPod(raw, rawLen, pos, &metaSize, sizeof(metaSize)) || !nvaReadPod(raw, rawLen, pos, &metaChecksum, sizeof(metaChecksum))) return false;
    if (dev != static_cast<uint64_t>(st.st_dev) || ino != static_cast<uint64_t>(st.st_ino) ||
        sz != static_cast<int64_t>(st.st_size) ||
        mts != static_cast<int64_t>(st.st_mtim.tv_sec) || mtn != static_cast<int64_t>(st.st_mtim.tv_nsec) ||
        cts != static_cast<int64_t>(st.st_ctim.tv_sec) || ctn != static_cast<int64_t>(st.st_ctim.tv_nsec) ||
        prefixSize > rawLen - headerSize || metaSize == 0) return false;
    uint8_t* payloadData = raw + headerSize;
    if (checksumBytes(payloadData, static_cast<size_t>(prefixSize)) != prefixChecksum) return false;

    try {
        size_t q = 0;
        const size_t endPos = static_cast<size_t>(prefixSize);
        uint64_t arenaUsedAfter = 0;
        uint32_t immortalCount = 0;
        if (!nvaReadPod(payloadData, endPos, q, &arenaUsedAfter, sizeof(arenaUsedAfter)) || !nvaReadPod(payloadData, endPos, q, &immortalCount, sizeof(immortalCount)) || immortalCount > 4096) return false;
        if (jit_immortal_pool_size() != 0 || jit_permanent_arena_used_bytes() != 0) return false;
        for (uint32_t i = 0; i < immortalCount; ++i) {
            uint32_t len = 0;
            if (!nvaReadPod(payloadData, endPos, q, &len, sizeof(len)) || len > 65536 || q > endPos || endPos - q < len) return false;
            if (!jit_replay_immortal_string_raw(
                    reinterpret_cast<const char*>(payloadData + q), len)) return false;
            q += len;
        }
        if (jit_permanent_arena_used_bytes() != arenaUsedAfter) return false;
        uint32_t codeSize = 0;
        if (!nvaReadPod(payloadData, endPos, q, &codeSize, sizeof(codeSize)) || codeSize < 24 || codeSize > (1u << 24) ||
            q > endPos || endPos - q < codeSize) return false;
        uint8_t* code = payloadData + q;
        q += codeSize;
        if (!execMem) {
            size_t mapSize = (static_cast<size_t>(codeSize) + 4095u) & ~static_cast<size_t>(4095u);
            if (mapSize < 4096) mapSize = 4096;
            execMem = nvaCreateExecutableMemory(mapSize);
            if (!execMem) return false;
        }
        uint8_t* base = static_cast<uint8_t*>(execMem->getBase());
        if (!base) return false;
        uint32_t callSiteCount = 0;
        if (!nvaReadPod(payloadData, endPos, q, &callSiteCount, sizeof(callSiteCount)) || callSiteCount > 65536) return false;
        for (uint32_t i = 0; i < callSiteCount; ++i) {
            uint64_t off = 0, target = 0;
            if (!nvaReadPod(payloadData, endPos, q, &off, sizeof(off)) || !nvaReadPod(payloadData, endPos, q, &target, sizeof(target)) || off + 5 > codeSize || code[off] != 0xE8) return false;
            int64_t next = static_cast<int64_t>(reinterpret_cast<uintptr_t>(base + off + 5));
            int64_t rel = static_cast<int64_t>(target) - next;
            if (rel < -2147483648LL || rel > 2147483647LL) return false;
            uint32_t rel32 = static_cast<uint32_t>(static_cast<int32_t>(rel));
            std::memcpy(code + off + 1, &rel32, sizeof(rel32));
        }
        uint32_t lazyCount = 0, trampolineCount = 0;
        if (!nvaReadPod(payloadData, endPos, q, &lazyCount, sizeof(lazyCount)) || lazyCount == 0 || lazyCount > 4096 ||
            !nvaReadPod(payloadData, endPos, q, &trampolineCount, sizeof(trampolineCount)) || trampolineCount > 4096) return false;
        lazyBulkSlots = std::make_unique<uint64_t[]>(lazyCount);
        for (uint32_t i = 0; i < trampolineCount; ++i) {
            uint64_t off = 0, handler = 0;
            uint32_t slot = 0;
            if (!nvaReadPod(payloadData, endPos, q, &off, sizeof(off)) || !nvaReadPod(payloadData, endPos, q, &handler, sizeof(handler)) || !nvaReadPod(payloadData, endPos, q, &slot, sizeof(slot)) || slot >= lazyCount ||
                off + 12 > codeSize || code[off] != 0x49 || code[off + 1] != 0xBB) return false;
            uint64_t slotAddr = reinterpret_cast<uint64_t>(&lazyBulkSlots[slot]);
            std::memcpy(code + off + 2, &slotAddr, sizeof(slotAddr));
            lazyBulkSlots[slot] = reinterpret_cast<uint64_t>(base + handler);
        }
        const size_t diagnosticStart = q;
        uint32_t serializedFunctionCount = 0;
        if (!nvaReadPod(payloadData, endPos, q, &serializedFunctionCount, sizeof(serializedFunctionCount)) || serializedFunctionCount == 0 ||
            serializedFunctionCount > 4096) return false;
        for (uint32_t i = 0; i < serializedFunctionCount; ++i) {
            uint32_t nameLength = 0;
            if (!nvaReadPod(payloadData, endPos, q, &nameLength, sizeof(nameLength)) || nameLength > 4096 || q > endPos || endPos - q < nameLength) return false;
            q += nameLength;
        }
        uint32_t serializedContextCount = 0;
        if (!nvaReadPod(payloadData, endPos, q, &serializedContextCount, sizeof(serializedContextCount)) || serializedContextCount > 200000) return false;
        for (uint32_t i = 1; i <= serializedContextCount; ++i) {
            uint32_t parentIndex = 0, functionIndex = 0;
            int32_t line = 0, column = 0;
            if (!nvaReadPod(payloadData, endPos, q, &parentIndex, sizeof(parentIndex)) || !nvaReadPod(payloadData, endPos, q, &functionIndex, sizeof(functionIndex)) || !nvaReadPod(payloadData, endPos, q, &line, sizeof(line)) || !nvaReadPod(payloadData, endPos, q, &column, sizeof(column)) ||
                parentIndex >= i || functionIndex >= serializedFunctionCount) return false;
        }
        uint32_t diagnosticSpanCount = 0;
        if (!nvaReadPod(payloadData, endPos, q, &diagnosticSpanCount, sizeof(diagnosticSpanCount)) || diagnosticSpanCount > 2000000) return false;
        for (uint32_t i = 0; i < diagnosticSpanCount; ++i) {
            uint32_t startOffset = 0, endOffset = 0;
            int32_t line = 0, column = 0;
            uint32_t functionIndex = 0, contextIndex = 0;
            if (!nvaReadPod(payloadData, endPos, q, &startOffset, sizeof(startOffset)) || !nvaReadPod(payloadData, endPos, q, &endOffset, sizeof(endOffset)) || !nvaReadPod(payloadData, endPos, q, &line, sizeof(line)) || !nvaReadPod(payloadData, endPos, q, &column, sizeof(column)) ||
                !nvaReadPod(payloadData, endPos, q, &functionIndex, sizeof(functionIndex)) || !nvaReadPod(payloadData, endPos, q, &contextIndex, sizeof(contextIndex))) return false;
            if (endOffset <= startOffset || endOffset > codeSize ||
                functionIndex >= serializedFunctionCount ||
                contextIndex > serializedContextCount) return false;
        }
        if (q != endPos) return false;
        pendingCachedMetadata = true;
        cachedMetadata.clear();
        if (!execMem->write(code, codeSize) || !execMem->makeExecutable()) return false;
        cachedSourcePath = scriptPath;
        sourcePath = scriptPath;
        for (uint64_t oldImageId : diagnosticImageIds) {
            DiagnosticRegistry::instance().unregisterImage(oldImageId);
        }
        diagnosticImageIds.clear();
        mainFileId = 0;
        topLevelFunctionId = 0;
        currentDiagnosticFunctionId = 0;
        currentInlineContextId = 0;
        pendingCachedDiagnosticBlob.assign(payloadData + diagnosticStart, payloadData + endPos);
        pendingCachedDiagnosticBase = reinterpret_cast<uintptr_t>(base);
        pendingCachedDiagnosticSize = codeSize;
        pendingCachedDiagnostics = true;
        lastCompileCodeSize = codeSize;
        currentAST = nullptr;
        g_jitMainFrameRbp = nullptr;
        compilingStandaloneFn = false;
        compilingLazyBatch = false;
        lazyBatchBuilt = false;
        topLevelFunctionAddressRefs = false;
        userFunctions.clear();
        lazyFunctionNames.clear();
        lazySpecs.clear();
        pendingFunctionQueue.clear();
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace nevaarize
