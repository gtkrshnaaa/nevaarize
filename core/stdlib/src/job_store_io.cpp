#include "job_store.hpp"
#include "crypto.hpp"
#include "numeric_text.hpp"
#include "path_util.hpp"
#include "stdio_io.hpp"

#include <chrono>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

namespace {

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
                    out.push_back(hex[(ch >> 4) & 0xF]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

std::string jsonString(const std::string& value) {
    return "\"" + jsonEscape(value) + "\"";
}

std::string serializeRecord(const JobStore::JobRecord& job);

bool parseI64(const std::string& text, int64_t& out) {
    return nevaarize::parseSignedDecimal(text, out);
}

std::string serializeRecord(const JobStore::JobRecord& job) {
    std::string out;
    auto appendField = [&](const char* key, const std::string& value) {
        out += key;
        out += '=';
        out += value;
        out += '\n';
    };
    auto appendInt = [&](const char* key, int64_t value) {
        appendField(key, nevaarize::formatDecimal(value));
    };
    out += "version=1\n";
    appendField("id", job.id);
    appendField("state", job.state);
    appendField("idempotencyKey", base64Encode(job.idempotencyKey));
    appendInt("createdAt", job.createdAt);
    appendInt("startedAt", job.startedAt);
    appendInt("finishedAt", job.finishedAt);
    appendInt("exitCode", job.exitCode);
    appendInt("timeoutMs", job.timeoutMs);
    appendInt("maxOutputBytes", job.maxOutputBytes);
    appendInt("cancelGraceMs", job.cancelGraceMs);
    appendInt("timedOut", job.timedOut ? 1 : 0);
    appendInt("cancelled", job.cancelled ? 1 : 0);
    appendInt("cancelRequested", job.cancelRequested ? 1 : 0);
    appendField("stdout", base64Encode(job.stdoutText));
    appendField("stderr", base64Encode(job.stderrText));
    appendField("error", base64Encode(job.error));
    return out;
}

} // namespace

bool JobStore::jobIdValid(const std::string& id) const {
    if (id.empty() || id.size() > 80) return false;
    for (unsigned char ch : id) {
        bool ok = (ch >= 'a' && ch <= 'z') ||
                  (ch >= 'A' && ch <= 'Z') ||
                  (ch >= '0' && ch <= '9') ||
                  ch == '-';
        if (!ok) return false;
    }
    return true;
}

std::string JobStore::jobDir(const std::string& jobId) const {
    return nevaarize::path_util::joinPath(jobsDir, jobId);
}

std::string JobStore::jobFile(const std::string& jobId) const {
    return nevaarize::path_util::joinPath(jobsDir, jobId + ".job");
}

std::string JobStore::scriptFile(const std::string& jobId) const {
    return nevaarize::path_util::joinPath(jobDir(jobId), "script.nva");
}

int64_t JobStore::nowMs() {
    auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count();
}

std::string JobStore::errorJson(const std::string& error) {
    return "{\"ok\":0,\"error\":" + jsonString(error) + "}";
}

std::string JobStore::jobJsonLocked(const JobRecord& job, bool includeOutput) const {
    std::string out;
    auto appendInt = [&](const char* key, int64_t value) {
        out += ",\"";
        out += key;
        out += "\":";
        out += nevaarize::formatDecimal(value);
    };
    auto appendBool = [&](const char* key, bool value) {
        out += ",\"";
        out += key;
        out += "\":";
        out += value ? "true" : "false";
    };
    out += "{\"id\":";
    out += jsonString(job.id);
    out += ",\"state\":";
    out += jsonString(job.state);
    appendInt("createdAt", job.createdAt);
    appendInt("startedAt", job.startedAt);
    appendInt("finishedAt", job.finishedAt);
    appendInt("exitCode", job.exitCode);
    appendInt("timeoutMs", job.timeoutMs);
    appendInt("maxOutputBytes", job.maxOutputBytes);
    appendBool("timedOut", job.timedOut);
    appendBool("cancelled", job.cancelled);
    appendBool("cancelRequested", job.cancelRequested);
    out += ",\"error\":";
    out += jsonString(job.error);
    if (includeOutput) {
        out += ",\"stdout\":";
        out += jsonString(job.stdoutText);
        out += ",\"stderr\":";
        out += jsonString(job.stderrText);
    }
    out += "}";
    return out;
}

bool JobStore::writeDurable(const std::string& path, const std::string& content) const {
    return nevaarize::stdio_io::writeFileAtomic(path, content, 0600);
}

bool JobStore::persistLocked(const JobRecord& job) const {
    if (storeDir.empty() || !jobIdValid(job.id)) return false;
    if (!nevaarize::path_util::exists(jobDir(job.id)) &&
        !nevaarize::path_util::createDirectories(jobDir(job.id)) &&
        !nevaarize::path_util::isDirectory(jobDir(job.id))) {
        return false;
    }
    return writeDurable(jobFile(job.id), serializeRecord(job));
}

bool JobStore::loadRecordLocked(const std::string& path, JobRecord& out) const {
    std::string content;
    if (!nevaarize::stdio_io::readFile(path, content)) return false;
    std::unordered_map<std::string, std::string> fields;
    size_t pos = 0;
    while (pos <= content.size()) {
        size_t end = content.find('\n', pos);
        if (end == std::string::npos) end = content.size();
        std::string line = content.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos) {
            fields[line.substr(0, eq)] = line.substr(eq + 1);
        }
        if (end == content.size()) break;
        pos = end + 1;
    }
    auto textField = [&](const char* key, std::string& target, bool decoded) -> bool {
        auto it = fields.find(key);
        if (it == fields.end()) {
            target.clear();
            return true;
        }
        if (!decoded) {
            target = it->second;
            return true;
        }
        std::string decodedValue;
        if (!base64Decode(it->second, decodedValue)) return false;
        target = std::move(decodedValue);
        return true;
    };
    auto intField = [&](const char* key, int64_t& target) -> bool {
        auto it = fields.find(key);
        if (it == fields.end()) return true;
        return parseI64(it->second, target);
    };
    auto boolField = [&](const char* key, bool& target) -> bool {
        auto it = fields.find(key);
        if (it == fields.end()) return true;
        target = it->second == "1";
        return true;
    };
    JobRecord loaded;
    if (!textField("id", loaded.id, false) ||
        !textField("state", loaded.state, false) ||
        !textField("idempotencyKey", loaded.idempotencyKey, true) ||
        !textField("stdout", loaded.stdoutText, true) ||
        !textField("stderr", loaded.stderrText, true) ||
        !textField("error", loaded.error, true)) {
        return false;
    }
    if (!jobIdValid(loaded.id) || loaded.state.empty()) return false;
    if (!intField("createdAt", loaded.createdAt) ||
        !intField("startedAt", loaded.startedAt) ||
        !intField("finishedAt", loaded.finishedAt) ||
        !intField("exitCode", loaded.exitCode) ||
        !intField("timeoutMs", loaded.timeoutMs) ||
        !intField("maxOutputBytes", loaded.maxOutputBytes) ||
        !intField("cancelGraceMs", loaded.cancelGraceMs) ||
        !boolField("timedOut", loaded.timedOut) ||
        !boolField("cancelled", loaded.cancelled) ||
        !boolField("cancelRequested", loaded.cancelRequested)) {
        return false;
    }
    out = std::move(loaded);
    return true;
}

} // namespace stdlib
} // namespace nevaarize
