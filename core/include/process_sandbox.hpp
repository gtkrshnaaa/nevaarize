/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * ProcessSandbox.hpp - Shared child-process hardening and environment scrubbing.
 */

#ifndef NEVAARIZE_PROCESS_SANDBOX_HPP
#define NEVAARIZE_PROCESS_SANDBOX_HPP

#include <string>
#include "numeric_text.hpp"
#include <unordered_set>
#include <utility>
#include <vector>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

extern char** environ;

namespace nevaarize::process_sandbox {

inline bool isSafeInheritedEnvName(const std::string& name) {
    return name == "PATH" ||
           name == "LANG" ||
           name == "LC_ALL" ||
           name == "LC_CTYPE" ||
           name == "TZ";
}

inline void buildScrubbedEnvironment(
    const std::vector<std::pair<std::string, std::string>>& overrides,
    const std::string& capabilityMask,
    std::vector<std::string>& storage,
    std::vector<char*>& envp) {
    storage.clear();
    envp.clear();
    std::unordered_set<std::string> overridden;
    for (const auto& entry : overrides) {
        if (entry.first == "NEVAARIZE_CAPABILITY_MASK") continue;
        overridden.insert(entry.first);
    }
    if (environ) {
        for (char** item = environ; *item; ++item) {
            std::string raw(*item);
            size_t eq = raw.find('=');
            if (eq == std::string::npos) continue;
            std::string name = raw.substr(0, eq);
            if (!isSafeInheritedEnvName(name)) continue;
            if (overridden.count(name)) continue;
            storage.push_back(std::move(raw));
        }
    }
    for (const auto& entry : overrides) {
        if (entry.first == "NEVAARIZE_CAPABILITY_MASK") continue;
        storage.push_back(entry.first + "=" + entry.second);
    }
    storage.push_back("NEVAARIZE_CAPABILITY_MASK=" + capabilityMask);
    envp.reserve(storage.size() + 1);
    for (std::string& entry : storage) envp.push_back(entry.data());
    envp.push_back(nullptr);
}

inline void closeExtraFileDescriptors() {
#if defined(__linux__) && defined(SYS_close_range)
    if (::syscall(SYS_close_range, 3, ~0U, 0) == 0) return;
#endif
    long maxFd = 4096;
    rlimit nofile{};
    if (::getrlimit(RLIMIT_NOFILE, &nofile) == 0 && nofile.rlim_cur != RLIM_INFINITY) {
        maxFd = nofile.rlim_cur > 4096 ? 4096 : static_cast<long>(nofile.rlim_cur);
    }
    for (int fd = 3; fd < maxFd; ++fd) ::close(fd);
}

inline void applyChildHardening(uint64_t cpuSeconds,
                                size_t memoryBytes,
                                size_t noFileLimit,
                                size_t fileSizeBytes,
                                size_t maxProcesses) {
#if defined(__linux__) && defined(SYS_prctl)
    ::syscall(SYS_prctl, 4, 0, 0, 0, 0);
    ::syscall(SYS_prctl, 38, 1, 0, 0, 0);
#endif
    ::umask(077);
    rlimit coreLimit{};
    coreLimit.rlim_cur = 0;
    coreLimit.rlim_max = 0;
    ::setrlimit(RLIMIT_CORE, &coreLimit);
    if (noFileLimit > 0) {
        rlimit limit{};
        limit.rlim_cur = static_cast<rlim_t>(noFileLimit);
        limit.rlim_max = static_cast<rlim_t>(noFileLimit);
        ::setrlimit(RLIMIT_NOFILE, &limit);
    }
    if (fileSizeBytes > 0) {
        rlimit limit{};
        limit.rlim_cur = static_cast<rlim_t>(fileSizeBytes);
        limit.rlim_max = static_cast<rlim_t>(fileSizeBytes);
        ::setrlimit(RLIMIT_FSIZE, &limit);
    }
    if (cpuSeconds > 0) {
        rlimit limit{};
        limit.rlim_cur = static_cast<rlim_t>(cpuSeconds);
        limit.rlim_max = static_cast<rlim_t>(cpuSeconds);
        ::setrlimit(RLIMIT_CPU, &limit);
    }
    if (memoryBytes > 0) {
        rlimit limit{};
        limit.rlim_cur = static_cast<rlim_t>(memoryBytes);
        limit.rlim_max = static_cast<rlim_t>(memoryBytes);
        ::setrlimit(RLIMIT_AS, &limit);
    }
    if (maxProcesses > 0) {
        rlimit limit{};
        limit.rlim_cur = static_cast<rlim_t>(maxProcesses);
        limit.rlim_max = static_cast<rlim_t>(maxProcesses);
        ::setrlimit(RLIMIT_NPROC, &limit);
    }
}

inline std::string capabilityMaskString(uint32_t mask) {
    return nevaarize::formatDecimal(mask & 0xFu);
}

inline std::string resolveExecutablePath(const std::string& program,
                                         const std::string& cwd,
                                         const std::string& pathValue) {
    if (program.empty()) return program;
    if (program.find('/') != std::string::npos) return program;
    auto probePath = [&](const std::string& candidate) -> std::string {
        if (candidate.empty() || candidate[0] == '/') return candidate;
        if (cwd.empty()) return candidate;
        if (cwd.back() == '/') return cwd + candidate;
        return cwd + "/" + candidate;
    };
    size_t cursor = 0;
    while (cursor <= pathValue.size()) {
        size_t colon = pathValue.find(':', cursor);
        std::string dir = colon == std::string::npos
            ? pathValue.substr(cursor)
            : pathValue.substr(cursor, colon - cursor);
        if (dir.empty()) dir = ".";
        std::string candidate;
        if (dir == ".") candidate = program;
        else if (dir.back() == '/') candidate = dir + program;
        else candidate = dir + "/" + program;
        if (::access(probePath(candidate).c_str(), X_OK) == 0) return candidate;
        if (colon == std::string::npos) break;
        cursor = colon + 1;
    }
    return program;
}

} // namespace nevaarize::process_sandbox

#endif // NEVAARIZE_PROCESS_SANDBOX_HPP
