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
#include <cstdlib>
#include <fstream>
#include <limits>
#include <string>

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
            std::ifstream in(path);
            if (!in) continue;
            std::string token;
            in >> token;
            if (token.empty() || token == "max") continue;
            char* end = nullptr;
            unsigned long long value = std::strtoull(token.c_str(), &end, 10);
            if (end == token.c_str() || *end != '\0' || value == 0) continue;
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

inline size_t httpMaxConnectionsLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_MAX_CONNECTIONS", 1024);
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
    return parseSizeEnv("NEVAARIZE_WORKER_MEMORY_BYTES", 0);
}

inline size_t clampResourceRequest(int64_t requested, size_t limit) {
    if (requested <= 0) return 0;
    size_t value = static_cast<size_t>(requested);
    if (limit != 0 && value > limit) return limit;
    return value;
}

} // namespace nevaarize

#endif // NEVAARIZE_RUNTIME_POLICY_HPP
