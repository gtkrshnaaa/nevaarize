#include "orchestrator.hpp"
#include "harness.hpp"
#include "path_util.hpp"
#include "process_sandbox.hpp"
#include "runtime_policy.hpp"
#include "sync.hpp"
#include "sandbox_linux.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace nevaarize {
namespace stdlib {

namespace {

constexpr size_t kMaxEnvOverrides = 256;
constexpr size_t kMaxEnvNameBytes = 256;
constexpr size_t kMaxEnvValueBytes = 65536;
constexpr size_t kMaxCwdBytes = 4096;
constexpr int64_t kMaxTimeoutMs = 24LL * 60 * 60 * 1000;
constexpr int64_t kMaxCancelGraceMs = 60LL * 60 * 1000;
constexpr int64_t kPostKillWaitMs = 5000;

bool containsNul(const std::string& value) {
    return value.find('\0') != std::string::npos;
}

bool externalExecutionAllowed() {
    const char* value = std::getenv("NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL");
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

bool programIsSelfExecutable(const std::string& program) {
    if (program == "/proc/self/exe") return true;
    struct stat selfStat{};
    if (::stat("/proc/self/exe", &selfStat) != 0) return false;
    struct stat programStat{};
    if (::stat(program.c_str(), &programStat) != 0) return false;
    return S_ISREG(programStat.st_mode) &&
           programStat.st_dev == selfStat.st_dev &&
           programStat.st_ino == selfStat.st_ino;
}

void closeFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

bool setNonBlocking(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool sendSignalToGroup(int64_t pid, int sig) {
    if (pid <= 1 || sig <= 0) return false;
    pid_t target = static_cast<pid_t>(pid);
    if (::kill(-target, sig) == 0) return true;
    return ::kill(target, sig) == 0;
}

int clampTimeout(int64_t timeoutMs) {
    if (timeoutMs < 0) return 0;
    if (timeoutMs > kMaxTimeoutMs) return static_cast<int>(kMaxTimeoutMs);
    return static_cast<int>(timeoutMs);
}

int64_t clampGrace(int64_t graceMs, int64_t fallbackMs) {
    int64_t value = graceMs < 0 ? fallbackMs : graceMs;
    if (value < 0) value = 0;
    if (value > kMaxCancelGraceMs) value = kMaxCancelGraceMs;
    return value;
}

std::string overrideValue(const std::vector<std::pair<std::string, std::string>>& overrides,
                          const std::string& name) {
    for (auto it = overrides.rbegin(); it != overrides.rend(); ++it) {
        if (it->first == name) return it->second;
    }
    return "";
}

std::string resolveExecutable(const std::string& program, const std::string& cwd,
                              const std::vector<std::pair<std::string, std::string>>& overrides) {
    if (program.find('/') != std::string::npos) return program;
    std::string pathValue = overrideValue(overrides, "PATH");
    if (pathValue.empty()) {
        const char* raw = std::getenv("PATH");
        pathValue = raw && *raw ? raw : "/usr/local/bin:/usr/bin:/bin";
    }
    auto probePath = [&](const std::string& candidate) -> std::string {
        if (candidate.empty() || candidate[0] == '/') return candidate;
        std::string base = cwd.empty() ? nevaarize::path_util::currentPath() : cwd;
        if (base.empty()) return candidate;
        return nevaarize::path_util::joinPath(base, candidate);
    };
    size_t cursor = 0;
    while (cursor <= pathValue.size()) {
        size_t colon = pathValue.find(':', cursor);
        std::string dir = colon == std::string::npos
            ? pathValue.substr(cursor) : pathValue.substr(cursor, colon - cursor);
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

} // namespace

OrchestratorRuntime& OrchestratorRuntime::instance() {
    static OrchestratorRuntime runtime;
    return runtime;
}

OrchestratorRuntime::OrchestratorRuntime()
    : maxOutputLimit(nevaarize::orchestratorMaxOutputBytesLimit())
    , defaultTimeoutMs(clampTimeout(nevaarize::orchestratorDefaultTimeoutMs()))
    , shutdownGraceMs(clampGrace(nevaarize::orchestratorShutdownGraceMs(), 1000)) {}

std::shared_ptr<OrchestratorRuntime::JobEntry> OrchestratorRuntime::lookup(int64_t handle) const {
    if (handle <= 0) return nullptr;
    std::lock_guard<std::mutex> lock(jobsMutex);
    auto it = jobs.find(handle);
    return it == jobs.end() ? nullptr : it->second;
}

OrchestratorStatus OrchestratorRuntime::invalidStatus(int64_t handle, const std::string& reason) const {
    OrchestratorStatus status;
    status.handle = handle;
    status.state = "invalid";
    status.error = reason;
    return status;
}

OrchestratorStatus OrchestratorRuntime::snapshotLocked(const JobEntry& job) const {
    OrchestratorStatus status;
    status.handle = job.handle;
    status.state = job.state;
    status.finished = job.finished;
    status.running = job.state == "running";
    status.pid = job.pid;
    status.exitCode = job.exitCode;
    status.signal = job.signalNumber;
    status.timedOut = job.timedOut;
    status.cancelled = job.cancelled;
    status.outputTruncated = job.outputTruncated;
    status.outputDroppedBytes = job.droppedOutputBytes;
    status.stdoutBytes = job.stdoutBytes;
    status.stderrBytes = job.stderrBytes;
    status.stdoutBuffered = static_cast<int64_t>(job.stdoutBuffer.size());
    status.stderrBuffered = static_cast<int64_t>(job.stderrBuffer.size());
    if (job.hasStartedAt) {
        auto end = job.hasEndedAt ? job.endedAt : std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(end - job.startedAt).count();
        status.elapsedMs = elapsed > 0 ? elapsed : 0;
    }
    return status;
}

int64_t OrchestratorRuntime::create(const std::string& program,
                                    const std::vector<std::string>& args) {
    if (program.empty() || containsNul(program)) return -1;
    for (const std::string& arg : args) {
        if (containsNul(arg)) return -1;
    }
    auto& harness = HarnessRuntime::instance();
    if (!harness.hasCapability(CAP_FS_READ) || !harness.hasCapability(CAP_FS_WRITE)) return -1;
    if (!programIsSelfExecutable(program) && !externalExecutionAllowed()) return -1;
    auto job = std::make_shared<JobEntry>();
    job->program = program;
    job->args = args;
    job->capabilityMask = harness.capabilities() & 0xFu;
    job->timeoutMs = defaultTimeoutMs;
    job->maxOutputBytes = maxOutputLimit;
    size_t maxJobsLimit = nevaarize::orchestratorMaxJobsLimit();
    std::lock_guard<std::mutex> lock(jobsMutex);
    if (maxJobsLimit != 0 && jobs.size() >= maxJobsLimit) return -1;
    size_t handleLimit = nevaarize::maxHandleLimit();
    if (handleLimit != 0 && jobs.size() >= handleLimit) return -1;
    int64_t handle = nextHandle++;
    job->handle = handle;
    jobs.emplace(handle, std::move(job));
    return handle;
}

int64_t OrchestratorRuntime::setCwd(int64_t handle, const std::string& path) {
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->state != "created") return 0;
    if (path.empty() || containsNul(path) || path.size() > kMaxCwdBytes) return 0;
    if (!HarnessRuntime::instance().hasCapability(CAP_FS_READ)) return 0;
    job->cwd = path;
    return 1;
}

int64_t OrchestratorRuntime::setEnv(int64_t handle, const std::string& name,
                                    const std::string& value) {
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->state != "created") return 0;
    if (!HarnessRuntime::instance().hasCapability(CAP_ENV)) return 0;
    if (name.empty() || name.size() > kMaxEnvNameBytes || containsNul(name) ||
        name.find('=') != std::string::npos ||
        name == "NEVAARIZE_CAPABILITY_MASK") return 0;
    if (value.size() > kMaxEnvValueBytes || containsNul(value)) return 0;
    for (auto& entry : job->envOverrides) {
        if (entry.first == name) {
            entry.second = value;
            return 1;
        }
    }
    if (job->envOverrides.size() >= kMaxEnvOverrides) return 0;
    job->envOverrides.emplace_back(name, value);
    return 1;
}

int64_t OrchestratorRuntime::setCapabilities(int64_t handle, int64_t mask) {
    auto job = lookup(handle);
    if (!job) return -1;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->state != "created" || mask < 0) return -1;
    uint32_t parentMask = HarnessRuntime::instance().capabilities() & 0xFu;
    uint32_t effective = static_cast<uint32_t>(mask & 0xF) & parentMask;
    job->capabilityMask = effective;
    return static_cast<int64_t>(effective);
}

int64_t OrchestratorRuntime::setTimeout(int64_t handle, int64_t timeoutMs) {
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->state != "created") return 0;
    if (timeoutMs < 0) return 0;
    job->timeoutMs = clampTimeout(timeoutMs);
    return 1;
}

int64_t OrchestratorRuntime::setMaxOutputBytes(int64_t handle, int64_t maxBytes) {
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->state != "created") return 0;
    if (maxBytes <= 0) return 0;
    job->maxOutputBytes = maxBytes > maxOutputLimit ? maxOutputLimit : maxBytes;
    return 1;
}

int64_t OrchestratorRuntime::setCancelToken(int64_t handle, int64_t tokenHandle) {
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || tokenHandle < 0) return 0;
    job->cancelToken = tokenHandle;
    return 1;
}

int64_t OrchestratorRuntime::start(int64_t handle) {
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->state != "created") return 0;
    auto& harness = HarnessRuntime::instance();
    if (!harness.hasCapability(CAP_FS_READ) || !harness.hasCapability(CAP_FS_WRITE)) return 0;
    if (job->cancelToken != 0 && SyncRuntime::instance().cancelIsSet(job->cancelToken) != 0) {
        cancelCreatedLocked(*job);
        return 0;
    }

    std::vector<std::string> argStorage;
    argStorage.reserve(job->args.size() + 1);
    argStorage.push_back(job->program);
    for (const std::string& arg : job->args) argStorage.push_back(arg);
    std::vector<char*> argv;
    argv.reserve(argStorage.size() + 1);
    for (std::string& arg : argStorage) argv.push_back(arg.data());
    argv.push_back(nullptr);

    uint32_t effectiveMask = job->capabilityMask & (harness.capabilities() & 0xFu);
    std::vector<std::string> envStorage;
    std::vector<char*> envp;
    nevaarize::process_sandbox::buildScrubbedEnvironment(
        job->envOverrides,
        nevaarize::process_sandbox::capabilityMaskString(effectiveMask),
        envStorage, envp);
    bool sandboxed = nevaarize::process_sandbox::sandboxRequestedByEnv();
    std::string resolved = resolveExecutable(job->program, job->cwd, job->envOverrides);
    const char* resolvedPath = resolved.c_str();
    const char* cwdPath = job->cwd.empty() ? nullptr : job->cwd.c_str();
    std::string sandboxInput;
    if (sandboxed && programIsSelfExecutable(job->program)) {
        for (const std::string& arg : job->args) {
            if (!arg.empty() && arg[0] != '-' && arg.size() < 4000) {
                sandboxInput = arg;
                break;
            }
        }
    }
    char** argvData = argv.data();
    char** envpData = envp.data();

    if (sandboxed) {
        if (!nevaarize::process_sandbox::prepareSandboxCgroup(handle, job->sandboxCgroup) ||
            !nevaarize::process_sandbox::prepareSandboxRoot(handle, job->sandboxRoot)) {
            nevaarize::process_sandbox::cleanupSandboxCgroup(job->sandboxCgroup);
            nevaarize::process_sandbox::cleanupSandboxRoot(job->sandboxRoot);
            job->sandboxCgroup.clear();
            job->sandboxRoot.clear();
            return 0;
        }
    }
    auto cleanupSandbox = [&]() {
        nevaarize::process_sandbox::cleanupSandboxCgroup(job->sandboxCgroup);
        nevaarize::process_sandbox::cleanupSandboxRoot(job->sandboxRoot);
        job->sandboxCgroup.clear();
        job->sandboxRoot.clear();
    };

    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe2(outPipe, O_CLOEXEC) != 0) {
        cleanupSandbox();
        return 0;
    }
    if (::pipe2(errPipe, O_CLOEXEC) != 0) {
        closeFd(outPipe[0]); closeFd(outPipe[1]);
        cleanupSandbox();
        return 0;
    }
    if (::pipe2(inPipe, O_CLOEXEC) != 0) {
        closeFd(outPipe[0]); closeFd(outPipe[1]);
        closeFd(errPipe[0]); closeFd(errPipe[1]);
        cleanupSandbox();
        return 0;
    }

    pid_t pid = ::_Fork();
    if (pid == 0) {
        ::setpgid(0, 0);
        if (::dup2(inPipe[0], STDIN_FILENO) < 0) ::_exit(126);
        if (::dup2(outPipe[1], STDOUT_FILENO) < 0) ::_exit(126);
        if (::dup2(errPipe[1], STDERR_FILENO) < 0) ::_exit(126);
        if (!sandboxed && cwdPath && ::chdir(cwdPath) != 0) ::_exit(126);
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        uint64_t cpuSeconds = 0;
        if (job->timeoutMs > 0) {
            cpuSeconds = static_cast<uint64_t>((job->timeoutMs + 999) / 1000);
            if (cpuSeconds < 1) cpuSeconds = 1;
        }
        nevaarize::process_sandbox::applyChildHardening(
            cpuSeconds,
            nevaarize::workerMemoryLimitBytes(),
            nevaarize::workerNoFileLimit(),
            nevaarize::workerFileSizeLimit(),
            nevaarize::workerProcessLimit());
        nevaarize::process_sandbox::closeExtraFileDescriptors();
        if (sandboxed) {
            nevaarize::process_sandbox::runSandboxedChild(
                resolved, argvData, envpData, job->cwd, job->sandboxRoot, sandboxInput);
        }
        ::execve(resolvedPath, argvData, envpData);
        ::_exit(127);
    }
    ::close(inPipe[0]);
    if (pid < 0) {
        closeFd(inPipe[1]);
        closeFd(outPipe[0]); closeFd(outPipe[1]);
        closeFd(errPipe[0]); closeFd(errPipe[1]);
        cleanupSandbox();
        return 0;
    }
    ::setpgid(pid, pid);
    if (sandboxed && !nevaarize::process_sandbox::attachSandboxCgroup(job->sandboxCgroup, pid)) {
        ::kill(pid, SIGKILL);
        ::waitpid(pid, nullptr, 0);
        closeFd(inPipe[1]);
        closeFd(outPipe[0]); closeFd(outPipe[1]);
        closeFd(errPipe[0]); closeFd(errPipe[1]);
        cleanupSandbox();
        return 0;
    }
    closeFd(outPipe[1]);
    closeFd(errPipe[1]);
    setNonBlocking(inPipe[1]);
    setNonBlocking(outPipe[0]);
    setNonBlocking(errPipe[0]);
    job->stdinFd = inPipe[1];
    job->stdoutFd = outPipe[0];
    job->stderrFd = errPipe[0];
    job->pid = static_cast<int64_t>(pid);
    job->state = "running";
    job->startedAt = std::chrono::steady_clock::now();
    job->hasStartedAt = true;
    job->traceSpan = HarnessRuntime::instance().traceStart("orchestrator.job");
    totalStarted.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

int64_t OrchestratorRuntime::signal(int64_t handle, int64_t signalNumber) {
    if (signalNumber <= 0 || signalNumber > 64) return 0;
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->state != "running") return 0;
    pumpLocked(*job);
    if (job->finished || job->state != "running") return 0;
    return sendSignalToGroup(job->pid, static_cast<int>(signalNumber)) ? 1 : 0;
}

OrchestratorStatus OrchestratorRuntime::cancel(int64_t handle, int64_t graceMs) {
    auto job = lookup(handle);
    if (!job) return invalidStatus(handle, "invalid handle");
    std::lock_guard<std::mutex> lock(job->mutex);
    if (!job->finished) {
        int64_t grace = clampGrace(graceMs, shutdownGraceMs);
        requestCancelLocked(*job, grace);
        int64_t boundMs = grace + kPostKillWaitMs;
        if (boundMs < grace) boundMs = grace;
        auto waitStart = std::chrono::steady_clock::now();
        while (!job->finished) {
            pumpPeers(handle);
            pumpLocked(*job);
            if (job->finished) break;
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - waitStart).count();
            if (elapsed >= boundMs) break;
            pollfd fds[2];
            int count = 0;
            if (job->stdoutFd >= 0) fds[count++] = {job->stdoutFd, POLLIN, 0};
            if (job->stderrFd >= 0) fds[count++] = {job->stderrFd, POLLIN, 0};
            ::poll(count > 0 ? fds : nullptr, count, 2);
        }
    }
    return snapshotLocked(*job);
}

int64_t OrchestratorRuntime::close(int64_t handle) {
    if (handle <= 0) return 0;
    std::shared_ptr<JobEntry> job;
    {
        std::lock_guard<std::mutex> lock(jobsMutex);
        auto it = jobs.find(handle);
        if (it == jobs.end()) return 0;
        job = it->second;
        jobs.erase(it);
    }
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished) return 1;
    if (job->state == "created" || job->pid <= 0) {
        cancelCreatedLocked(*job);
        return 1;
    }
    if (!job->reaped) {
        sendSignalToGroup(job->pid, SIGKILL);
        int status = 0;
        pid_t waited = 0;
        do {
            waited = ::waitpid(static_cast<pid_t>(job->pid), &status, 0);
        } while (waited < 0 && errno == EINTR);
        finalizeLocked(*job, status);
    } else {
        closePipesLocked(*job);
        job->finished = true;
    }
    return 1;
}

int64_t OrchestratorRuntime::activeCount() const {
    std::vector<std::shared_ptr<JobEntry>> entries;
    {
        std::lock_guard<std::mutex> lock(jobsMutex);
        entries.reserve(jobs.size());
        for (const auto& item : jobs) entries.push_back(item.second);
    }
    int64_t count = 0;
    for (const auto& job : entries) {
        std::lock_guard<std::mutex> lock(job->mutex);
        if (!job->finished) ++count;
    }
    return count;
}

OrchestratorHealth OrchestratorRuntime::health() const {
    OrchestratorHealth result;
    size_t maxJobsLimit = nevaarize::orchestratorMaxJobsLimit();
    result.maxJobs = static_cast<int64_t>(maxJobsLimit);
    result.maxOutputBytes = maxOutputLimit;
    result.defaultTimeoutMs = defaultTimeoutMs;
    result.shutdownGraceMs = shutdownGraceMs;
    std::vector<std::shared_ptr<JobEntry>> entries;
    {
        std::lock_guard<std::mutex> lock(jobsMutex);
        result.openJobs = static_cast<int64_t>(jobs.size());
        entries.reserve(jobs.size());
        for (const auto& item : jobs) entries.push_back(item.second);
    }
    for (const auto& job : entries) {
        std::lock_guard<std::mutex> lock(job->mutex);
        if (!job->finished) {
            ++result.activeJobs;
            if (job->state == "running") ++result.runningJobs;
        }
    }
    result.totalStarted = totalStarted.load(std::memory_order_relaxed);
    result.totalFinished = totalFinished.load(std::memory_order_relaxed);
    result.totalTimedOut = totalTimedOut.load(std::memory_order_relaxed);
    result.totalCancelled = totalCancelled.load(std::memory_order_relaxed);
    result.droppedOutputBytes = totalDroppedOutputBytes.load(std::memory_order_relaxed);
    result.healthy = result.maxOutputBytes > 0 &&
                     (maxJobsLimit == 0 || result.openJobs <= result.maxJobs);
    return result;
}

} // namespace stdlib
} // namespace nevaarize
