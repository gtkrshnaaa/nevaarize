#include "crash_report.hpp"
#include "numeric_text.hpp"
#include "path_util.hpp"
#include "runtime_policy.hpp"
#include "stdio_io.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <errno.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace nevaarize::crash_report {
namespace {

std::string upperName(const std::string& name) {
    std::string out = name;
    for (char& ch : out) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    return out;
}

bool sensitiveName(const std::string& name) {
    std::string upper = upperName(name);
    static const char* needles[] = {
        "TOKEN", "SECRET", "PASSWORD", "PASSWD", "API_KEY", "APIKEY",
        "PRIVATE_KEY", "CREDENTIAL", "AUTH"
    };
    for (const char* needle : needles) {
        if (upper.find(needle) != std::string::npos) return true;
    }
    return false;
}

std::string redactSecrets(std::string text) {
    if (!environ) return text;
    for (char** item = environ; *item; ++item) {
        std::string raw(*item);
        size_t eq = raw.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string name = raw.substr(0, eq);
        if (!sensitiveName(name)) continue;
        std::string value = raw.substr(eq + 1);
        if (value.size() < 4 || value.size() > 4096) continue;
        size_t pos = 0;
        while ((pos = text.find(value, pos)) != std::string::npos) {
            text.replace(pos, value.size(), "[REDACTED]");
            pos += 10;
        }
    }
    return text;
}

std::string jsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    const char* hex = "0123456789abcdef";
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[ch >> 4]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
        }
    }
    return out;
}

std::string trimBounded(const std::string& value, size_t limit) {
    if (value.size() <= limit) return value;
    return value.substr(0, limit - 3) + "...";
}

std::string sourceExcerpt(const std::string& scriptPath) {
    if (scriptPath.empty() || scriptPath.size() > 1024) return "";
    std::string source;
    int64_t size = nevaarize::path_util::fileSize(scriptPath);
    if (size <= 0 || size > 1024 * 1024) return "";
    if (!nevaarize::stdio_io::readFile(scriptPath, source)) return "";
    std::string out;
    size_t pos = 0;
    int lines = 0;
    while (pos < source.size() && lines < 8 && out.size() < 2048) {
        size_t end = source.find('\n', pos);
        if (end == std::string::npos) end = source.size();
        std::string line = source.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        line = redactSecrets(trimBounded(line, 240));
        if (lines > 0) out += "\n";
        out += line;
        ++lines;
        if (end >= source.size()) break;
        pos = end + 1;
    }
    return out;
}

} // namespace

std::string redactText(const std::string& text) {
    return redactSecrets(text);
}

bool enabled() {
    const char* raw = std::getenv("NEVAARIZE_CRASH_REPORT");
    return raw && *raw && !(raw[0] == '0' && raw[1] == '\0');
}

bool verbose() {
    const char* report = std::getenv("NEVAARIZE_CRASH_REPORT");
    const char* dump = std::getenv("NEVAARIZE_CRASH_DUMP");
    if (report && std::strcmp(report, "verbose") == 0) return true;
    return dump && std::strcmp(dump, "verbose") == 0;
}

std::string build(const std::string& errorText, const std::string& scriptPath,
                  const std::string& mode) {
    std::string cleanError = redactSecrets(trimBounded(errorText, 1024));
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos <= cleanError.size() && lines.size() < 16) {
        size_t end = cleanError.find('\n', pos);
        if (end == std::string::npos) end = cleanError.size();
        if (end > pos) lines.push_back(cleanError.substr(pos, std::min<size_t>(end - pos, 512)));
        if (end >= cleanError.size()) break;
        pos = end + 1;
    }
    std::string out = "{\"crashReport\":{\"schema\":\"nevaarize-crash-v1\",\"mode\":\"" +
        jsonEscape(trimBounded(mode, 32)) + "\",\"script\":\"" +
        jsonEscape(trimBounded(redactSecrets(scriptPath), 512)) +
        "\",\"error\":\"" + jsonEscape(cleanError) + "\",\"diagnostics\":[";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) out += ",";
        out += "{\"message\":\"" + jsonEscape(lines[i]) + "\"}";
    }
    out += "],\"resourceLimits\":{\"memoryBudgetBytes\":" +
        nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::memoryBudgetBytes())) +
        ",\"maxHandles\":" + nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::maxHandleLimit())) +
        ",\"maxAsyncQueue\":" + nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::maxAsyncQueueLimit())) +
        ",\"workerMemoryBytes\":" + nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::workerMemoryLimitBytes())) +
        ",\"workerNoFile\":" + nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::workerNoFileLimit())) +
        ",\"workerFileSizeBytes\":" + nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::workerFileSizeLimit())) +
        ",\"workerMaxProcesses\":" + nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::workerProcessLimit())) +
        ",\"httpMaxBodyBytes\":" + nevaarize::formatDecimal(static_cast<int64_t>(nevaarize::httpMaxBodyBytesLimit())) +
        "}";
    if (verbose()) {
        out += ",\"verbose\":{\"sourceExcerpt\":\"" +
            jsonEscape(sourceExcerpt(scriptPath)) + "\"}";
    }
    out += "}}";
    return out;
}

std::string crashLogPath() {
    if (const char* overridePath = std::getenv("NEVAARIZE_CRASH_LOG")) {
        if (overridePath[0] != '\0') return std::string(overridePath);
    }
    if (const char* xdgState = std::getenv("XDG_STATE_HOME")) {
        if (xdgState[0] != '\0') return std::string(xdgState) + "/nevaarize/crashes.jsonl";
    }
    if (const char* home = std::getenv("HOME")) {
        if (home[0] != '\0') return std::string(home) + "/.local/state/nevaarize/crashes.jsonl";
    }
    return {};
}

void ensureParentDirs(const std::string& filePath) {
    size_t slash = filePath.find_last_of('/');
    if (slash == std::string::npos || slash == 0) return;
    std::string dir = filePath.substr(0, slash);
    std::string cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == '/' && cur.size() > 1) {
            ::mkdir(cur.c_str(), 0700);
        }
    }
    ::mkdir(cur.c_str(), 0700);
}

void persistCrashLog(const std::string& reportLine) {
    constexpr off_t kMaxCrashLogBytes = 2 * 1024 * 1024;
    std::string path = crashLogPath();
    if (path.empty()) return;
    ensureParentDirs(path);
    struct stat st {};
    if (::stat(path.c_str(), &st) == 0 && st.st_size >= kMaxCrashLogBytes) {
        std::string rotated = path + ".1";
        ::rename(path.c_str(), rotated.c_str());
    }
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return;
    size_t offset = 0;
    while (offset < reportLine.size()) {
        ssize_t n = ::write(fd, reportLine.data() + offset, reportLine.size() - offset);
        if (n > 0) { offset += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    ::close(fd);
}

void emit(const std::string& errorText, const std::string& scriptPath,
          const std::string& mode) {
    if (!enabled()) return;
    std::string report = build(errorText, scriptPath, mode);
    report.push_back('\n');
    persistCrashLog(report);
    size_t offset = 0;
    while (offset < report.size()) {
        ssize_t n = ::write(STDERR_FILENO, report.data() + offset, report.size() - offset);
        if (n > 0) { offset += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
}

} // namespace nevaarize::crash_report
