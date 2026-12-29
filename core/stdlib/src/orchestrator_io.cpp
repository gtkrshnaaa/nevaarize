#include "orchestrator.hpp"
#include "sync.hpp"
#include "harness.hpp"
#include "sandbox_linux.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace nevaarize {
namespace stdlib {

namespace {

void closePipeFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

bool signalJobGroup(int64_t pid, int sig) {
    if (pid <= 1 || sig <= 0) return false;
    pid_t target = static_cast<pid_t>(pid);
    if (::kill(-target, sig) == 0) return true;
    return ::kill(target, sig) == 0;
}

void pollJobOutput(int stdoutFd, int stderrFd, int timeoutMs) {
    pollfd fds[2];
    int count = 0;
    if (stdoutFd >= 0) fds[count++] = {stdoutFd, POLLIN, 0};
    if (stderrFd >= 0) fds[count++] = {stderrFd, POLLIN, 0};
    ::poll(count > 0 ? fds : nullptr, count, timeoutMs);
}

int64_t clampGraceForJob(int64_t graceMs) {
    constexpr int64_t kMaxGraceMs = 60LL * 60 * 1000;
    if (graceMs < 0) return 0;
    return graceMs > kMaxGraceMs ? kMaxGraceMs : graceMs;
}

} // namespace

void OrchestratorRuntime::closePipesLocked(JobEntry& job) {
    closePipeFd(job.stdinFd);
    closePipeFd(job.stdoutFd);
    closePipeFd(job.stderrFd);
}

int64_t OrchestratorRuntime::writeStdin(int64_t handle, const std::string& data) {
    auto job = lookup(handle);
    if (!job) return -1;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->finished || job->stdinFd < 0) return -1;
    if (data.empty()) return 0;
    size_t total = 0;
    while (total < data.size()) {
        ssize_t written = ::write(job->stdinFd, data.data() + total, data.size() - total);
        if (written > 0) {
            total += static_cast<size_t>(written);
            continue;
        }
        if (written < 0 && errno == EINTR) continue;
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (written < 0 && errno == EPIPE) {
            closePipeFd(job->stdinFd);
            return total > 0 ? static_cast<int64_t>(total) : -1;
        }
        return total > 0 ? static_cast<int64_t>(total) : -1;
    }
    return static_cast<int64_t>(total);
}

int64_t OrchestratorRuntime::closeStdin(int64_t handle) {
    auto job = lookup(handle);
    if (!job) return 0;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->stdinFd < 0) return 0;
    closePipeFd(job->stdinFd);
    return 1;
}

void OrchestratorRuntime::drainFdLocked(JobEntry& job, int& fd, std::string& buffer,
                                        int64_t& totalBytes) {
    if (fd < 0) return;
    char chunk[16 * 1024];
    for (;;) {
        ssize_t got = ::read(fd, chunk, sizeof(chunk));
        if (got > 0) {
            size_t count = static_cast<size_t>(got);
            totalBytes += static_cast<int64_t>(count);
            size_t room = job.maxOutputBytes > static_cast<int64_t>(buffer.size())
                ? static_cast<size_t>(job.maxOutputBytes - static_cast<int64_t>(buffer.size()))
                : 0;
            size_t take = std::min(count, room);
            if (take > 0) buffer.append(chunk, take);
            if (take < count) {
                int64_t dropped = static_cast<int64_t>(count - take);
                job.outputTruncated = true;
                job.droppedOutputBytes += dropped;
                totalDroppedOutputBytes.fetch_add(dropped, std::memory_order_relaxed);
            }
            continue;
        }
        if (got == 0) {
            closePipeFd(fd);
            return;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        closePipeFd(fd);
        return;
    }
}

void OrchestratorRuntime::drainAvailableLocked(JobEntry& job) {
    drainFdLocked(job, job.stdoutFd, job.stdoutBuffer, job.stdoutBytes);
    drainFdLocked(job, job.stderrFd, job.stderrBuffer, job.stderrBytes);
}

void OrchestratorRuntime::cancelCreatedLocked(JobEntry& job) {
    if (job.finished) return;
    nevaarize::process_sandbox::cleanupSandboxCgroup(job.sandboxCgroup);
    nevaarize::process_sandbox::cleanupSandboxRoot(job.sandboxRoot);
    job.sandboxCgroup.clear();
    job.sandboxRoot.clear();
    job.finished = true;
    job.state = "cancelled";
    job.cancelRequested = true;
    job.cancelled = true;
    job.exitCode = -1;
    job.endedAt = std::chrono::steady_clock::now();
    job.hasEndedAt = true;
    if (!job.countedFinished) {
        job.countedFinished = true;
        totalFinished.fetch_add(1, std::memory_order_relaxed);
        totalCancelled.fetch_add(1, std::memory_order_relaxed);
    }
}

void OrchestratorRuntime::requestCancelLocked(JobEntry& job, int64_t graceMs) {
    if (job.state == "created") {
        cancelCreatedLocked(job);
        return;
    }
    if (job.finished || job.cancelRequested) return;
    job.cancelRequested = true;
    job.cancelled = true;
    signalJobGroup(job.pid, SIGTERM);
    int64_t boundedGrace = clampGraceForJob(graceMs);
    job.cancelDeadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(boundedGrace);
    job.hasCancelDeadline = true;
    job.cancelForceKilled = false;
}

void OrchestratorRuntime::finalizeLocked(JobEntry& job, int waitStatus) {
    if (job.finished) return;
    drainAvailableLocked(job);
    closePipesLocked(job);
    job.reaped = true;
    job.finished = true;
    job.signalNumber = 0;
    if (WIFEXITED(waitStatus)) {
        job.exitCode = WEXITSTATUS(waitStatus);
    } else if (WIFSIGNALED(waitStatus)) {
        job.signalNumber = WTERMSIG(waitStatus);
        job.exitCode = 128 + job.signalNumber;
    } else {
        job.exitCode = -1;
    }
    if (job.timedOut) {
        job.state = "timedout";
        job.exitCode = 137;
    } else if (job.cancelRequested) {
        job.cancelled = true;
        job.state = "cancelled";
    } else if (job.signalNumber != 0) {
        job.state = "signaled";
    } else {
        job.state = "exited";
    }
    job.endedAt = std::chrono::steady_clock::now();
    job.hasEndedAt = true;
    nevaarize::process_sandbox::cleanupSandboxCgroup(job.sandboxCgroup);
    nevaarize::process_sandbox::cleanupSandboxRoot(job.sandboxRoot);
    job.sandboxCgroup.clear();
    job.sandboxRoot.clear();
    if (!job.traceSpan.empty()) {
        nevaarize::stdlib::HarnessRuntime::instance().traceEnd(
            job.traceSpan, job.state == "exited" ? "ok" : job.state);
        job.traceSpan.clear();
    }
    if (!job.countedFinished) {
        job.countedFinished = true;
        totalFinished.fetch_add(1, std::memory_order_relaxed);
        if (job.timedOut) totalTimedOut.fetch_add(1, std::memory_order_relaxed);
        if (job.cancelRequested) totalCancelled.fetch_add(1, std::memory_order_relaxed);
    }
}

void OrchestratorRuntime::pumpLocked(JobEntry& job) {
    if (job.finished || job.state == "created") return;

    if (job.cancelToken != 0 && !job.cancelRequested &&
        SyncRuntime::instance().cancelIsSet(job.cancelToken) != 0) {
        requestCancelLocked(job, shutdownGraceMs);
    }

    drainAvailableLocked(job);

    int waitStatus = 0;
    pid_t waited = ::waitpid(static_cast<pid_t>(job.pid), &waitStatus, WNOHANG);
    if (waited == static_cast<pid_t>(job.pid)) {
        finalizeLocked(job, waitStatus);
        return;
    }
    if (waited < 0 && errno == ECHILD) {
        finalizeLocked(job, waitStatus);
        return;
    }

    auto now = std::chrono::steady_clock::now();
    if (job.cancelRequested && job.hasCancelDeadline && !job.cancelForceKilled) {
        if (now >= job.cancelDeadline) {
            signalJobGroup(job.pid, SIGKILL);
            job.cancelForceKilled = true;
            int status = 0;
            pid_t reaped = 0;
            do {
                reaped = ::waitpid(static_cast<pid_t>(job.pid), &status, 0);
            } while (reaped < 0 && errno == EINTR);
            finalizeLocked(job, status);
            return;
        }
    }

    if (!job.cancelRequested && job.timeoutMs > 0) {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - job.startedAt).count();
        if (elapsed >= job.timeoutMs) {
            job.timedOut = true;
            signalJobGroup(job.pid, SIGKILL);
            int status = 0;
            pid_t reaped = 0;
            do {
                reaped = ::waitpid(static_cast<pid_t>(job.pid), &status, 0);
            } while (reaped < 0 && errno == EINTR);
            finalizeLocked(job, status);
        }
    }
}

void OrchestratorRuntime::pumpPeers(int64_t excludeHandle) {
    std::vector<std::shared_ptr<JobEntry>> entries;
    {
        std::lock_guard<std::mutex> lock(jobsMutex);
        entries.reserve(jobs.size());
        for (const auto& item : jobs) {
            if (item.first != excludeHandle) entries.push_back(item.second);
        }
    }
    std::sort(entries.begin(), entries.end(),
              [](const std::shared_ptr<JobEntry>& left,
                 const std::shared_ptr<JobEntry>& right) {
                  return left->handle < right->handle;
              });
    for (const auto& job : entries) {
        std::unique_lock<std::mutex> lock(job->mutex, std::try_to_lock);
        if (lock.owns_lock()) pumpLocked(*job);
    }
}

OrchestratorStatus OrchestratorRuntime::status(int64_t handle) {
    auto job = lookup(handle);
    if (!job) return invalidStatus(handle, "invalid handle");
    pumpPeers(handle);
    std::lock_guard<std::mutex> lock(job->mutex);
    pumpLocked(*job);
    return snapshotLocked(*job);
}

OrchestratorStatus OrchestratorRuntime::wait(int64_t handle, int64_t timeoutMs) {
    auto job = lookup(handle);
    if (!job) return invalidStatus(handle, "invalid handle");
    bool infinite = timeoutMs < 0;
    auto waitStart = std::chrono::steady_clock::now();
    for (;;) {
        pumpPeers(handle);
        std::lock_guard<std::mutex> lock(job->mutex);
        pumpLocked(*job);
        if (job->finished) return snapshotLocked(*job);
        if (timeoutMs == 0) return snapshotLocked(*job);
        int slice = 5;
        if (!infinite) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - waitStart).count();
            if (elapsed >= timeoutMs) return snapshotLocked(*job);
            int64_t remaining = timeoutMs - elapsed;
            slice = static_cast<int>(std::min<int64_t>(remaining, 5));
            if (slice < 1) slice = 1;
        }
        pollJobOutput(job->stdoutFd, job->stderrFd, slice);
    }
}

std::string OrchestratorRuntime::readStdout(int64_t handle, int64_t maxBytes) {
    auto job = lookup(handle);
    if (!job) return "";
    std::lock_guard<std::mutex> lock(job->mutex);
    pumpLocked(*job);
    if (maxBytes == 0) return "";
    if (maxBytes < 0 || static_cast<uint64_t>(maxBytes) >= job->stdoutBuffer.size()) {
        std::string out = std::move(job->stdoutBuffer);
        job->stdoutBuffer.clear();
        return out;
    }
    size_t count = static_cast<size_t>(maxBytes);
    std::string out = job->stdoutBuffer.substr(0, count);
    job->stdoutBuffer.erase(0, count);
    return out;
}

std::string OrchestratorRuntime::readStderr(int64_t handle, int64_t maxBytes) {
    auto job = lookup(handle);
    if (!job) return "";
    std::lock_guard<std::mutex> lock(job->mutex);
    pumpLocked(*job);
    if (maxBytes == 0) return "";
    if (maxBytes < 0 || static_cast<uint64_t>(maxBytes) >= job->stderrBuffer.size()) {
        std::string out = std::move(job->stderrBuffer);
        job->stderrBuffer.clear();
        return out;
    }
    size_t count = static_cast<size_t>(maxBytes);
    std::string out = job->stderrBuffer.substr(0, count);
    job->stderrBuffer.erase(0, count);
    return out;
}

} // namespace stdlib
} // namespace nevaarize
