/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * edit.cpp - Atomic surgical source editing and unified diff implementation.
 */

#include "edit.hpp"
#include "regex_engine.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace nevaarize {
namespace stdlib {

namespace {

std::atomic<uint64_t> gTempSeq{0};

bool readFileExact(const std::string& path, std::string& out, mode_t& mode, std::string& error) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) {
        error = "Cannot stat file: " + path + " (" + std::strerror(errno) + ")";
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        error = "Not a regular file: " + path;
        return false;
    }
    mode = st.st_mode & 07777;
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        error = "Cannot open file for reading: " + path + " (" + std::strerror(errno) + ")";
        return false;
    }
    out.clear();
    if (st.st_size > 0) out.reserve(static_cast<size_t>(st.st_size));
    char buf[16384];
    for (;;) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            out.append(buf, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) break;
        if (errno == EINTR) continue;
        error = "Failed while reading file: " + path + " (" + std::strerror(errno) + ")";
        ::close(fd);
        return false;
    }
    ::close(fd);
    return true;
}

bool writeFileAtomicWithMode(const std::string& path, const std::string& content,
                             mode_t mode, std::string& error) {
    size_t slash = path.find_last_of('/');
    std::string dir = (slash == std::string::npos) ? "." : path.substr(0, slash == 0 ? 1 : slash);
    uint64_t seq = gTempSeq.fetch_add(1, std::memory_order_relaxed);
    std::string tmpPath = dir + "/.nevaarize.edit." + std::to_string(::getpid()) +
                          "." + std::to_string(seq) + ".tmp";

    int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0) {
        error = "Cannot create temp file: " + tmpPath + " (" + std::strerror(errno) + ")";
        return false;
    }

    size_t writtenTotal = 0;
    while (writtenTotal < content.size()) {
        ssize_t n = ::write(fd, content.data() + writtenTotal, content.size() - writtenTotal);
        if (n > 0) {
            writtenTotal += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        error = "Write failed for temp file: " + std::string(std::strerror(errno));
        ::close(fd);
        ::unlink(tmpPath.c_str());
        return false;
    }

    if (::fsync(fd) != 0) {
        error = "fsync failed: " + std::string(std::strerror(errno));
        ::close(fd);
        ::unlink(tmpPath.c_str());
        return false;
    }
    if (::close(fd) != 0) {
        error = "close failed: " + std::string(std::strerror(errno));
        ::unlink(tmpPath.c_str());
        return false;
    }
    ::chmod(tmpPath.c_str(), mode);
    if (::rename(tmpPath.c_str(), path.c_str()) != 0) {
        error = "rename failed: " + std::string(std::strerror(errno));
        ::unlink(tmpPath.c_str());
        return false;
    }
    int dirFd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirFd >= 0) {
        ::fsync(dirFd);
        ::close(dirFd);
    }
    return true;
}

bool hasCrlf(const std::string& text) {
    return text.find("\r\n") != std::string::npos;
}

std::vector<std::string> splitLinesNormalized(const std::string& text, bool& trailingNewline) {
    std::vector<std::string> lines;
    trailingNewline = false;
    if (text.empty()) return lines;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) {
            std::string line = text.substr(pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(std::move(line));
            break;
        }
        std::string line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        pos = nl + 1;
        if (pos == text.size()) {
            trailingNewline = true;
        }
    }
    return lines;
}

std::string joinLinesWithEnding(const std::vector<std::string>& lines,
                                bool useCrlf, bool trailingNewline) {
    if (lines.empty()) return "";
    const char* eol = useCrlf ? "\r\n" : "\n";
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        out += lines[i];
        if (i + 1 < lines.size() || trailingNewline) {
            out += eol;
        }
    }
    return out;
}

int64_t countOccurrences(const std::string& text, const std::string& target) {
    if (target.empty()) return 0;
    int64_t count = 0;
    size_t pos = 0;
    while ((pos = text.find(target, pos)) != std::string::npos) {
        ++count;
        pos += target.size();
    }
    return count;
}

std::string replaceAllLiteral(const std::string& text,
                              const std::string& target,
                              const std::string& replacement) {
    std::string out;
    out.reserve(text.size());
    size_t pos = 0;
    size_t hit = 0;
    while ((hit = text.find(target, pos)) != std::string::npos) {
        out.append(text, pos, hit - pos);
        out.append(replacement);
        pos = hit + target.size();
    }
    out.append(text, pos, text.size() - pos);
    return out;
}

EditResult failResult(const std::string& error) {
    EditResult r;
    r.ok = false;
    r.changed = false;
    r.count = 0;
    r.error = error;
    return r;
}

} // namespace

std::string editDiffText(const std::string& oldText,
                         const std::string& newText,
                         const std::string& label) {
    if (oldText == newText) return "";
    bool oldTrailing = false;
    bool newTrailing = false;
    std::vector<std::string> a = splitLinesNormalized(oldText, oldTrailing);
    std::vector<std::string> b = splitLinesNormalized(newText, newTrailing);

    size_t prefix = 0;
    size_t minLen = std::min(a.size(), b.size());
    while (prefix < minLen && a[prefix] == b[prefix]) {
        ++prefix;
    }

    size_t suffix = 0;
    while (suffix < (minLen - prefix) &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) {
        ++suffix;
    }

    size_t aMidEnd = a.size() - suffix;
    size_t bMidEnd = b.size() - suffix;

    constexpr size_t kContext = 3;
    size_t ctxStart = prefix > kContext ? prefix - kContext : 0;
    size_t aCtxEnd = std::min(a.size(), aMidEnd + kContext);
    size_t bCtxEnd = std::min(b.size(), bMidEnd + kContext);

    size_t oldCount = aCtxEnd - ctxStart;
    size_t newCount = bCtxEnd - ctxStart;
    size_t oldStart = oldCount == 0 ? ctxStart : ctxStart + 1;
    size_t newStart = newCount == 0 ? ctxStart : ctxStart + 1;

    std::string name = label.empty() ? "file" : label;
    std::string out;
    out += "--- a/" + name + "\n";
    out += "+++ b/" + name + "\n";
    out += "@@ -" + std::to_string(oldStart) + "," + std::to_string(oldCount) +
           " +" + std::to_string(newStart) + "," + std::to_string(newCount) + " @@\n";

    for (size_t i = ctxStart; i < prefix; ++i) {
        out += " " + a[i] + "\n";
    }
    for (size_t i = prefix; i < aMidEnd; ++i) {
        out += "-" + a[i] + "\n";
    }
    for (size_t i = prefix; i < bMidEnd; ++i) {
        out += "+" + b[i] + "\n";
    }
    for (size_t i = aMidEnd; i < aCtxEnd; ++i) {
        out += " " + a[i] + "\n";
    }
    return out;
}

std::string editDiffFile(const std::string& path, const std::string& newText) {
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return "";
    return editDiffText(oldText, newText, path);
}

EditResult editReplaceExact(const std::string& path,
                            const std::string& target,
                            const std::string& replacement) {
    if (target.empty()) return failResult("Target string must not be empty");
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    int64_t count = countOccurrences(oldText, target);
    if (count == 0) return failResult("Target string not found in " + path);

    std::string newText = replaceAllLiteral(oldText, target, replacement);
    EditResult res;
    res.ok = true;
    res.changed = (newText != oldText);
    res.count = count;
    res.diff = editDiffText(oldText, newText, path);
    if (res.changed && !writeFileAtomicWithMode(path, newText, mode, error)) {
        return failResult(error);
    }
    return res;
}

EditResult editReplaceUnique(const std::string& path,
                             const std::string& target,
                             const std::string& replacement) {
    if (target.empty()) return failResult("Target string must not be empty");
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    int64_t count = countOccurrences(oldText, target);
    if (count == 0) return failResult("Target string not found in " + path);
    if (count > 1) {
        return failResult("Target string is ambiguous: found " +
                          std::to_string(count) + " occurrences in " + path);
    }

    size_t pos = oldText.find(target);
    std::string newText = oldText.substr(0, pos) + replacement + oldText.substr(pos + target.size());
    EditResult res;
    res.ok = true;
    res.changed = (newText != oldText);
    res.count = 1;
    res.diff = editDiffText(oldText, newText, path);
    if (res.changed && !writeFileAtomicWithMode(path, newText, mode, error)) {
        return failResult(error);
    }
    return res;
}

EditResult editPreviewReplace(const std::string& path,
                              const std::string& target,
                              const std::string& replacement) {
    if (target.empty()) return failResult("Target string must not be empty");
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    int64_t count = countOccurrences(oldText, target);
    EditResult res;
    res.ok = true;
    res.count = count;
    if (count == 0) {
        res.changed = false;
        return res;
    }
    std::string newText = replaceAllLiteral(oldText, target, replacement);
    res.changed = (newText != oldText);
    res.diff = editDiffText(oldText, newText, path);
    return res;
}

EditResult editReplaceRegex(const std::string& path,
                            const std::string& pattern,
                            const std::string& replacement) {
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    std::vector<std::string> matches;
    if (!regexFindAll(pattern, oldText, matches, error)) return failResult(error);
    if (matches.empty()) return failResult("Regex pattern did not match in " + path);

    std::string newText;
    if (!regexReplaceAll(pattern, oldText, replacement, newText, error)) return failResult(error);

    EditResult res;
    res.ok = true;
    res.changed = (newText != oldText);
    res.count = static_cast<int64_t>(matches.size());
    res.diff = editDiffText(oldText, newText, path);
    if (res.changed && !writeFileAtomicWithMode(path, newText, mode, error)) {
        return failResult(error);
    }
    return res;
}

EditResult editReplaceRange(const std::string& path,
                            int64_t startLine,
                            int64_t endLine,
                            const std::string& replacement) {
    if (startLine <= 0 || endLine < startLine) {
        return failResult("Invalid line range: startLine must be >= 1 and endLine >= startLine");
    }
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    bool crlf = hasCrlf(oldText);
    bool trailing = false;
    std::vector<std::string> lines = splitLinesNormalized(oldText, trailing);
    if (static_cast<size_t>(endLine) > lines.size()) {
        return failResult("Line range exceeds file length (" + std::to_string(lines.size()) + ")");
    }

    bool repTrailing = false;
    std::vector<std::string> repLines = splitLinesNormalized(replacement, repTrailing);
    if (replacement.empty()) {
        repLines.clear();
    }

    std::vector<std::string> updated;
    updated.reserve(lines.size() - static_cast<size_t>(endLine - startLine + 1) + repLines.size());
    for (int64_t i = 0; i < startLine - 1; ++i) updated.push_back(lines[static_cast<size_t>(i)]);
    for (const auto& l : repLines) updated.push_back(l);
    for (size_t i = static_cast<size_t>(endLine); i < lines.size(); ++i) updated.push_back(lines[i]);

    std::string newText = joinLinesWithEnding(updated, crlf, trailing || (!updated.empty() && repTrailing));
    EditResult res;
    res.ok = true;
    res.changed = (newText != oldText);
    res.count = endLine - startLine + 1;
    res.diff = editDiffText(oldText, newText, path);
    if (res.changed && !writeFileAtomicWithMode(path, newText, mode, error)) {
        return failResult(error);
    }
    return res;
}

EditResult editInsertLines(const std::string& path,
                           int64_t afterLine,
                           const std::string& text) {
    if (afterLine < 0) return failResult("afterLine must be >= 0");
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    bool crlf = hasCrlf(oldText);
    bool trailing = false;
    std::vector<std::string> lines = splitLinesNormalized(oldText, trailing);
    if (static_cast<size_t>(afterLine) > lines.size()) {
        return failResult("afterLine exceeds file length (" + std::to_string(lines.size()) + ")");
    }

    bool addTrailing = false;
    std::vector<std::string> addLines = splitLinesNormalized(text, addTrailing);
    if (addLines.empty()) {
        EditResult res;
        res.ok = true;
        return res;
    }

    std::vector<std::string> updated;
    updated.reserve(lines.size() + addLines.size());
    for (int64_t i = 0; i < afterLine; ++i) updated.push_back(lines[static_cast<size_t>(i)]);
    for (const auto& l : addLines) updated.push_back(l);
    for (size_t i = static_cast<size_t>(afterLine); i < lines.size(); ++i) updated.push_back(lines[i]);

    std::string newText = joinLinesWithEnding(updated, crlf, trailing || addTrailing);
    EditResult res;
    res.ok = true;
    res.changed = (newText != oldText);
    res.count = static_cast<int64_t>(addLines.size());
    res.diff = editDiffText(oldText, newText, path);
    if (res.changed && !writeFileAtomicWithMode(path, newText, mode, error)) {
        return failResult(error);
    }
    return res;
}

EditResult editReplaceFirst(const std::string& path,
                            const std::string& target,
                            const std::string& replacement) {
    return editReplaceNth(path, target, replacement, 1);
}

EditResult editReplaceLast(const std::string& path,
                           const std::string& target,
                           const std::string& replacement) {
    return editReplaceNth(path, target, replacement, -1);
}

EditResult editReplaceNth(const std::string& path,
                          const std::string& target,
                          const std::string& replacement,
                          int64_t occurrence) {
    if (target.empty()) return failResult("Target string must not be empty");
    if (occurrence == 0) return failResult("occurrence must be non-zero (1-indexed, or -1 for last)");
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    std::vector<size_t> positions;
    size_t pos = 0;
    while ((pos = oldText.find(target, pos)) != std::string::npos) {
        positions.push_back(pos);
        pos += target.size();
    }
    if (positions.empty()) return failResult("Target string not found in " + path);

    int64_t idx = occurrence > 0 ? occurrence - 1 : static_cast<int64_t>(positions.size()) + occurrence;
    if (idx < 0 || static_cast<size_t>(idx) >= positions.size()) {
        return failResult("occurrence " + std::to_string(occurrence) +
                          " out of range (" + std::to_string(positions.size()) + " matches)");
    }

    size_t hit = positions[static_cast<size_t>(idx)];
    std::string newText = oldText.substr(0, hit) + replacement + oldText.substr(hit + target.size());
    EditResult res;
    res.ok = true;
    res.changed = (newText != oldText);
    res.count = 1;
    res.diff = editDiffText(oldText, newText, path);
    if (res.changed && !writeFileAtomicWithMode(path, newText, mode, error)) {
        return failResult(error);
    }
    return res;
}

EditResult editReplaceInRange(const std::string& path,
                              int64_t startLine,
                              int64_t endLine,
                              const std::string& target,
                              const std::string& replacement) {
    if (target.empty()) return failResult("Target string must not be empty");
    if (startLine <= 0 || endLine < startLine) {
        return failResult("Invalid line range: startLine must be >= 1 and endLine >= startLine");
    }
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    bool crlf = hasCrlf(oldText);
    bool trailing = false;
    std::vector<std::string> lines = splitLinesNormalized(oldText, trailing);
    if (static_cast<size_t>(endLine) > lines.size()) {
        return failResult("Line range exceeds file length (" + std::to_string(lines.size()) + ")");
    }

    std::vector<std::string> sub(lines.begin() + (startLine - 1), lines.begin() + endLine);
    std::string subText = joinLinesWithEnding(sub, crlf, false);
    int64_t count = countOccurrences(subText, target);
    if (count == 0) {
        return failResult("Target string not found in lines " +
                          std::to_string(startLine) + ".." + std::to_string(endLine));
    }

    std::string replacedSub = replaceAllLiteral(subText, target, replacement);
    bool repTrailing = false;
    std::vector<std::string> repLines = splitLinesNormalized(replacedSub, repTrailing);
    if (replacedSub.empty()) repLines.clear();

    std::vector<std::string> updated;
    updated.reserve(lines.size() - sub.size() + repLines.size());
    for (int64_t i = 0; i < startLine - 1; ++i) updated.push_back(lines[static_cast<size_t>(i)]);
    for (const auto& l : repLines) updated.push_back(l);
    for (size_t i = static_cast<size_t>(endLine); i < lines.size(); ++i) updated.push_back(lines[i]);

    std::string newText = joinLinesWithEnding(updated, crlf, trailing);
    EditResult res;
    res.ok = true;
    res.changed = (newText != oldText);
    res.count = count;
    res.diff = editDiffText(oldText, newText, path);
    if (res.changed && !writeFileAtomicWithMode(path, newText, mode, error)) {
        return failResult(error);
    }
    return res;
}

EditResult editReplaceBatch(const std::string& path,
                            const std::vector<std::string>& targets,
                            const std::vector<std::string>& replacements) {
    if (targets.empty()) return failResult("targets array must not be empty");
    if (targets.size() != replacements.size()) {
        return failResult("targets and replacements must have the same length");
    }
    std::string oldText;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, oldText, mode, error)) return failResult(error);

    std::string current = oldText;
    int64_t totalCount = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (targets[i].empty()) {
            return failResult("Batch target at index " + std::to_string(i) + " must not be empty");
        }
        int64_t c = countOccurrences(current, targets[i]);
        if (c == 0) {
            return failResult("Batch target at index " + std::to_string(i) + " not found in " + path);
        }
        current = replaceAllLiteral(current, targets[i], replacements[i]);
        totalCount += c;
    }

    EditResult res;
    res.ok = true;
    res.changed = (current != oldText);
    res.count = totalCount;
    res.diff = editDiffText(oldText, current, path);
    if (res.changed && !writeFileAtomicWithMode(path, current, mode, error)) {
        return failResult(error);
    }
    return res;
}

int64_t editCountLines(const std::string& path) {
    std::string text;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, text, mode, error)) return -1;
    bool trailing = false;
    return static_cast<int64_t>(splitLinesNormalized(text, trailing).size());
}

std::vector<EditLineMatch> editFindLines(const std::string& path,
                                         const std::string& needle) {
    std::vector<EditLineMatch> out;
    if (needle.empty()) return out;
    std::string text;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, text, mode, error)) return out;
    bool trailing = false;
    std::vector<std::string> lines = splitLinesNormalized(text, trailing);
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].find(needle) != std::string::npos) {
            out.push_back({static_cast<int64_t>(i + 1), lines[i]});
        }
    }
    return out;
}

std::vector<EditLineMatch> editFindRegexLines(const std::string& path,
                                              const std::string& pattern) {
    std::vector<EditLineMatch> out;
    if (pattern.empty()) return out;
    std::string text;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, text, mode, error)) return out;
    bool trailing = false;
    std::vector<std::string> lines = splitLinesNormalized(text, trailing);
    for (size_t i = 0; i < lines.size(); ++i) {
        auto m = regexSearch(pattern, lines[i]);
        if (!m.ok) return {};
        if (m.matched) {
            out.push_back({static_cast<int64_t>(i + 1), lines[i]});
        }
    }
    return out;
}

EditResult editDeleteRange(const std::string& path,
                           int64_t startLine,
                           int64_t endLine) {
    return editReplaceRange(path, startLine, endLine, "");
}

std::string editReadLines(const std::string& path,
                          int64_t startLine,
                          int64_t endLine) {
    std::string text;
    mode_t mode = 0644;
    std::string error;
    if (!readFileExact(path, text, mode, error)) return "";

    bool trailing = false;
    std::vector<std::string> lines = splitLinesNormalized(text, trailing);
    if (lines.empty()) return "";

    size_t start = startLine > 1 ? static_cast<size_t>(startLine - 1) : 0;
    size_t end = (endLine <= 0 || static_cast<size_t>(endLine) > lines.size())
        ? lines.size()
        : static_cast<size_t>(endLine);
    if (start >= lines.size() || start >= end) return "";

    std::string out;
    for (size_t i = start; i < end; ++i) {
        out += std::to_string(i + 1) + ": " + lines[i] + "\n";
    }
    return out;
}

} // namespace stdlib
} // namespace nevaarize
