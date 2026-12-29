/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Orchestrator.hpp - Linux x86-64 supervised process and job orchestration.
 */

#ifndef NEVAARIZE_STDLIB_ORCHESTRATOR_HPP
#define NEVAARIZE_STDLIB_ORCHESTRATOR_HPP

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nevaarize {
namespace stdlib {

struct OrchestratorStatus {
    int64_t handle = 0;
    std::string state = "invalid";
    bool finished = true;
    bool running = false;
    int64_t pid = 0;
    int64_t exitCode = -1;
    int64_t signal = 0;
    bool timedOut = false;
    bool cancelled = false;
    bool outputTruncated = false;
    int64_t outputDroppedBytes = 0;
    int64_t stdoutBytes = 0;
    int64_t stderrBytes = 0;
    int64_t stdoutBuffered = 0;
    int64_t stderrBuffered = 0;
    int64_t elapsedMs = 0;
    std::string error;
};

struct OrchestratorHealth {
    bool healthy = false;
    int64_t activeJobs = 0;
    int64_t runningJobs = 0;
    int64_t openJobs = 0;
    int64_t maxJobs = 0;
    int64_t maxOutputBytes = 0;
    int64_t defaultTimeoutMs = 0;
    int64_t shutdownGraceMs = 0;
    int64_t totalStarted = 0;
    int64_t totalFinished = 0;
    int64_t totalTimedOut = 0;
    int64_t totalCancelled = 0;
    int64_t droppedOutputBytes = 0;
};

class OrchestratorRuntime {
public:
    static OrchestratorRuntime& instance();

    int64_t create(const std::string& program, const std::vector<std::string>& args);
    int64_t setCwd(int64_t handle, const std::string& path);
    int64_t setEnv(int64_t handle, const std::string& name, const std::string& value);
    int64_t setCapabilities(int64_t handle, int64_t mask);
    int64_t setTimeout(int64_t handle, int64_t timeoutMs);
    int64_t setMaxOutputBytes(int64_t handle, int64_t maxBytes);
    int64_t setCancelToken(int64_t handle, int64_t tokenHandle);
    int64_t start(int64_t handle);

    OrchestratorStatus status(int64_t handle);
    OrchestratorStatus wait(int64_t handle, int64_t timeoutMs);
    std::string readStdout(int64_t handle, int64_t maxBytes);
    std::string readStderr(int64_t handle, int64_t maxBytes);
    int64_t writeStdin(int64_t handle, const std::string& data);
    int64_t closeStdin(int64_t handle);

    int64_t signal(int64_t handle, int64_t signalNumber);
    OrchestratorStatus cancel(int64_t handle, int64_t graceMs);
    int64_t close(int64_t handle);

    int64_t activeCount() const;
    OrchestratorHealth health() const;

private:
    struct JobEntry {
        mutable std::mutex mutex;
        int64_t handle = 0;
        std::string program;
        std::vector<std::string> args;
        std::string cwd;
        std::vector<std::pair<std::string, std::string>> envOverrides;
        uint32_t capabilityMask = 0xFu;
        int64_t timeoutMs = 0;
        int64_t maxOutputBytes = 0;
        int64_t cancelToken = 0;
        std::string state = "created";
        bool finished = false;
        bool reaped = false;
        bool countedFinished = false;
        bool timedOut = false;
        bool cancelRequested = false;
        bool cancelled = false;
        bool cancelForceKilled = false;
        bool timeoutForceKilled = false;
        bool outputTruncated = false;
        bool hasStartedAt = false;
        bool hasEndedAt = false;
        bool hasCancelDeadline = false;
        int64_t pid = 0;
        int stdinFd = -1;
        int stdoutFd = -1;
        int stderrFd = -1;
        int64_t exitCode = -1;
        int64_t signalNumber = 0;
        std::chrono::steady_clock::time_point startedAt{};
        std::chrono::steady_clock::time_point endedAt{};
        std::chrono::steady_clock::time_point cancelDeadline{};
        std::string stdoutBuffer;
        std::string stderrBuffer;
        int64_t stdoutBytes = 0;
        int64_t stderrBytes = 0;
        int64_t droppedOutputBytes = 0;
        std::string sandboxCgroup;
        std::string sandboxRoot;
        std::string traceSpan;
    };

    OrchestratorRuntime();
    std::shared_ptr<JobEntry> lookup(int64_t handle) const;
    void pumpLocked(JobEntry& job);
    void pumpPeers(int64_t excludeHandle);
    void drainAvailableLocked(JobEntry& job);
    void drainFdLocked(JobEntry& job, int& fd, std::string& buffer,
                       int64_t& totalBytes);
    void finalizeLocked(JobEntry& job, int waitStatus);
    void requestCancelLocked(JobEntry& job, int64_t graceMs);
    void cancelCreatedLocked(JobEntry& job);
    void closePipesLocked(JobEntry& job);
    OrchestratorStatus snapshotLocked(const JobEntry& job) const;
    OrchestratorStatus invalidStatus(int64_t handle, const std::string& reason) const;

    mutable std::mutex jobsMutex;
    std::unordered_map<int64_t, std::shared_ptr<JobEntry>> jobs;
    int64_t nextHandle = 1;
    int64_t maxOutputLimit = 0;
    int64_t defaultTimeoutMs = 0;
    int64_t shutdownGraceMs = 0;
    std::atomic<int64_t> totalStarted{0};
    std::atomic<int64_t> totalFinished{0};
    std::atomic<int64_t> totalTimedOut{0};
    std::atomic<int64_t> totalCancelled{0};
    std::atomic<int64_t> totalDroppedOutputBytes{0};
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_ORCHESTRATOR_HPP
