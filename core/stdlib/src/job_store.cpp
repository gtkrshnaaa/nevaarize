#include "job_store.hpp"
#include "crypto.hpp"
#include "numeric_text.hpp"
#include "harness.hpp"
#include "orchestrator.hpp"
#include "path_util.hpp"
#include "runtime_policy.hpp"

#include <algorithm>
#include <thread>
#include <utility>
#include <vector>

namespace nevaarize { void releaseThreadGC(); }

namespace nevaarize {
namespace stdlib {

namespace {

struct StoreTraceScope {
    std::string span;
    explicit StoreTraceScope(const char* name)
        : span(HarnessRuntime::instance().traceStart(name)) {}
    ~StoreTraceScope() {
        if (!span.empty()) HarnessRuntime::instance().traceEnd(span, "ok");
    }
};

size_t clampSize(size_t value, size_t low, size_t high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

int64_t clampI64(int64_t value, int64_t low, int64_t high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

uint32_t effectiveChildMask() {
    return static_cast<uint32_t>(
        nevaarize::parseSizeEnv("NEVAARIZE_JOB_API_CHILD_CAPABILITY_MASK", 0) & 0xFu);
}

} // namespace

JobStore& JobStore::instance() {
    static JobStore* store = new JobStore();
    return *store;
}

int64_t JobStore::init(const std::string& directory) {
    if (directory.empty() || directory.size() > 4096) return -1;
    auto& harness = HarnessRuntime::instance();
    if (!harness.hasCapability(CAP_FS_READ) || !harness.hasCapability(CAP_FS_WRITE)) {
        return -1;
    }
    std::string resolved = nevaarize::path_util::isAbsolute(directory)
        ? directory
        : nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), directory);
    std::lock_guard<std::mutex> lock(mutex);
    if (initialized) return storeDir == resolved ? 1 : -1;

    maxTimeoutMs = clampI64(
        nevaarize::parseI64Env("NEVAARIZE_JOB_API_MAX_TIMEOUT_MS", 300000),
        1000, 24LL * 60 * 60 * 1000);
    defaultTimeoutMs = clampI64(
        nevaarize::parseI64Env("NEVAARIZE_JOB_API_DEFAULT_TIMEOUT_MS", 30000),
        1, maxTimeoutMs);
    nevaarize::SizeEnvValue maxConcurrentEnv =
        nevaarize::inspectSizeEnv("NEVAARIZE_JOB_API_MAX_CONCURRENT");
    nevaarize::SizeEnvValue maxQueueEnv =
        nevaarize::inspectSizeEnv("NEVAARIZE_JOB_API_MAX_QUEUE");
    auto& budget = nevaarize::ResourceBudget::instance();
    size_t concurrentFallback = budget.cpuCount();
    if (concurrentFallback == 0) concurrentFallback = 1;
    maxConcurrent = clampSize(
        maxConcurrentEnv.present && maxConcurrentEnv.valid
            ? maxConcurrentEnv.value : concurrentFallback, 1, 64);
    size_t queueFallback = budget.asyncQueueLimit();
    queueFallback = queueFallback == 0 ? 64 : queueFallback / 4;
    maxQueue = clampSize(
        maxQueueEnv.present && maxQueueEnv.valid
            ? maxQueueEnv.value : queueFallback, 0, 4096);
    maxOutputBytes = clampI64(
        nevaarize::parseI64Env("NEVAARIZE_JOB_API_MAX_OUTPUT_BYTES", 1048576),
        1, 16LL * 1024 * 1024);
    cancelGraceMs = clampI64(
        nevaarize::parseI64Env("NEVAARIZE_JOB_API_CANCEL_GRACE_MS", 1000),
        0, 600000);
    maxScriptBytes = clampSize(
        nevaarize::parseSizeEnv("NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES", 262144),
        1, 4 * 1024 * 1024);
    childCapabilityMask = effectiveChildMask();

    storeDir = resolved;
    jobsDir = nevaarize::path_util::joinPath(storeDir, "jobs");
    if (!nevaarize::path_util::createDirectories(jobsDir) &&
        !nevaarize::path_util::isDirectory(jobsDir)) {
        storeDir.clear();
        jobsDir.clear();
        return -1;
    }

    std::vector<std::string> names = nevaarize::path_util::listDirectoryNames(jobsDir);
    for (const std::string& name : names) {
        if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".job") != 0) continue;
        JobRecord record;
        if (!loadRecordLocked(nevaarize::path_util::joinPath(jobsDir, name), record)) continue;
        if (jobs.count(record.id)) continue;
        if (record.state == "running" || record.state == "cancelling") {
            record.state = "failed";
            record.error = "service_restarted";
            record.finishedAt = nowMs();
            persistLocked(record);
        }
        if (!record.idempotencyKey.empty()) {
            idempotencyIndex[record.idempotencyKey] = record.id;
        }
        if (record.state == "queued") {
            pendingQueue.push_back(record.id);
        }
        jobs.emplace(record.id, std::move(record));
    }
    initialized = true;
    dispatchLocked();
    return 1;
}

std::string JobStore::submit(const std::string& script,
                             const std::string& idempotencyKey,
                             int64_t timeoutMs) {
    StoreTraceScope trace("job.submit");
    if (!initialized) return errorJson("not_initialized");
    auto& harness = HarnessRuntime::instance();
    if (!harness.hasCapability(CAP_FS_READ) || !harness.hasCapability(CAP_FS_WRITE)) {
        return errorJson("capability_denied");
    }
    std::lock_guard<std::mutex> lock(mutex);
    if (script.empty() || script.size() > maxScriptBytes) return errorJson("invalid_script");
    if (!idempotencyKey.empty()) {
        auto existingId = idempotencyIndex.find(idempotencyKey);
        if (existingId != idempotencyIndex.end()) {
            auto existingJob = jobs.find(existingId->second);
            if (existingJob != jobs.end()) {
                return okJobJsonLocked(existingJob->second, true, true);
            }
        }
    }
    if (maxQueue != 0 && pendingQueue.size() >= maxQueue) {
        return errorJson("overloaded");
    }

    int64_t effectiveTimeout = timeoutMs <= 0 ? defaultTimeoutMs : timeoutMs;
    effectiveTimeout = clampI64(effectiveTimeout, 1, maxTimeoutMs);

    std::string jobId;
    try {
        jobId = "job-" + hexEncode(cryptoRandomBytes(8));
    } catch (...) {
        jobId = "job-" + nevaarize::formatDecimal(nowMs()) + "-" + nevaarize::formatDecimal(nextSequence++);
    }
    while (jobs.count(jobId)) {
        jobId += "-" + nevaarize::formatDecimal(nextSequence++);
    }

    JobRecord job;
    job.id = jobId;
    job.state = "queued";
    job.idempotencyKey = idempotencyKey;
    job.createdAt = nowMs();
    job.timeoutMs = effectiveTimeout;
    job.maxOutputBytes = maxOutputBytes;
    job.cancelGraceMs = cancelGraceMs;
    if (!nevaarize::path_util::createDirectories(jobDir(jobId)) &&
        !nevaarize::path_util::isDirectory(jobDir(jobId))) {
        return errorJson("storage_error");
    }
    if (!writeDurable(scriptFile(jobId), script)) return errorJson("storage_error");
    if (!persistLocked(job)) return errorJson("storage_error");

    jobs.emplace(jobId, job);
    if (!idempotencyKey.empty()) idempotencyIndex[idempotencyKey] = jobId;
    pendingQueue.push_back(jobId);
    dispatchLocked();
    auto stored = jobs.find(jobId);
    if (stored == jobs.end()) return errorJson("storage_error");
    return okJobJsonLocked(stored->second, true, false);
}

std::string JobStore::get(const std::string& jobId) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = jobs.find(jobId);
    if (it == jobs.end()) return errorJson("not_found");
    return okJobJsonLocked(it->second, true, false);
}

std::string JobStore::list(int64_t limit, int64_t offset) const {
    std::lock_guard<std::mutex> lock(mutex);
    int64_t effectiveLimit = clampI64(limit <= 0 ? 50 : limit, 1, 200);
    int64_t effectiveOffset = offset < 0 ? 0 : offset;
    std::vector<const JobRecord*> ordered;
    ordered.reserve(jobs.size());
    for (const auto& entry : jobs) ordered.push_back(&entry.second);
    std::sort(ordered.begin(), ordered.end(), [](const JobRecord* a, const JobRecord* b) {
        if (a->createdAt != b->createdAt) return a->createdAt > b->createdAt;
        return a->id > b->id;
    });
    size_t begin = effectiveOffset > static_cast<int64_t>(ordered.size())
        ? ordered.size() : static_cast<size_t>(effectiveOffset);
    size_t end = std::min(ordered.size(), begin + static_cast<size_t>(effectiveLimit));
    std::string out = "{\"ok\":1,\"jobs\":[";
    for (size_t i = begin; i < end; ++i) {
        if (i > begin) out += ",";
        out += jobJsonLocked(*ordered[i], false);
    }
    out += "],\"count\":" + nevaarize::formatDecimal(end > begin ? end - begin : 0) +
        ",\"total\":" + nevaarize::formatDecimal(ordered.size()) + "}";
    return out;
}

std::string JobStore::cancel(const std::string& jobId, int64_t graceMs) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = jobs.find(jobId);
    if (it == jobs.end()) return errorJson("not_found");
    JobRecord& job = it->second;
    if (job.state == "queued") {
        job.state = "cancelled";
        job.cancelled = true;
        job.cancelRequested = true;
        job.finishedAt = nowMs();
        pendingQueue.erase(std::remove(pendingQueue.begin(), pendingQueue.end(), jobId),
                           pendingQueue.end());
        persistLocked(job);
        return okJobJsonLocked(job, true, false);
    }
    if (job.state == "running") {
        job.cancelRequested = true;
        if (graceMs >= 0) job.cancelGraceMs = clampI64(graceMs, 0, 600000);
        persistLocked(job);
        return okJobJsonLocked(job, true, false);
    }
    return okJobJsonLocked(job, true, false);
}

std::string JobStore::health() const {
    std::lock_guard<std::mutex> lock(mutex);
    std::string out = "{";
    out += "\"ok\":1,";
    out += "\"initialized\":" + std::string(initialized ? "true" : "false") + ",";
    out += "\"queued\":" + nevaarize::formatDecimal(pendingQueue.size()) + ",";
    out += "\"running\":" + nevaarize::formatDecimal(runningCount) + ",";
    out += "\"total\":" + nevaarize::formatDecimal(jobs.size()) + ",";
    out += "\"maxConcurrent\":" + nevaarize::formatDecimal(maxConcurrent) + ",";
    out += "\"maxQueue\":" + nevaarize::formatDecimal(maxQueue) + ",";
    out += "\"defaultTimeoutMs\":" + nevaarize::formatDecimal(defaultTimeoutMs) + ",";
    out += "\"maxTimeoutMs\":" + nevaarize::formatDecimal(maxTimeoutMs) + ",";
    out += "\"maxOutputBytes\":" + nevaarize::formatDecimal(maxOutputBytes) + ",";
    out += "\"cancelGraceMs\":" + nevaarize::formatDecimal(cancelGraceMs) + ",";
    out += "\"maxScriptBytes\":" + nevaarize::formatDecimal(maxScriptBytes) + ",";
    out += "\"childCapabilityMask\":" + nevaarize::formatDecimal(childCapabilityMask);
    out += "}";
    return out;
}

void JobStore::dispatchLocked() {
    while (runningCount < maxConcurrent && !pendingQueue.empty()) {
        std::string id = pendingQueue.front();
        pendingQueue.pop_front();
        auto it = jobs.find(id);
        if (it == jobs.end() || it->second.state != "queued") continue;
        runningCount++;
        try {
            std::thread([this, id]() { this->runJob(id); }).detach();
        } catch (...) {
            if (runningCount > 0) runningCount--;
            it->second.state = "failed";
            it->second.error = "worker_start_failed";
            it->second.finishedAt = nowMs();
            persistLocked(it->second);
        }
    }
}

std::string JobStore::okJobJsonLocked(const JobRecord& job, bool includeOutput,
                                      bool duplicate) const {
    return "{\"ok\":1,\"duplicate\":" + std::string(duplicate ? "1" : "0") +
        ",\"job\":" + jobJsonLocked(job, includeOutput) + "}";
}

void JobStore::runJob(const std::string& jobId) {
    std::string scriptPath;
    std::string jobDirPath;
    int64_t timeoutMs = 0;
    int64_t outputLimit = 0;
    uint32_t mask = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = jobs.find(jobId);
        if (it == jobs.end() || it->second.state != "queued") {
            if (runningCount > 0) runningCount--;
            dispatchLocked();
            return;
        }
        JobRecord& job = it->second;
        job.state = "running";
        job.startedAt = nowMs();
        job.cancelRequested = false;
        persistLocked(job);
        scriptPath = scriptFile(jobId);
        jobDirPath = jobDir(jobId);
        timeoutMs = job.timeoutMs;
        outputLimit = job.maxOutputBytes;
        mask = childCapabilityMask;
    }

    auto finalize = [&](const std::string& state, int64_t exitCode, bool timedOut,
                        bool cancelled, const std::string& stdoutText,
                        const std::string& stderrText, const std::string& error) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = jobs.find(jobId);
        if (it != jobs.end()) {
            JobRecord& job = it->second;
            job.state = state;
            job.exitCode = exitCode;
            job.timedOut = timedOut;
            job.cancelled = cancelled;
            if (job.cancelRequested) {
                job.cancelled = true;
                if (job.state == "succeeded" || job.state == "failed" || job.state == "timed_out") {
                    job.state = "cancelled";
                }
            }
            job.stdoutText = stdoutText;
            job.stderrText = stderrText;
            job.error = error;
            job.finishedAt = nowMs();
            persistLocked(job);
        }
        if (runningCount > 0) runningCount--;
        dispatchLocked();
    };

    auto& orch = OrchestratorRuntime::instance();
    int64_t handle = orch.create("/proc/self/exe", {scriptPath});
    if (handle <= 0) {
        finalize("failed", -1, false, false, "", "", "spawn_failed");
        return;
    }
    int64_t appliedMask = orch.setCapabilities(handle, static_cast<int64_t>(mask));
    if (appliedMask < 0) {
        orch.close(handle);
        finalize("failed", -1, false, false, "", "", "capability_config_failed");
        return;
    }
    orch.setCwd(handle, jobDirPath);
    orch.setTimeout(handle, timeoutMs);
    orch.setMaxOutputBytes(handle, outputLimit);
    if (orch.start(handle) != 1) {
        orch.close(handle);
        finalize("failed", -1, false, false, "", "", "spawn_failed");
        return;
    }

    OrchestratorStatus status;
    bool cancelIssued = false;
    while (true) {
        status = orch.wait(handle, 100);
        if (status.finished) break;
        bool cancelRequested = false;
        int64_t graceMs = 1000;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = jobs.find(jobId);
            if (it != jobs.end()) {
                cancelRequested = it->second.cancelRequested;
                graceMs = it->second.cancelGraceMs;
            }
        }
        if (cancelRequested && !cancelIssued) {
            cancelIssued = true;
            status = orch.cancel(handle, graceMs);
            if (status.finished) break;
        }
    }
    std::string stdoutText = orch.readStdout(handle, -1);
    std::string stderrText = orch.readStderr(handle, -1);
    orch.close(handle);

    std::string state = "failed";
    std::string error;
    if (status.cancelled || (cancelIssued && status.state == "cancelled")) {
        state = "cancelled";
    } else if (status.timedOut || status.state == "timedout") {
        state = "timed_out";
        error = "timeout";
    } else if (status.exitCode == 0) {
        state = "succeeded";
    } else {
        error = "exit_code_" + nevaarize::formatDecimal(status.exitCode);
    }
    finalize(state, status.exitCode, status.timedOut, state == "cancelled",
             stdoutText, stderrText, error);
    nevaarize::releaseThreadGC();
}

} // namespace stdlib
} // namespace nevaarize
