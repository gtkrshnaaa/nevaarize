/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen_lifecycle.cpp - Fail-closed removal and time-aware ephemeral codegen lifecycle.
 */

#include "codegen.hpp"
#include "harness.hpp"
#include "stdio_io.hpp"

#include <chrono>
#include <filesystem>
#include <thread>

namespace fs = std::filesystem;

namespace nevaarize {
namespace stdlib {

namespace {

constexpr int64_t kMaxEphemeralTtlMs = 300000; // 5 minutes safety cap

int64_t currentEpochMs() {
    auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

bool isSafeRelPath(const std::string& rel) {
    if (rel.empty()) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    if (rel.find('\0') != std::string::npos) return false;
    if (rel == "." || rel == "..") return false;
    size_t pos = 0;
    while (pos <= rel.size()) {
        size_t next = rel.find('/', pos);
        std::string seg = (next == std::string::npos) ? rel.substr(pos) : rel.substr(pos, next - pos);
        if (seg == "..") return false;
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return true;
}

void pruneEmptyParents(const fs::path& startParent, const fs::path& rootPath) {
    std::error_code ec;
    fs::path cur = startParent;
    fs::path normRoot = rootPath.lexically_normal();
    while (!cur.empty() && cur.lexically_normal() != normRoot) {
        if (!fs::exists(cur, ec) || ec) break;
        if (!fs::is_directory(cur, ec) || ec) break;
        if (!fs::is_empty(cur, ec) || ec) break;
        fs::remove(cur, ec);
        if (ec) break;
        cur = cur.parent_path();
    }
}

} // namespace

CodegenLifecycleResult codegenRemove(const std::string& rootDir,
                                     const CodegenValue& targets,
                                     const CodegenValue& opts) {
    CodegenLifecycleResult res;
    res.dryRun = opts.getBool("dryRun", false);
    bool pruneEmpty = opts.getBool("pruneEmptyDirs", true);

    if (rootDir.empty()) {
        res.error = "rootDir must not be empty";
        return res;
    }
    if (targets.kind != CodegenValKind::ARRAY) {
        res.error = "targets must be an array of relative paths";
        return res;
    }
    if (!res.dryRun && !HarnessRuntime::instance().hasCapability(CAP_FS_WRITE)) {
        res.error = "CAP_FS_WRITE capability required for codegen.remove";
        return res;
    }

    // Fail-closed validate all paths before deleting anything
    for (const auto& t : targets.arrVal) {
        if (t.kind != CodegenValKind::STRING || !isSafeRelPath(t.strVal)) {
            res.error = "Unsafe path rejected in remove: " + (t.kind == CodegenValKind::STRING ? t.strVal : "<non-string>");
            return res;
        }
    }

    fs::path rootPath(rootDir);
    std::error_code ec;
    for (const auto& t : targets.arrVal) {
        fs::path full = rootPath / fs::path(t.strVal);
        if (!fs::exists(full, ec) || ec) {
            ec.clear();
            res.skipped.push_back(t.strVal);
            continue;
        }
        if (res.dryRun) {
            res.removed.push_back(t.strVal);
            continue;
        }
        if (fs::is_directory(full, ec)) {
            fs::remove_all(full, ec);
        } else {
            fs::remove(full, ec);
        }
        if (ec) {
            res.error = "Failed to remove path: " + full.string() + " (" + ec.message() + ")";
            return res;
        }
        res.removed.push_back(t.strVal);
        if (pruneEmpty) pruneEmptyParents(full.parent_path(), rootPath);
    }

    res.ok = true;
    return res;
}

CodegenLifecycleResult codegenEphemeral(const std::string& rootDir,
                                        const CodegenValue& manifest,
                                        int64_t ttlMs,
                                        const CodegenValue& opts) {
    CodegenLifecycleResult res;
    bool autoWait = opts.getBool("autoWait", true);
    bool pruneEmpty = opts.getBool("pruneEmptyDirs", true);
    bool overwrite = opts.getBool("overwrite", false);

    if (ttlMs < 0) ttlMs = 0;
    if (ttlMs > kMaxEphemeralTtlMs) {
        res.error = "ttlMs exceeds maximum limit (300000 ms)";
        return res;
    }
    res.ttlMs = ttlMs;
    res.expiresAtMs = currentEpochMs() + ttlMs;

    std::map<std::string, CodegenValue> treeOptsMap;
    treeOptsMap["dryRun"] = CodegenValue::makeBool(false);
    treeOptsMap["overwrite"] = CodegenValue::makeBool(overwrite);

    CodegenTreeResult tr = codegenTree(rootDir, manifest, CodegenValue::makeMap(treeOptsMap));
    if (!tr.ok) {
        res.error = tr.error;
        return res;
    }
    res.created = tr.created;
    res.skipped = tr.skipped;

    if (!autoWait) {
        res.ok = true;
        return res;
    }

    if (ttlMs > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ttlMs));
    }

    // Tear down only files created by this ephemeral call
    std::vector<CodegenValue> toRemove;
    toRemove.reserve(res.created.size());
    for (const auto& rel : res.created) {
        toRemove.push_back(CodegenValue::makeStr(rel));
    }
    std::map<std::string, CodegenValue> rmOptsMap;
    rmOptsMap["dryRun"] = CodegenValue::makeBool(false);
    rmOptsMap["pruneEmptyDirs"] = CodegenValue::makeBool(pruneEmpty);
    CodegenLifecycleResult rm = codegenRemove(rootDir, CodegenValue::makeArr(toRemove), CodegenValue::makeMap(rmOptsMap));
    if (!rm.ok) {
        res.error = rm.error;
        return res;
    }
    res.removed = rm.removed;
    res.ok = true;
    return res;
}

CodegenLifecycleResult codegenSweep(const std::string& rootDir,
                                    const CodegenValue& ledger,
                                    const CodegenValue& opts) {
    CodegenLifecycleResult res;
    res.dryRun = opts.getBool("dryRun", false);
    bool pruneEmpty = opts.getBool("pruneEmptyDirs", true);
    int64_t nowMs = opts.hasKey("nowMs") ? opts.getInt("nowMs", currentEpochMs()) : currentEpochMs();

    if (rootDir.empty()) {
        res.error = "rootDir must not be empty";
        return res;
    }
    if (ledger.kind != CodegenValKind::MAP) {
        res.error = "ledger must be a map of relative path -> expiresAtMs";
        return res;
    }

    std::vector<CodegenValue> expired;
    for (const auto& kv : ledger.mapVal) {
        if (!isSafeRelPath(kv.first)) {
            res.error = "Unsafe path rejected in sweep: " + kv.first;
            return res;
        }
        int64_t exp = 0;
        if (kv.second.kind == CodegenValKind::INT) exp = kv.second.intVal;
        else {
            res.error = "Ledger expiry must be an int timestamp (ms) for path: " + kv.first;
            return res;
        }
        if (exp <= nowMs) {
            expired.push_back(CodegenValue::makeStr(kv.first));
        } else {
            res.kept.push_back(kv.first);
        }
    }

    if (expired.empty()) {
        res.ok = true;
        return res;
    }

    std::map<std::string, CodegenValue> rmOptsMap;
    rmOptsMap["dryRun"] = CodegenValue::makeBool(res.dryRun);
    rmOptsMap["pruneEmptyDirs"] = CodegenValue::makeBool(pruneEmpty);
    CodegenLifecycleResult rm = codegenRemove(rootDir, CodegenValue::makeArr(expired), CodegenValue::makeMap(rmOptsMap));
    if (!rm.ok) {
        res.error = rm.error;
        return res;
    }
    res.removed = rm.removed;
    res.skipped = rm.skipped;
    res.ok = true;
    return res;
}

} // namespace stdlib
} // namespace nevaarize
