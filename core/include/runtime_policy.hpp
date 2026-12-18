/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * RuntimePolicy.hpp - Configurable resource budgets for the Nevaarize runtime.
 *
 * Every artificial limit in the runtime is expressed here and can be tuned via
 * environment variables or derived from the active container cgroup budget.
 */

#ifndef NEVAARIZE_RUNTIME_POLICY_HPP
#define NEVAARIZE_RUNTIME_POLICY_HPP

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <limits>
#include <string>
#if defined(__linux__)
#include <sched.h>
#endif

namespace nevaarize {

inline bool parseBooleanishEnv(const char* name) {
    const char* raw = std::getenv(name);
    return raw && raw[0] != '\0' && raw[0] != '0';
}

inline size_t parseSizeEnv(const char* name, size_t fallback) {
    const char* raw = std::getenv(name);
    if (!raw || !*raw) return fallback;
    char* end = nullptr;
    unsigned long long parsed = std::strtoull(raw, &end, 10);
    if (end == raw || *end != '\0') return fallback;
    if (parsed > static_cast<unsigned long long>(std::numeric_limits<size_t>::max())) {
        return std::numeric_limits<size_t>::max();
    }
    return static_cast<size_t>(parsed);
}

inline int64_t parseI64Env(const char* name, int64_t fallback) {
    const char* raw = std::getenv(name);
    if (!raw || !*raw) return fallback;
    char* end = nullptr;
    long long parsed = std::strtoll(raw, &end, 10);
    if (end == raw || *end != '\0') return fallback;
    return static_cast<int64_t>(parsed);
}

inline size_t cgroupMemoryLimitBytes() {
    static const size_t cached = []() -> size_t {
        const char* candidates[] = {
            "/sys/fs/cgroup/memory.max",
            "/sys/fs/cgroup/memory/memory.limit_in_bytes"
        };
        for (const char* path : candidates) {
            std::FILE* file = std::fopen(path, "r");
            if (!file) continue;
            char line[64] = {};
            char* read = std::fgets(line, static_cast<int>(sizeof(line)), file);
            std::fclose(file);
            if (!read) continue;
            char* begin = line;
            while (*begin == ' ' || *begin == '\t') ++begin;
            char* end = nullptr;
            unsigned long long value = std::strtoull(begin, &end, 10);
            if (end == begin) continue;
            while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r') ++end;
            if (*end != '\0' || value == 0) continue;
            if (value > (1ull << 55)) continue;
            return static_cast<size_t>(value);
        }
        return 0;
    }();
    return cached;
}

inline size_t memoryBudgetBytes() {
    return parseSizeEnv("NEVAARIZE_MAX_MEMORY_BYTES", cgroupMemoryLimitBytes());
}

inline size_t parseDepthLimit() {
    return parseSizeEnv("NEVAARIZE_MAX_PARSE_DEPTH", 16384);
}

inline size_t maxJsonBytesLimit() {
    return parseSizeEnv("NEVAARIZE_JSON_MAX_BYTES", 0);
}

inline size_t maxJsonDepthLimit() {
    return parseSizeEnv("NEVAARIZE_JSON_MAX_DEPTH", 512);
}

inline size_t maxHandleLimit() {
    return parseSizeEnv("NEVAARIZE_MAX_HANDLES", 0);
}

inline size_t maxAsyncQueueLimit() {
    return parseSizeEnv("NEVAARIZE_MAX_ASYNC_QUEUE", 0);
}

inline size_t bufferMaxBytesLimit() {
    return parseSizeEnv("NEVAARIZE_BUFFER_MAX_BYTES", 0);
}

inline size_t bufferMaxTotalBytesLimit() {
    return parseSizeEnv("NEVAARIZE_BUFFER_MAX_TOTAL_BYTES", 0);
}

inline size_t harnessMaxLineBytesLimit() {
    return parseSizeEnv("NEVAARIZE_HARNESS_MAX_LINE_BYTES", 0);
}

inline size_t harnessMaxJobsLimit() {
    return parseSizeEnv("NEVAARIZE_HARNESS_MAX_JOBS", 0);
}

inline size_t httpMaxHeaderBytesLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_MAX_HEADER_BYTES", 64 * 1024);
}

inline size_t httpMaxBodyBytesLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_MAX_BODY_BYTES", 16 * 1024 * 1024);
}

inline size_t httpMaxResponseBytesLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_MAX_RESPONSE_BYTES", 16 * 1024 * 1024);
}

inline int64_t httpReadTimeoutMs() {
    return parseI64Env("NEVAARIZE_HTTP_READ_TIMEOUT_MS", 5000);
}

inline int64_t httpWriteTimeoutMs() {
    return parseI64Env("NEVAARIZE_HTTP_WRITE_TIMEOUT_MS", 5000);
}

inline int64_t httpClientTimeoutMs() {
    return parseI64Env("NEVAARIZE_HTTP_TIMEOUT_MS", 5000);
}

inline bool httpClientKeepAliveEnabled() {
    const char* raw = std::getenv("NEVAARIZE_HTTP_CLIENT_KEEPALIVE");
    if (!raw || !*raw) return true;
    return raw[0] != '0';
}

inline size_t httpClientMaxIdleConnections() {
    size_t value = parseSizeEnv("NEVAARIZE_HTTP_CLIENT_MAX_IDLE", 4);
    return value > 64 ? 64 : value;
}

inline int64_t httpClientIdleTimeoutMs() {
    int64_t value = parseI64Env("NEVAARIZE_HTTP_CLIENT_IDLE_TIMEOUT_MS", 30000);
    if (value < 0) return 30000;
    return value > 300000 ? 300000 : value;
}

inline size_t httpClientMaxRequestsPerConnection() {
    return parseSizeEnv("NEVAARIZE_HTTP_CLIENT_MAX_REQUESTS", 1000);
}

inline size_t httpMaxConnectionsLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_MAX_CONNECTIONS", 1024);
}

inline size_t availableCpuCount() {
#if defined(__linux__)
    auto readLine = [](const char* path, char* buffer, size_t capacity) -> bool {
        std::FILE* file = std::fopen(path, "r");
        if (!file) return false;
        bool ok = std::fgets(buffer, static_cast<int>(capacity), file) != nullptr;
        std::fclose(file);
        return ok;
    };
    auto parseQuota = [&](const char* path, bool cgroupV2) -> size_t {
        char line[128] = {};
        if (!readLine(path, line, sizeof(line))) return 0;
        if (cgroupV2) {
            char* cursor = line;
            while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') ++cursor;
            char* tokenStart = cursor;
            while (*cursor && *cursor != ' ' && *cursor != '\t' && *cursor != '\n' && *cursor != '\r') ++cursor;
            if (cursor == tokenStart) return 0;
            char saved = *cursor;
            *cursor = '\0';
            bool isMax = std::strcmp(tokenStart, "max") == 0;
            char* quotaEnd = nullptr;
            unsigned long long quota = isMax ? 0 : std::strtoull(tokenStart, &quotaEnd, 10);
            bool quotaOk = !isMax && quotaEnd != tokenStart && *quotaEnd == '\0' && quota != 0;
            *cursor = saved;
            if (!quotaOk) return 0;
            while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') ++cursor;
            if (!*cursor) return 0;
            char* periodEnd = nullptr;
            unsigned long long period = std::strtoull(cursor, &periodEnd, 10);
            if (periodEnd == cursor || period == 0) return 0;
            while (*periodEnd == ' ' || *periodEnd == '\t' || *periodEnd == '\n' || *periodEnd == '\r') ++periodEnd;
            if (*periodEnd != '\0') return 0;
            size_t wholeCpus = static_cast<size_t>(quota / period);
            return wholeCpus == 0 ? 1 : wholeCpus;
        }
        char* end = nullptr;
        long long quota = std::strtoll(line, &end, 10);
        if (end == line || quota <= 0) return 0;
        char periodLine[64] = {};
        if (!readLine("/sys/fs/cgroup/cpu/cpu.cfs_period_us", periodLine, sizeof(periodLine))) return 0;
        long long period = std::strtoll(periodLine, &end, 10);
        if (end == periodLine || period <= 0) return 0;
        size_t wholeCpus = static_cast<size_t>(quota / period);
        return wholeCpus == 0 ? 1 : wholeCpus;
    };
    size_t quotaCpus = parseQuota("/sys/fs/cgroup/cpu.max", true);
    if (quotaCpus == 0) quotaCpus = parseQuota("/sys/fs/cgroup/cpu/cpu.cfs_quota_us", false);
    if (quotaCpus > 0) return quotaCpus;
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        int count = CPU_COUNT(&set);
        if (count > 0) return static_cast<size_t>(count);
    }
#endif
    unsigned int hardware = std::thread::hardware_concurrency();
    return hardware == 0 ? 4 : static_cast<size_t>(hardware);
}

inline size_t httpWorkerCountLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_WORKERS", 0);
}

inline size_t httpKeepAliveMaxRequestsLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_KEEPALIVE_MAX_REQUESTS", 1000);
}

inline std::string httpBindAddress() {
    const char* raw = std::getenv("NEVAARIZE_HTTP_BIND_ADDR");
    return (raw && *raw) ? std::string(raw) : std::string("0.0.0.0");
}

inline size_t workerMemoryLimitBytes() {
    return parseSizeEnv("NEVAARIZE_WORKER_MEMORY_BYTES", 512ull * 1024 * 1024);
}

inline size_t workerNoFileLimit() {
    return parseSizeEnv("NEVAARIZE_WORKER_NOFILE", 256);
}

inline size_t workerFileSizeLimit() {
    return parseSizeEnv("NEVAARIZE_WORKER_FSIZE_BYTES", 64ull * 1024 * 1024);
}

inline size_t workerProcessLimit() {
    return parseSizeEnv("NEVAARIZE_WORKER_MAX_PROCESSES", 256);
}

inline size_t orchestratorMaxJobsLimit() {
    return parseSizeEnv("NEVAARIZE_ORCHESTRATOR_MAX_JOBS", 64);
}

inline int64_t orchestratorMaxOutputBytesLimit() {
    int64_t value = parseI64Env("NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES", 1024 * 1024);
    return value <= 0 ? 1024 * 1024 : value;
}

inline int64_t orchestratorDefaultTimeoutMs() {
    int64_t value = parseI64Env("NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS", 0);
    return value < 0 ? 0 : value;
}

inline int64_t orchestratorShutdownGraceMs() {
    int64_t value = parseI64Env("NEVAARIZE_ORCHESTRATOR_SHUTDOWN_GRACE_MS", 1000);
    return value < 0 ? 1000 : value;
}

inline size_t clampResourceRequest(int64_t requested, size_t limit) {
    if (requested <= 0) return 0;
    size_t value = static_cast<size_t>(requested);
    if (limit != 0 && value > limit) return limit;
    return value;
}

} // namespace nevaarize

#endif // NEVAARIZE_RUNTIME_POLICY_HPP
