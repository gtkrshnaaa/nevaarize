#include "harness.hpp"
#include "runtime_policy.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <fcntl.h>
#include <fstream>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace nevaarize {
namespace stdlib {

namespace {

std::string readTempFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return "";
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

HarnessRuntime& HarnessRuntime::instance() {
    static HarnessRuntime runtime;
    return runtime;
}

HarnessRuntime::HarnessRuntime()
    : readPos(0)
    , readLen(0)
    , inputFd(STDIN_FILENO)
    , outputFd(STDOUT_FILENO)
    , eofFlag(false)
    , truncatedFlag(false)
    , maxLineBytesLimit(nevaarize::harnessMaxLineBytesLimit())
    , totalBytesRead(0)
    , totalBytesWritten(0)
    , totalLinesRead(0)
    , listenFd(-1)
    , clientFd(-1)
    , capabilityMask(0xFu)
    , maxConcurrentJobs(nevaarize::harnessMaxJobsLimit()) {
    uint32_t inheritedMask = 0xFu;
    if (readCapabilityEnv(inheritedMask)) {
        capabilityMask.store(inheritedMask & 0xFu);
    }
}

bool HarnessRuntime::readCapabilityEnv(uint32_t& mask) const {
    const char* raw = std::getenv("NEVAARIZE_CAPABILITY_MASK");
    if (!raw || !*raw) return false;
    char* end = nullptr;
    long long parsed = std::strtoll(raw, &end, 10);
    if (end == raw || *end != '\0') return false;
    if (parsed < 0) parsed = 0;
    mask = static_cast<uint32_t>(parsed) & 0xFu;
    return true;
}

size_t HarnessRuntime::maxLineBytes() const {
    return maxLineBytesLimit;
}

bool HarnessRuntime::fillReadBuffer() {
    if (readPos < readLen) return true;
    if (eofFlag) return false;
    while (true) {
        ssize_t got = ::read(inputFd, readBuffer, sizeof(readBuffer));
        if (got > 0) {
            readPos = 0;
            readLen = static_cast<size_t>(got);
            totalBytesRead += static_cast<int64_t>(got);
            return true;
        }
        if (got == 0) {
            eofFlag = true;
            readPos = 0;
            readLen = 0;
            return false;
        }
        if (errno == EINTR) continue;
        eofFlag = true;
        readPos = 0;
        readLen = 0;
        return false;
    }
}

bool HarnessRuntime::readLine(std::string& line) {
    std::lock_guard<std::mutex> lock(readMutex);
    line.clear();
    truncatedFlag = false;
    bool sawAny = false;
    while (true) {
        if (!fillReadBuffer()) {
            if (!sawAny) return false;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            totalLinesRead++;
            return true;
        }
        char* start = readBuffer + readPos;
        size_t available = readLen - readPos;
        const void* newlinePtr = std::memchr(start, '\n', available);
        size_t chunkLen = newlinePtr
            ? static_cast<size_t>(static_cast<const char*>(newlinePtr) - start)
            : available;
        sawAny = true;
        if (!truncatedFlag) {
            if (maxLineBytesLimit != 0 && line.size() + chunkLen > maxLineBytesLimit) {
                size_t canTake = maxLineBytesLimit > line.size()
                    ? maxLineBytesLimit - line.size()
                    : 0;
                line.append(start, canTake);
                truncatedFlag = true;
            } else {
                line.append(start, chunkLen);
            }
        }
        readPos += chunkLen;
        if (newlinePtr) {
            readPos += 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            totalLinesRead++;
            return true;
        }
        if (truncatedFlag) {
            while (true) {
                if (!fillReadBuffer()) {
                    totalLinesRead++;
                    return true;
                }
                char* drainStart = readBuffer + readPos;
                size_t drainAvail = readLen - readPos;
                const void* drainNewline = std::memchr(drainStart, '\n', drainAvail);
                if (drainNewline) {
                    readPos += static_cast<size_t>(
                        static_cast<const char*>(drainNewline) - drainStart) + 1;
                    totalLinesRead++;
                    return true;
                }
                readPos = readLen;
            }
        }
    }
}

bool HarnessRuntime::eof() const {
    std::lock_guard<std::mutex> lock(readMutex);
    return eofFlag;
}

bool HarnessRuntime::lastLineTruncated() const {
    std::lock_guard<std::mutex> lock(readMutex);
    return truncatedFlag;
}

int HarnessRuntime::writeAll(int fd, const char* data, size_t length) {
    size_t written = 0;
    while (written < length) {
        ssize_t n = ::write(fd, data + written, length - written);
        if (n > 0) {
            written += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return -1;
    }
    return 0;
}

int64_t HarnessRuntime::writeLine(const char* data, size_t length) {
    std::lock_guard<std::mutex> lock(writeMutex);
    std::string frame;
    frame.reserve(length + 1);
    if (data && length > 0) frame.append(data, length);
    frame.push_back('\n');
    if (writeAll(outputFd, frame.data(), frame.size()) != 0) return -1;
    totalBytesWritten += static_cast<int64_t>(frame.size());
    return static_cast<int64_t>(frame.size());
}

int64_t HarnessRuntime::writeRaw(const char* data, size_t length) {
    std::lock_guard<std::mutex> lock(writeMutex);
    if (length > 0 && data && writeAll(outputFd, data, length) != 0) return -1;
    totalBytesWritten += static_cast<int64_t>(length);
    return static_cast<int64_t>(length);
}

int64_t HarnessRuntime::flushStreams() {
    return 1;
}

int64_t HarnessRuntime::logLine(const char* data, size_t length) {
    std::lock_guard<std::mutex> lock(writeMutex);
    std::string frame;
    frame.reserve(length + 1);
    if (data && length > 0) frame.append(data, length);
    frame.push_back('\n');
    if (writeAll(STDERR_FILENO, frame.data(), frame.size()) != 0) return -1;
    return static_cast<int64_t>(frame.size());
}

int64_t HarnessRuntime::bytesRead() const {
    std::lock_guard<std::mutex> lock(readMutex);
    return totalBytesRead;
}

int64_t HarnessRuntime::bytesWritten() const {
    std::lock_guard<std::mutex> lock(writeMutex);
    return totalBytesWritten;
}

int64_t HarnessRuntime::linesRead() const {
    std::lock_guard<std::mutex> lock(readMutex);
    return totalLinesRead;
}

int64_t HarnessRuntime::resetMetrics() {
    {
        std::lock_guard<std::mutex> lock(readMutex);
        totalBytesRead = 0;
        totalLinesRead = 0;
    }
    {
        std::lock_guard<std::mutex> lock(writeMutex);
        totalBytesWritten = 0;
    }
    return 0;
}

int64_t HarnessRuntime::listenUnix(const std::string& path) {
    if (!hasCapability(CAP_NET)) return -1;
    std::lock_guard<std::mutex> lock(unixMutex);
    if (listenFd >= 0) {
        ::close(listenFd);
        listenFd = -1;
    }
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return -1;
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    ::unlink(path.c_str());
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    if (::listen(fd, 16) != 0) {
        ::close(fd);
        ::unlink(path.c_str());
        return -1;
    }
    listenFd = fd;
    unixPath = path;
    return 1;
}

int64_t HarnessRuntime::acceptUnix() {
    int accepted = -1;
    {
        std::lock_guard<std::mutex> lock(unixMutex);
        if (listenFd < 0) return -1;
        accepted = ::accept(listenFd, nullptr, nullptr);
        if (accepted < 0) return 0;
        if (clientFd >= 0) ::close(clientFd);
        clientFd = accepted;
    }
    {
        std::lock_guard<std::mutex> lock(readMutex);
        inputFd = accepted;
        readPos = 0;
        readLen = 0;
        eofFlag = false;
        truncatedFlag = false;
    }
    {
        std::lock_guard<std::mutex> lock(writeMutex);
        outputFd = accepted;
    }
    return 1;
}

int64_t HarnessRuntime::closeUnix() {
    int accepted = -1;
    int listener = -1;
    std::string path;
    {
        std::lock_guard<std::mutex> lock(unixMutex);
        accepted = clientFd;
        listener = listenFd;
        path = unixPath;
        clientFd = -1;
        listenFd = -1;
        unixPath.clear();
    }
    if (accepted >= 0) ::close(accepted);
    if (listener >= 0) ::close(listener);
    if (!path.empty()) ::unlink(path.c_str());
    {
        std::lock_guard<std::mutex> lock(readMutex);
        inputFd = STDIN_FILENO;
        readPos = 0;
        readLen = 0;
        eofFlag = false;
        truncatedFlag = false;
    }
    {
        std::lock_guard<std::mutex> lock(writeMutex);
        outputFd = STDOUT_FILENO;
    }
    return 1;
}

std::string HarnessRuntime::env(const std::string& name) const {
    if (!hasCapability(CAP_ENV)) return "";
    if (name.empty() || name.find('=') != std::string::npos) return "";
    const char* value = std::getenv(name.c_str());
    return value ? std::string(value) : std::string();
}

int64_t HarnessRuntime::setCapabilities(int64_t mask) {
    if (mask < 0) mask = 0;
    capabilityMask.store(static_cast<uint32_t>(mask & 0xF));
    return static_cast<int64_t>(capabilityMask.load());
}

int64_t HarnessRuntime::capabilities() const {
    return static_cast<int64_t>(capabilityMask.load());
}

bool HarnessRuntime::hasCapability(uint32_t bit) const {
    return (capabilityMask.load() & bit) != 0;
}

int64_t HarnessRuntime::jobOpen(const std::string& jobId) {
    if (jobId.empty()) return 0;
    std::lock_guard<std::mutex> lock(jobMutex);
    if (maxConcurrentJobs != 0 && activeJobs.size() >= maxConcurrentJobs) return 0;
    if (activeJobs.count(jobId)) return 0;
    activeJobs[jobId] = true;
    cancelledJobs.erase(jobId);
    return 1;
}

int64_t HarnessRuntime::jobClose(const std::string& jobId) {
    std::lock_guard<std::mutex> lock(jobMutex);
    cancelledJobs.erase(jobId);
    return activeJobs.erase(jobId) > 0 ? 1 : 0;
}

int64_t HarnessRuntime::jobCancel(const std::string& jobId) {
    std::lock_guard<std::mutex> lock(jobMutex);
    if (!activeJobs.count(jobId)) return 0;
    cancelledJobs[jobId] = true;
    return 1;
}

int64_t HarnessRuntime::jobIsCancelled(const std::string& jobId) const {
    std::lock_guard<std::mutex> lock(jobMutex);
    return cancelledJobs.count(jobId) > 0 ? 1 : 0;
}

int64_t HarnessRuntime::jobActiveCount() const {
    std::lock_guard<std::mutex> lock(jobMutex);
    return static_cast<int64_t>(activeJobs.size());
}

int64_t HarnessRuntime::setMaxJobs(int64_t maxJobs) {
    std::lock_guard<std::mutex> lock(jobMutex);
    if (maxJobs < 0) maxJobs = 0;
    maxConcurrentJobs = static_cast<size_t>(maxJobs);
    return static_cast<int64_t>(maxConcurrentJobs);
}

int64_t HarnessRuntime::sessionOpen(const std::string& sessionId) {
    if (sessionId.empty()) return 0;
    std::lock_guard<std::mutex> lock(jobMutex);
    size_t handleLimit = nevaarize::maxHandleLimit();
    if (handleLimit != 0 && sessions.size() >= handleLimit) return 0;
    sessions.insert(sessionId);
    return 1;
}

int64_t HarnessRuntime::sessionClose(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(jobMutex);
    return sessions.erase(sessionId) > 0 ? 1 : 0;
}

int64_t HarnessRuntime::sessionExists(const std::string& sessionId) const {
    std::lock_guard<std::mutex> lock(jobMutex);
    return sessions.count(sessionId) > 0 ? 1 : 0;
}

int64_t HarnessRuntime::sessionCount() const {
    std::lock_guard<std::mutex> lock(jobMutex);
    return static_cast<int64_t>(sessions.size());
}

WorkerResult HarnessRuntime::runWorker(const std::string& scriptPath, const std::string& input, int64_t timeoutMs) {
    WorkerResult result;
    if (!hasCapability(CAP_FS_READ) || !hasCapability(CAP_FS_WRITE)) {
        result.exitCode = -1;
        return result;
    }
    if (scriptPath.empty() || timeoutMs <= 0) {
        result.exitCode = -1;
        return result;
    }
    char inTemplate[] = "/tmp/nva_worker_in_XXXXXX";
    char outTemplate[] = "/tmp/nva_worker_out_XXXXXX";
    char errTemplate[] = "/tmp/nva_worker_err_XXXXXX";
    int inFd = ::mkstemp(inTemplate);
    int outFd = ::mkstemp(outTemplate);
    int errFd = ::mkstemp(errTemplate);
    if (inFd < 0 || outFd < 0 || errFd < 0) {
        if (inFd >= 0) ::close(inFd);
        if (outFd >= 0) ::close(outFd);
        if (errFd >= 0) ::close(errFd);
        if (inFd >= 0) ::unlink(inTemplate);
        if (outFd >= 0) ::unlink(outTemplate);
        if (errFd >= 0) ::unlink(errTemplate);
        result.exitCode = -1;
        return result;
    }
    if (!input.empty()) {
        size_t written = 0;
        while (written < input.size()) {
            ssize_t n = ::write(inFd, input.data() + written, input.size() - written);
            if (n > 0) written += static_cast<size_t>(n);
            else if (n < 0 && errno == EINTR) continue;
            else break;
        }
    }
    ::lseek(inFd, 0, SEEK_SET);

    pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(inFd, STDIN_FILENO);
        ::dup2(outFd, STDOUT_FILENO);
        ::dup2(errFd, STDERR_FILENO);
        ::close(inFd);
        ::close(outFd);
        ::close(errFd);
        rlimit cpuLimit{};
        uint64_t seconds = static_cast<uint64_t>((timeoutMs + 999) / 1000);
        if (seconds < 1) seconds = 1;
        cpuLimit.rlim_cur = static_cast<rlim_t>(seconds);
        cpuLimit.rlim_max = static_cast<rlim_t>(seconds);
        ::setrlimit(RLIMIT_CPU, &cpuLimit);
        size_t workerMemoryLimit = nevaarize::workerMemoryLimitBytes();
        if (workerMemoryLimit != 0) {
            rlimit memLimit{};
            memLimit.rlim_cur = static_cast<rlim_t>(workerMemoryLimit);
            memLimit.rlim_max = static_cast<rlim_t>(workerMemoryLimit);
            ::setrlimit(RLIMIT_AS, &memLimit);
        }
        char maskEnv[32];
        std::snprintf(maskEnv, sizeof(maskEnv), "%u", capabilityMask.load() & 0xFu);
        ::setenv("NEVAARIZE_CAPABILITY_MASK", maskEnv, 1);
        ::execl("/proc/self/exe", "nevaarize", scriptPath.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }
    ::close(inFd);
    ::close(outFd);
    ::close(errFd);

    if (pid < 0) {
        ::unlink(inTemplate);
        ::unlink(outTemplate);
        ::unlink(errTemplate);
        result.exitCode = -1;
        return result;
    }

    auto start = std::chrono::steady_clock::now();
    int status = 0;
    bool finished = false;
    while (true) {
        pid_t waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid) {
            finished = true;
            break;
        }
        if (waited < 0 && errno != EINTR) break;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        if (elapsed >= timeoutMs) {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
            result.timedOut = true;
            finished = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!finished) {
        result.exitCode = -1;
    } else if (result.timedOut) {
        result.exitCode = 137;
    } else if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exitCode = 128 + WTERMSIG(status);
    } else {
        result.exitCode = -1;
    }
    result.stdoutText = readTempFile(outTemplate);
    result.stderrText = readTempFile(errTemplate);
    ::unlink(inTemplate);
    ::unlink(outTemplate);
    ::unlink(errTemplate);
    return result;
}

} // namespace stdlib
} // namespace nevaarize
