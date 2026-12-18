/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * JobStore.hpp - Durable supervised job store for the harness product API.
 */

#ifndef NEVAARIZE_STDLIB_JOB_STORE_HPP
#define NEVAARIZE_STDLIB_JOB_STORE_HPP

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

class JobStore {
public:
    static JobStore& instance();

    int64_t init(const std::string& directory);
    std::string submit(const std::string& script,
                       const std::string& idempotencyKey,
                       int64_t timeoutMs);
    std::string get(const std::string& jobId) const;
    std::string list(int64_t limit, int64_t offset) const;
    std::string cancel(const std::string& jobId, int64_t graceMs);
    std::string health() const;

    struct JobRecord {
        std::string id;
        std::string state = "queued";
        std::string idempotencyKey;
        std::string stdoutText;
        std::string stderrText;
        std::string error;
        int64_t createdAt = 0;
        int64_t startedAt = 0;
        int64_t finishedAt = 0;
        int64_t exitCode = -1;
        int64_t timeoutMs = 30000;
        int64_t maxOutputBytes = 1048576;
        int64_t cancelGraceMs = 1000;
        bool timedOut = false;
        bool cancelled = false;
        bool cancelRequested = false;
    };

private:
    JobStore() = default;
    JobStore(const JobStore&) = delete;
    JobStore& operator=(const JobStore&) = delete;

    void dispatchLocked();
    void runJob(const std::string& jobId);
    bool jobIdValid(const std::string& jobId) const;
    std::string jobDir(const std::string& jobId) const;
    std::string jobFile(const std::string& jobId) const;
    std::string scriptFile(const std::string& jobId) const;
    bool writeDurable(const std::string& path, const std::string& content) const;
    bool persistLocked(const JobRecord& job) const;
    bool loadRecordLocked(const std::string& path, JobRecord& out) const;
    std::string jobJsonLocked(const JobRecord& job, bool includeOutput) const;
    std::string okJobJsonLocked(const JobRecord& job, bool includeOutput,
                                bool duplicate) const;
    static std::string errorJson(const std::string& error);
    static int64_t nowMs();

    mutable std::mutex mutex;
    std::string storeDir;
    std::string jobsDir;
    bool initialized = false;
    std::unordered_map<std::string, JobRecord> jobs;
    std::unordered_map<std::string, std::string> idempotencyIndex;
    std::deque<std::string> pendingQueue;
    size_t runningCount = 0;
    size_t maxConcurrent = 4;
    size_t maxQueue = 64;
    int64_t defaultTimeoutMs = 30000;
    int64_t maxTimeoutMs = 300000;
    int64_t maxOutputBytes = 1048576;
    int64_t cancelGraceMs = 1000;
    size_t maxScriptBytes = 262144;
    uint32_t childCapabilityMask = 0;
    uint64_t nextSequence = 1;
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_JOB_STORE_HPP
