/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen_inject.cpp - Idempotent sub-file structural mutation (bridge between codegen and edit).
 */

#include "codegen.hpp"
#include "edit.hpp"
#include "harness.hpp"
#include "stdio_io.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace nevaarize {
namespace stdlib {

namespace {

constexpr uintmax_t kMaxInjectFileBytes = 16u * 1024u * 1024u; // 16 MiB safety cap

bool readInjectFile(const std::string& path, std::string& out, bool& isCrlf, std::string& err) {
    std::error_code ec;
    fs::path p(path);
    if (!fs::is_regular_file(p, ec) || ec) {
        err = "Inject target must be an existing regular file: " + path;
        return false;
    }
    uintmax_t sz = fs::file_size(p, ec);
    if (ec || sz > kMaxInjectFileBytes) {
        err = "Inject target exceeds maximum file size (16 MiB): " + path;
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        err = "Failed to read file for inject: " + path;
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    std::string raw = ss.str();
    isCrlf = raw.find("\r\n") != std::string::npos;
    out.clear();
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n') continue;
        out.push_back(raw[i]);
    }
    return true;
}

std::string restoreEol(const std::string& text, bool isCrlf) {
    if (!isCrlf) return text;
    std::string out;
    out.reserve(text.size() + 16);
    for (char c : text) {
        if (c == '\n') out += "\r\n";
        else out.push_back(c);
    }
    return out;
}

std::string trimCopy(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r')) ++start;
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r')) --end;
    return s.substr(start, end - start);
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) {
            lines.push_back(text.substr(pos));
            break;
        }
        lines.push_back(text.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return lines;
}

std::string joinLines(const std::vector<std::string>& lines, bool trailingNewline) {
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        out += lines[i];
        if (i + 1 < lines.size() || trailingNewline) out.push_back('\n');
    }
    return out;
}

bool isImportLine(const std::string& trimmed) {
    return trimmed.rfind("import ", 0) == 0 ||
           trimmed.rfind("use ", 0) == 0 ||
           trimmed.rfind("#include ", 0) == 0 ||
           trimmed.rfind("from ", 0) == 0 ||
           trimmed.rfind("require(", 0) == 0;
}

bool containsTrimmedSnippet(const std::string& content, const std::string& code) {
    std::string needle = trimCopy(code);
    if (needle.empty()) return true;
    if (needle.find('\n') != std::string::npos) {
        return content.find(needle) != std::string::npos;
    }
    for (const auto& ln : splitLines(content)) {
        if (trimCopy(ln) == needle) return true;
    }
    return false;
}

struct ScanState {
    bool inBlockComment = false;
    bool inBacktick = false;
    int depth = 0;
    bool opened = false;
};

void updateBraceDepth(const std::string& line, ScanState& st) {
    bool inSingle = false;
    bool inDouble = false;
    bool isRaw = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (st.inBlockComment) {
            if (c == '*' && i + 1 < line.size() && line[i + 1] == '/') {
                st.inBlockComment = false;
                ++i;
            }
            continue;
        }
        if (st.inBacktick) {
            if (c == '\\' && i + 1 < line.size()) { ++i; continue; }
            if (c == '`') st.inBacktick = false;
            continue;
        }
        if (!inSingle && !inDouble) {
            if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') break;
            if (c == '/' && i + 1 < line.size() && line[i + 1] == '*') {
                st.inBlockComment = true;
                ++i;
                continue;
            }
            if (c == '`') { st.inBacktick = true; continue; }
            bool rawBoundary = (i == 0) ||
                (!std::isalnum(static_cast<unsigned char>(line[i - 1])) && line[i - 1] != '_');
            if (rawBoundary && c == 'r' && i + 1 < line.size() && (line[i + 1] == '"' || line[i + 1] == '\'')) {
                isRaw = true;
                if (line[i + 1] == '"') inDouble = true;
                else inSingle = true;
                ++i;
                continue;
            }
            if (c == '\'') { inSingle = true; isRaw = false; continue; }
            if (c == '"') { inDouble = true; isRaw = false; continue; }
            if (c == '{') { ++st.depth; st.opened = true; }
            else if (c == '}') { --st.depth; }
        } else {
            if (!isRaw && c == '\\' && i + 1 < line.size()) { ++i; continue; }
            if (inSingle && c == '\'') { inSingle = false; isRaw = false; }
            else if (inDouble && c == '"') { inDouble = false; isRaw = false; }
        }
    }
}

size_t leadingIndentWidth(const std::string& line) {
    size_t w = 0;
    for (char c : line) {
        if (c == ' ') ++w;
        else if (c == '\t') w += 4;
        else break;
    }
    return w;
}

bool endsWithSuffix(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

CodegenInjectResult codegenInject(const std::string& path,
                                  const CodegenValue& spec,
                                  const CodegenValue& opts) {
    CodegenInjectResult res;
    res.dryRun = opts.getBool("dryRun", false);

    if (path.empty() || path.find('\0') != std::string::npos) {
        res.error = "path must not be empty or contain null bytes";
        return res;
    }
    if (spec.kind != CodegenValKind::MAP) {
        res.error = "inject spec must be a map";
        return res;
    }
    if (!res.dryRun && !HarnessRuntime::instance().hasCapability(CAP_FS_WRITE)) {
        res.error = "CAP_FS_WRITE capability required for codegen.inject";
        return res;
    }

    std::string mode = spec.getStr("mode", "afterMarker");
    std::string code = spec.getStr("code", "");
    std::string marker = spec.getStr("marker", "");
    std::string target = spec.getStr("target", "");
    bool idempotent = opts.getBool("idempotent", true);

    while (!code.empty() && code.back() == '\n') code.pop_back();
    if (trimCopy(code).empty()) {
        res.error = "inject code must not be empty";
        return res;
    }

    std::string original;
    bool isCrlf = false;
    std::string readErr;
    if (!readInjectFile(path, original, isCrlf, readErr)) {
        res.error = readErr;
        return res;
    }

    if (idempotent && containsTrimmedSnippet(original, code)) {
        res.ok = true;
        res.changed = false;
        return res;
    }

    bool trailingNl = !original.empty() && original.back() == '\n';
    auto lines = splitLines(original);
    std::vector<std::string> codeLines = splitLines(code);
    size_t insertAt = lines.size();
    bool found = false;

    if (mode == "import") {
        int lastImport = -1;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (isImportLine(trimCopy(lines[i]))) lastImport = static_cast<int>(i);
        }
        if (lastImport >= 0) {
            insertAt = static_cast<size_t>(lastImport + 1);
            found = true;
        } else {
            insertAt = 0;
            for (size_t i = 0; i < lines.size(); ++i) {
                std::string t = trimCopy(lines[i]);
                if (t == "<?php" || t.rfind("declare(", 0) == 0 || t.rfind("namespace ", 0) == 0 ||
                    t.rfind("package ", 0) == 0 || t.rfind("#!/", 0) == 0 || t.empty()) {
                    insertAt = i + 1;
                } else {
                    break;
                }
            }
            found = true;
        }
    } else if (mode == "route") {
        if (!marker.empty()) {
            for (size_t i = 0; i < lines.size(); ++i) {
                if (lines[i].find(marker) != std::string::npos) {
                    insertAt = i + 1;
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            insertAt = lines.size();
            found = true;
        }
    } else if (mode == "member") {
        if (target.empty()) {
            res.error = "inject mode 'member' requires 'target' class/struct/impl name";
            return res;
        }
        if (endsWithSuffix(path, ".py")) {
            int startLine = -1;
            size_t baseIndent = 0;
            for (size_t i = 0; i < lines.size(); ++i) {
                std::string t = trimCopy(lines[i]);
                if (t.rfind("class " + target + ":", 0) == 0 ||
                    t.rfind("class " + target + "(", 0) == 0) {
                    startLine = static_cast<int>(i);
                    baseIndent = leadingIndentWidth(lines[i]);
                    break;
                }
            }
            if (startLine < 0) {
                res.error = "Target Python class not found: " + target;
                return res;
            }
            insertAt = lines.size();
            for (size_t i = static_cast<size_t>(startLine) + 1; i < lines.size(); ++i) {
                std::string t = trimCopy(lines[i]);
                if (t.empty() || t[0] == '#') continue;
                if (leadingIndentWidth(lines[i]) <= baseIndent) {
                    insertAt = i;
                    break;
                }
            }
            found = true;
        } else if (endsWithSuffix(path, ".lua")) {
            int startLine = -1;
            for (size_t i = 0; i < lines.size(); ++i) {
                std::string t = trimCopy(lines[i]);
                if (t.find(target + ".__index") != std::string::npos ||
                    t.rfind("local " + target + " = {}", 0) == 0) {
                    startLine = static_cast<int>(i);
                }
            }
            if (startLine < 0) {
                res.error = "Target Lua table/class not found: " + target;
                return res;
            }
            insertAt = static_cast<size_t>(startLine + 1);
            found = true;
        } else if (endsWithSuffix(path, ".sh")) {
            int startLine = -1;
            for (size_t i = 0; i < lines.size(); ++i) {
                if (trimCopy(lines[i]) == "# section: " + target) {
                    startLine = static_cast<int>(i);
                    break;
                }
            }
            if (startLine < 0) {
                res.error = "Target Bash section not found: " + target;
                return res;
            }
            insertAt = lines.size();
            for (size_t i = static_cast<size_t>(startLine) + 1; i < lines.size(); ++i) {
                if (trimCopy(lines[i]).rfind("# section: ", 0) == 0) {
                    insertAt = i;
                    break;
                }
            }
            found = true;
        } else {
            auto hasWordAfter = [&](const std::string& ln, const std::string& pattern) -> bool {
                size_t p = ln.find(pattern);
                if (p == std::string::npos) return false;
                size_t after = p + pattern.size();
                if (after < ln.size()) {
                    unsigned char nc = static_cast<unsigned char>(ln[after]);
                    if (std::isalnum(nc) || nc == '_') return false;
                }
                if (ln.find(';') != std::string::npos && ln.find('{') == std::string::npos) return false;
                return true;
            };
            int startLine = -1;
            for (size_t i = 0; i < lines.size(); ++i) {
                const std::string& ln = lines[i];
                if (hasWordAfter(ln, "class " + target) ||
                    hasWordAfter(ln, "struct " + target) ||
                    hasWordAfter(ln, "impl " + target) ||
                    hasWordAfter(ln, "type " + target + " struct") ||
                    hasWordAfter(ln, "type " + target + " interface") ||
                    hasWordAfter(ln, "const " + target + " = struct")) {
                    startLine = static_cast<int>(i);
                    break;
                }
            }
            if (startLine < 0) {
                res.error = "Target class/struct/impl not found: " + target;
                return res;
            }
            ScanState scan;
            bool splitSingleLine = false;
            for (size_t i = static_cast<size_t>(startLine); i < lines.size(); ++i) {
                updateBraceDepth(lines[i], scan);
                if (scan.opened && scan.depth == 0) {
                    if (i == static_cast<size_t>(startLine)) {
                        size_t closePos = lines[i].rfind('}');
                        if (closePos != std::string::npos) {
                            std::string head = lines[i].substr(0, closePos);
                            std::string tail = lines[i].substr(closePos);
                            while (!head.empty() && (head.back() == ' ' || head.back() == '\t')) head.pop_back();
                            lines[i] = head;
                            lines.insert(lines.begin() + static_cast<ptrdiff_t>(i + 1), tail);
                            insertAt = i + 1;
                            splitSingleLine = true;
                        }
                    }
                    if (!splitSingleLine) insertAt = i;
                    found = true;
                    break;
                }
            }
            if (!found) {
                res.error = "Closing brace not found for target: " + target;
                return res;
            }
        }
    } else if (mode == "afterMarker" || mode == "beforeMarker") {
        if (marker.empty()) {
            res.error = "inject mode '" + mode + "' requires 'marker'";
            return res;
        }
        int matches = 0;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find(marker) != std::string::npos) {
                insertAt = (mode == "afterMarker") ? (i + 1) : i;
                ++matches;
            }
        }
        if (matches == 0) {
            res.error = "Inject marker not found: " + marker;
            return res;
        }
        if (matches > 1) {
            res.error = "Inject marker is ambiguous (" + std::to_string(matches) + " matches): " + marker;
            return res;
        }
        found = true;
    } else {
        res.error = "Unknown inject mode: " + mode;
        return res;
    }

    lines.insert(lines.begin() + static_cast<ptrdiff_t>(insertAt), codeLines.begin(), codeLines.end());
    std::string updated = joinLines(lines, trailingNl || true);
    res.diff = editDiffText(original, updated, path);
    res.changed = (updated != original);

    if (res.dryRun || !res.changed) {
        res.ok = true;
        return res;
    }

    std::string toWrite = restoreEol(updated, isCrlf);
    if (!nevaarize::stdio_io::writeFileAtomic(path, toWrite, 0644)) {
        res.error = "Failed to write injected file atomically: " + path;
        return res;
    }
    res.ok = true;
    return res;
}

} // namespace stdlib
} // namespace nevaarize
