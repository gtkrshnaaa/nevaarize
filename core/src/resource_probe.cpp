/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * ResourceProbe.cpp - Linux cgroup and host resource probing.
 */

#include "resource_probe.hpp"
#include "numeric_text.hpp"
#include "stdio_io.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <sched.h>
#endif

namespace nevaarize {

namespace {

constexpr unsigned long long kMaxFiniteCgroupBytes = (1ULL << 55);

std::string probeRoot() {
    const char* root = std::getenv("NEVAARIZE_RESOURCE_TEST_ROOT");
    return root ? std::string(root) : std::string();
}

std::string pathFor(const std::string& root, const char* absolutePath) {
    if (root.empty()) return std::string(absolutePath);
    std::string result = root;
    while (result.size() > 1 && result.back() == '/') result.pop_back();
    result += absolutePath;
    return result;
}

bool readFirstLine(const std::string& path, std::string& line) {
    std::string text;
    if (!nevaarize::stdio_io::readFile(path, text) || text.empty()) return false;
    size_t end = text.find('\n');
    if (end == std::string::npos) end = text.size();
    line.assign(text.data(), end);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' ||
                             line.back() == ' ' || line.back() == '\t')) {
        line.pop_back();
    }
    return true;
}

bool parseUnsignedToken(const std::string& text, unsigned long long maxValue,
                        unsigned long long& value) {
    if (text.empty()) return false;
    unsigned long long parsed = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') return false;
        unsigned digit = static_cast<unsigned>(ch - '0');
        if (parsed > (maxValue - digit) / 10ULL) return false;
        parsed = parsed * 10ULL + digit;
    }
    value = parsed;
    return true;
}

bool readSelfCgroupPath(const std::string& root, bool v2, const char* controller,
                        std::string& relativePath) {
    std::string text;
    if (!nevaarize::stdio_io::readFile(pathFor(root, "/proc/self/cgroup"), text)) return false;
    bool found = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line(text.data() + pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        size_t firstColon = line.find(':');
        if (firstColon == std::string::npos) continue;
        size_t secondColon = line.find(':', firstColon + 1);
        if (secondColon == std::string::npos) continue;
        if (v2) {
            if (line.compare(0, firstColon, "0") == 0 && secondColon == firstColon + 1) {
                relativePath = line.substr(secondColon + 1);
                found = true;
                break;
            }
            continue;
        }
        std::string controllers = line.substr(firstColon + 1, secondColon - firstColon - 1);
        size_t start = 0;
        while (start <= controllers.size()) {
            size_t comma = controllers.find(',', start);
            std::string token = controllers.substr(
                start, comma == std::string::npos ? std::string::npos : comma - start);
            if (token == controller) {
                relativePath = line.substr(secondColon + 1);
                found = true;
                break;
            }
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        if (found) break;
    }
    return found;
}

std::vector<std::string> cgroupDirectories(const std::string& root, const char* basePath,
                                           const std::string& relativePath) {
    std::string base = pathFor(root, basePath);
    while (base.size() > 1 && base.back() == '/') base.pop_back();
    std::string leaf = base;
    if (!relativePath.empty() && relativePath != "/") {
        if (relativePath[0] == '/') leaf += relativePath;
        else leaf += "/" + relativePath;
    }
    while (leaf.size() > 1 && leaf.back() == '/') leaf.pop_back();
    std::vector<std::string> dirs;
    dirs.push_back(leaf);
    while (dirs.back().size() > base.size()) {
        size_t slash = dirs.back().find_last_of('/');
        if (slash == std::string::npos) break;
        std::string parent = dirs.back().substr(0, slash);
        if (parent.size() < base.size()) break;
        dirs.push_back(parent);
    }
    return dirs;
}

bool readKeyValueFile(const std::string& path, const char* key, unsigned long long& value) {
    std::string text;
    if (!nevaarize::stdio_io::readFile(path, text)) return false;
    const size_t keyLength = std::strlen(key);
    bool found = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        bool hasNewline = end != std::string::npos;
        if (!hasNewline) end = text.size();
        std::string buffer(text.data() + pos, end - pos);
        if (hasNewline) buffer.push_back('\n');
        pos = end + 1;
        if (std::strncmp(buffer.c_str(), key, keyLength) != 0) continue;
        const char* cursor = buffer.c_str() + keyLength;
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        const char* numStart = cursor;
        while (*cursor >= '0' && *cursor <= '9') ++cursor;
        if (cursor == numStart) continue;
        uint64_t parsed = 0;
        if (!nevaarize::parseUnsignedDecimal(std::string_view(numStart, static_cast<size_t>(cursor - numStart)), parsed)) continue;
        while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') ++cursor;
        if (cursor[0] == 'k' && cursor[1] == 'B') {
            cursor += 2;
            while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') ++cursor;
        }
        if (*cursor != '\0') continue;
        value = parsed;
        found = true;
        break;
    }
    return found;
}

size_t readOwnRssBytes(const std::string& root) {
    unsigned long long kb = 0;
    if (readKeyValueFile(pathFor(root, "/proc/self/status"), "VmRSS:", kb)) {
        if (kb <= static_cast<unsigned long long>(static_cast<size_t>(-1)) / 1024ULL) {
            return static_cast<size_t>(kb * 1024ULL);
        }
    }
    return 0;
}

bool readHostMemory(const std::string& root, size_t& totalBytes, size_t& availableBytes) {
    std::string text;
    if (!nevaarize::stdio_io::readFile(pathFor(root, "/proc/meminfo"), text)) return false;
    unsigned long long totalKb = 0;
    unsigned long long availableKb = 0;
    unsigned long long freeKb = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        bool hasNewline = end != std::string::npos;
        if (!hasNewline) end = text.size();
        std::string buffer(text.data() + pos, end - pos);
        if (hasNewline) buffer.push_back('\n');
        pos = end + 1;
        char key[64] = {};
        char unit[16] = {};
        const char* cursor = buffer.c_str();
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        size_t keyLen = 0;
        while (*cursor && *cursor != ' ' && *cursor != '\t' && *cursor != '\n' && *cursor != '\r' && keyLen + 1 < sizeof(key)) {
            key[keyLen++] = *cursor++;
        }
        key[keyLen] = '\0';
        if (keyLen == 0) continue;
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        const char* numStart = cursor;
        while (*cursor >= '0' && *cursor <= '9') ++cursor;
        if (cursor == numStart) continue;
        uint64_t value = 0;
        if (!nevaarize::parseUnsignedDecimal(std::string_view(numStart, static_cast<size_t>(cursor - numStart)), value)) continue;
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        size_t unitLen = 0;
        while (*cursor && *cursor != ' ' && *cursor != '\t' && *cursor != '\n' && *cursor != '\r' && unitLen + 1 < sizeof(unit)) {
            unit[unitLen++] = *cursor++;
        }
        unit[unitLen] = '\0';
        if (unitLen == 0) continue;
        if (std::strcmp(key, "MemTotal:") == 0) totalKb = value;
        else if (std::strcmp(key, "MemAvailable:") == 0) availableKb = value;
        else if (std::strcmp(key, "MemFree:") == 0) freeKb = value;
    }
    if (totalKb == 0) return false;
    if (availableKb == 0) availableKb = freeKb;
    const unsigned long long maxBytes =
        static_cast<unsigned long long>(static_cast<size_t>(-1));
    if (totalKb > maxBytes / 1024ULL) totalKb = maxBytes / 1024ULL;
    if (availableKb > maxBytes / 1024ULL) availableKb = maxBytes / 1024ULL;
    if (availableKb > totalKb) availableKb = totalKb;
    totalBytes = static_cast<size_t>(totalKb * 1024ULL);
    availableBytes = static_cast<size_t>(availableKb * 1024ULL);
    return true;
}

void readPressureMetric(const std::string& root, const char* path, double& avg10, bool& found) {
    std::string line;
    if (!readFirstLine(pathFor(root, path), line)) return;
    size_t position = line.find("avg10=");
    if (position == std::string::npos) return;
    const char* start = line.c_str() + position + 6;
    double value = 0.0;
    const char* end = nullptr;
    if (!nevaarize::parseDoublePrefix(start, value, end) || value < 0.0) return;
    avg10 = value;
    found = true;
}

void readCgroupMemoryV2(const std::string& root, ResourceProbeSnapshot& snapshot,
                        bool& foundLimit) {
    std::string relative;
    readSelfCgroupPath(root, true, nullptr, relative);
    std::vector<std::string> dirs = cgroupDirectories(root, "/sys/fs/cgroup", relative);
    size_t limit = 0;
    for (const std::string& dir : dirs) {
        std::string line;
        if (!readFirstLine(dir + "/memory.max", line)) continue;
        if (line == "max") continue;
        unsigned long long parsed = 0;
        if (!parseUnsignedToken(line, kMaxFiniteCgroupBytes, parsed) || parsed == 0) continue;
        if (limit == 0 || static_cast<size_t>(parsed) < limit) {
            limit = static_cast<size_t>(parsed);
        }
    }
    if (limit == 0) return;
    foundLimit = true;
    snapshot.hasCgroupMemory = true;
    snapshot.memorySource = ResourceSource::CgroupV2;
    snapshot.memoryLimitBytes = limit;
    size_t current = 0;
    std::string currentLine;
    if (readFirstLine(dirs[0] + "/memory.current", currentLine)) {
        unsigned long long parsed = 0;
        if (parseUnsignedToken(currentLine, kMaxFiniteCgroupBytes, parsed)) {
            current = static_cast<size_t>(parsed);
        }
    }
    unsigned long long inactive = 0;
    readKeyValueFile(dirs[0] + "/memory.stat", "inactive_file ", inactive);
    size_t reclaimable = inactive > current ? current : static_cast<size_t>(inactive);
    size_t used = current > reclaimable ? current - reclaimable : 0;
    snapshot.memoryUsedBytes = used;
    snapshot.memoryAvailableBytes = limit > used ? limit - used : 0;
}

void readCgroupMemoryV1(const std::string& root, ResourceProbeSnapshot& snapshot,
                        bool& foundLimit) {
    std::string relative;
    readSelfCgroupPath(root, false, "memory", relative);
    std::vector<std::string> dirs = cgroupDirectories(root, "/sys/fs/cgroup/memory", relative);
    size_t limit = 0;
    for (const std::string& dir : dirs) {
        std::string line;
        if (!readFirstLine(dir + "/memory.limit_in_bytes", line)) continue;
        unsigned long long parsed = 0;
        if (!parseUnsignedToken(line, kMaxFiniteCgroupBytes, parsed) || parsed == 0) continue;
        if (limit == 0 || static_cast<size_t>(parsed) < limit) {
            limit = static_cast<size_t>(parsed);
        }
    }
    if (limit == 0) return;
    foundLimit = true;
    snapshot.hasCgroupMemory = true;
    snapshot.memorySource = ResourceSource::CgroupV1;
    snapshot.memoryLimitBytes = limit;
    std::string usageLine;
    size_t current = 0;
    if (readFirstLine(dirs[0] + "/memory.usage_in_bytes", usageLine)) {
        unsigned long long parsed = 0;
        if (parseUnsignedToken(usageLine, kMaxFiniteCgroupBytes, parsed)) {
            current = static_cast<size_t>(parsed);
        }
    }
    unsigned long long inactive = 0;
    readKeyValueFile(dirs[0] + "/memory.stat", "total_inactive_file ", inactive);
    size_t reclaimable = inactive > current ? current : static_cast<size_t>(inactive);
    size_t used = current > reclaimable ? current - reclaimable : 0;
    snapshot.memoryUsedBytes = used;
    snapshot.memoryAvailableBytes = limit > used ? limit - used : 0;
}

bool readCgroupCpuV2(const std::string& root, double& quotaCpus) {
    std::string relative;
    readSelfCgroupPath(root, true, nullptr, relative);
    std::vector<std::string> dirs = cgroupDirectories(root, "/sys/fs/cgroup", relative);
    bool found = false;
    double best = 0.0;
    for (const std::string& dir : dirs) {
        std::string line;
        if (!readFirstLine(dir + "/cpu.max", line)) continue;
        const char* cursor = line.c_str();
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        const char* quotaStart = cursor;
        while (*cursor && *cursor != ' ' && *cursor != '\t' && *cursor != '\n' && *cursor != '\r') ++cursor;
        std::string quotaText(quotaStart, static_cast<size_t>(cursor - quotaStart));
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        const char* periodStart = cursor;
        while (*cursor >= '0' && *cursor <= '9') ++cursor;
        if (quotaText.empty() || cursor == periodStart) continue;
        uint64_t parsedPeriod = 0;
        if (!nevaarize::parseUnsignedDecimal(std::string_view(periodStart, static_cast<size_t>(cursor - periodStart)), parsedPeriod) || parsedPeriod == 0) continue;
        uint64_t period = parsedPeriod;
        if (quotaText == "max") continue;
        uint64_t quota = 0;
        if (!nevaarize::parseUnsignedDecimal(quotaText, quota) || quota > (1ULL << 55) || quota == 0) continue;
        double ratio = static_cast<double>(quota) / static_cast<double>(period);
        if (!found || ratio < best) {
            best = ratio;
            found = true;
        }
    }
    if (found) quotaCpus = best;
    return found;
}

bool readCgroupCpuV1(const std::string& root, double& quotaCpus) {
    std::string relative;
    readSelfCgroupPath(root, false, "cpu", relative);
    const char* bases[] = {"/sys/fs/cgroup/cpu,cpuacct", "/sys/fs/cgroup/cpu"};
    bool found = false;
    double best = 0.0;
    for (const char* base : bases) {
        std::vector<std::string> dirs = cgroupDirectories(root, base, relative);
        for (const std::string& dir : dirs) {
            std::string quotaLine;
            if (!readFirstLine(dir + "/cpu.cfs_quota_us", quotaLine)) continue;
            int64_t quota = 0;
            if (!nevaarize::parseSignedDecimal(quotaLine, quota) || quota <= 0) continue;
            std::string periodLine;
            if (!readFirstLine(dir + "/cpu.cfs_period_us", periodLine)) continue;
            int64_t period = 0;
            if (!nevaarize::parseSignedDecimal(periodLine, period) || period <= 0) continue;
            double ratio = static_cast<double>(quota) / static_cast<double>(period);
            if (!found || ratio < best) {
                best = ratio;
                found = true;
            }
        }
    }
    if (found) quotaCpus = best;
    return found;
}

size_t readCpuAffinity(const std::string& root) {
    if (!root.empty()) {
        std::string status;
        if (nevaarize::stdio_io::readFile(pathFor(root, "/proc/self/status"), status)) {
            size_t pos = 0;
            while (pos < status.size()) {
                size_t end = status.find('\n', pos);
                if (end == std::string::npos) end = status.size();
                std::string line(status.data() + pos, end - pos);
                pos = end + 1;
                const char prefix[] = "Cpus_allowed_list:";
                if (line.compare(0, sizeof(prefix) - 1, prefix) != 0) continue;
                size_t cursor = sizeof(prefix) - 1;
                while (cursor < line.size() && (line[cursor] == ' ' || line[cursor] == '\t')) ++cursor;
                size_t count = 0;
                while (cursor < line.size()) {
                    size_t comma = line.find(',', cursor);
                    std::string token = line.substr(
                        cursor, comma == std::string::npos ? std::string::npos : comma - cursor);
                    size_t dash = token.find('-');
                    uint64_t start = 0;
                    uint64_t finish = 0;
                    if (dash == std::string::npos) {
                        if (!nevaarize::parseUnsignedDecimal(token, start)) break;
                        finish = start;
                    } else {
                        if (!nevaarize::parseUnsignedDecimal(token.substr(0, dash), start) ||
                            !nevaarize::parseUnsignedDecimal(token.substr(dash + 1), finish) ||
                            finish < start) break;
                    }
                    uint64_t span = finish - start + 1;
                    if (count > static_cast<size_t>(-1) - span) return static_cast<size_t>(-1);
                    count += static_cast<size_t>(span);
                    if (comma == std::string::npos) break;
                    cursor = comma + 1;
                }
                if (count > 0) return count;
                break;
            }
        }
    }
#if defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        int count = CPU_COUNT(&set);
        if (count > 0) return static_cast<size_t>(count);
    }
#endif
    unsigned int hardware = std::thread::hardware_concurrency();
    return hardware == 0 ? 1 : static_cast<size_t>(hardware);
}

} // namespace

ResourceProbeSnapshot probeResourceEnvironment() {
    ResourceProbeSnapshot snapshot;
    const std::string root = probeRoot();

    bool foundCgroupMemory = false;
    readCgroupMemoryV2(root, snapshot, foundCgroupMemory);
    if (!foundCgroupMemory) {
        readCgroupMemoryV1(root, snapshot, foundCgroupMemory);
    }
    if (!foundCgroupMemory) {
        size_t total = 0;
        size_t available = 0;
        if (readHostMemory(root, total, available)) {
            snapshot.hasHostMemory = true;
            snapshot.memorySource = ResourceSource::Host;
            snapshot.hostMemTotalBytes = total;
            snapshot.hostMemAvailableBytes = available;
            snapshot.memoryLimitBytes = total;
            snapshot.memoryUsedBytes = total > available ? total - available : 0;
            snapshot.memoryAvailableBytes = available;
        }
    }
    snapshot.ownRssBytes = readOwnRssBytes(root);

    double quotaCpus = 0.0;
    if (readCgroupCpuV2(root, quotaCpus)) {
        snapshot.hasCgroupCpu = true;
        snapshot.cpuSource = ResourceSource::CgroupV2;
        snapshot.cpuQuotaCpus = quotaCpus;
    } else if (readCgroupCpuV1(root, quotaCpus)) {
        snapshot.hasCgroupCpu = true;
        snapshot.cpuSource = ResourceSource::CgroupV1;
        snapshot.cpuQuotaCpus = quotaCpus;
    }
    snapshot.cpuAffinityCpus = readCpuAffinity(root);
    double effective = static_cast<double>(snapshot.cpuAffinityCpus);
    if (snapshot.cpuQuotaCpus > 0.0 && snapshot.cpuQuotaCpus < effective) {
        effective = snapshot.cpuQuotaCpus;
    }
    if (effective < 1.0) effective = 1.0;
    snapshot.effectiveCpus = effective;

    bool memoryPressureFound = false;
    bool cpuPressureFound = false;
    readPressureMetric(root, "/proc/pressure/memory", snapshot.memoryPressure10,
                       memoryPressureFound);
    readPressureMetric(root, "/proc/pressure/cpu", snapshot.cpuPressure10,
                       cpuPressureFound);
    snapshot.hasPressure = memoryPressureFound || cpuPressureFound;
    snapshot.valid = snapshot.memoryAvailableBytes > 0 ||
                     snapshot.memoryLimitBytes > 0 ||
                     snapshot.hasCgroupCpu;
    return snapshot;
}

} // namespace nevaarize
