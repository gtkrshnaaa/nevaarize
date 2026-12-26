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
#include "numeric_text.hpp"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <thread>
#include <limits>
#include <string>
#include "resource_env.hpp"
#include "resource_budget.hpp"
#if defined(__linux__)
#include <sched.h>
#endif

namespace nevaarize {

void jit_gc_prefault_working_pages();
void jit_gc_request_reclaim_if_needed();

inline size_t cgroupMemoryLimitBytes() {
    static const size_t cached = []() -> size_t {
        const char* candidates[] = {
            "/sys/fs/cgroup/memory.max",
            "/sys/fs/cgroup/memory/memory.limit_in_bytes"
        };
        for (const char* path : candidates) {
            int fd = ::open(path, O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            char line[64] = {};
            ssize_t got = ::read(fd, line, sizeof(line) - 1);
            ::close(fd);
            if (got <= 0) continue;
            line[got] = '\0';
            const char* begin = line;
            while (*begin == ' ' || *begin == '\t') ++begin;
            const char* end = begin;
            while (*end >= '0' && *end <= '9') ++end;
            if (end == begin) continue;
            uint64_t value = 0;
            if (!nevaarize::parseUnsignedDecimal(std::string_view(begin, static_cast<size_t>(end - begin)), value)) continue;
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
    return ResourceBudget::instance().gcHeapBytes();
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
    return ResourceBudget::instance().maxHandleLimit();
}

inline size_t maxAsyncQueueLimit() {
    return ResourceBudget::instance().asyncQueueLimit();
}

inline size_t maxAsyncQueueLimitCached() {
    return ResourceBudget::instance().asyncQueueLimitCached();
}

inline size_t bufferMaxBytesLimit() {
    return ResourceBudget::instance().bufferMaxBytes();
}

inline size_t bufferMaxTotalBytesLimit() {
    return ResourceBudget::instance().bufferMaxTotalBytes();
}

inline size_t harnessMaxLineBytesLimit() {
    return ResourceBudget::instance().harnessMaxLineBytes();
}

inline size_t harnessMaxJobsLimit() {
    return ResourceBudget::instance().harnessMaxJobs();
}

inline size_t httpMaxHeaderBytesLimit() {
    return parseSizeEnv("NEVAARIZE_HTTP_MAX_HEADER_BYTES", 64 * 1024);
}

inline size_t httpMaxBodyBytesLimit() {
    return ResourceBudget::instance().httpMaxBodyBytes();
}

inline size_t httpActiveBodyBudgetBytes() {
    return ResourceBudget::instance().httpActiveBodyBytes();
}

inline size_t httpMaxResponseBytesLimit() {
    return ResourceBudget::instance().httpMaxResponseBytes();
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
    return ResourceBudget::instance().httpMaxConnections();
}

inline size_t availableCpuCount() {
    return ResourceBudget::instance().cpuCount();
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
    return ResourceBudget::instance().workerMemoryBytes();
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
    return ResourceBudget::instance().orchestratorMaxJobs();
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
