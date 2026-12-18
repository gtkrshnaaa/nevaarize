#include "job_store.hpp"
#include "crypto.hpp"
#include "path_util.hpp"
#include "stdio_io.hpp"

#include <chrono>
#include <cstdlib>
#include <sstream>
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
    if (text.empty()) return false;
    char* end = nullptr;
    long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') return false;
    out = static_cast<int64_t>(value);
    return true;
}

std::string serializeRecord(const JobStore::JobRecord& job) {
    std::ostringstream out;
    out << "version=1\n";
    out << "id=" << job.id << "\n";
    out << "state=" << job.state << "\n";
    out << "idempotencyKey=" << base64Encode(job.idempotencyKey) << "\n";
    out << "createdAt=" << job.createdAt << "\n";
    out << "startedAt=" << job.startedAt << "\n";
    out << "finishedAt=" << job.finishedAt << "\n";
    out << "exitCode=" << job.exitCode << "\n";
    out << "timeoutMs=" << job.timeoutMs << "\n";
    out << "maxOutputBytes=" << job.maxOutputBytes << "\n";
    out << "cancelGraceMs=" << job.cancelGraceMs << "\n";
    out << "timedOut=" << (job.timedOut ? 1 : 0) << "\n";
    out << "cancelled=" << (job.cancelled ? 1 : 0) << "\n";
    out << "cancelRequested=" << (job.cancelRequested ? 1 : 0) << "\n";
    out << "stdout=" << base64Encode(job.stdoutText) << "\n";
    out << "stderr=" << base64Encode(job.stderrText) << "\n";
    out << "error=" << base64Encode(job.error) << "\n";
    return out.str();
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
    std::ostringstream out;
    out << "{"
        << "\"id\":" << jsonString(job.id) << ","
        << "\"state\":" << jsonString(job.state) << ","
        << "\"createdAt\":" << job.createdAt << ","
        << "\"startedAt\":" << job.startedAt << ","
        << "\"finishedAt\":" << job.finishedAt << ","
        << "\"exitCode\":" << job.exitCode << ","
        << "\"timeoutMs\":" << job.timeoutMs << ","
        << "\"maxOutputBytes\":" << job.maxOutputBytes << ","
        << "\"timedOut\":" << (job.timedOut ? "true" : "false") << ","
        << "\"cancelled\":" << (job.cancelled ? "true" : "false") << ","
        << "\"cancelRequested\":" << (job.cancelRequested ? "true" : "false") << ","
        << "\"error\":" << jsonString(job.error);
    if (includeOutput) {
        out << ",\"stdout\":" << jsonString(job.stdoutText)
            << ",\"stderr\":" << jsonString(job.stderrText);
    }
    out << "}";
    return out.str();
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
    std::istringstream input(content);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        fields[line.substr(0, eq)] = line.substr(eq + 1);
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
