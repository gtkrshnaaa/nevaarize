#include "system.hpp"
#include "harness.hpp"
#include "process_sandbox.hpp"
#include "runtime_policy.hpp"
#include "path_util.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace nevaarize {
namespace stdlib {

namespace {

bool setNonBlocking(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void closeIfOpen(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

std::once_flag g_signalPipeOnce;
int g_signalPipe[2] = {-1, -1};
bool g_signalPipeReady = false;

void signalPipeHandler(int signum) {
    if (g_signalPipe[1] < 0) return;
    uint8_t byte = static_cast<uint8_t>(signum);
    ssize_t ignored = ::write(g_signalPipe[1], &byte, sizeof(byte));
    (void)ignored;
}

bool ensureSignalPipe() {
    std::call_once(g_signalPipeOnce, []() {
#if defined(__linux__)
        if (::pipe2(g_signalPipe, O_CLOEXEC | O_NONBLOCK) != 0) {
            g_signalPipe[0] = -1;
            g_signalPipe[1] = -1;
            return;
        }
        struct sigaction action{};
        action.sa_handler = signalPipeHandler;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        for (int sig : {SIGINT, SIGTERM, SIGHUP}) {
            if (::sigaction(sig, &action, nullptr) != 0) {
                ::close(g_signalPipe[0]);
                ::close(g_signalPipe[1]);
                g_signalPipe[0] = -1;
                g_signalPipe[1] = -1;
                return;
            }
        }
        g_signalPipeReady = true;
#endif
    });
    return g_signalPipeReady;
}

} // namespace

SystemRuntime& SystemRuntime::instance() {
    static SystemRuntime runtime;
    return runtime;
}

bool SystemRuntime::canRead() const {
    return HarnessRuntime::instance().hasCapability(CAP_FS_READ);
}

bool SystemRuntime::canWrite() const {
    return HarnessRuntime::instance().hasCapability(CAP_FS_WRITE);
}

void SystemRuntime::setProgramArgs(std::vector<std::string> args) {
    std::lock_guard<std::mutex> lock(argsMutex);
    arguments = std::move(args);
}

std::vector<std::string> SystemRuntime::programArgs() const {
    std::lock_guard<std::mutex> lock(argsMutex);
    return arguments;
}

bool SystemRuntime::tryAcquireFileSlot() {
    size_t limit = nevaarize::maxHandleLimit();
    if (limit == 0) {
        fileCount.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    size_t current = fileCount.load(std::memory_order_acquire);
    while (current < limit) {
        if (fileCount.compare_exchange_weak(current, current + 1,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

std::mutex& SystemRuntime::stripeFor(int64_t handle) const {
    return handlesMutex.forKey(static_cast<uint64_t>(handle));
}

std::shared_ptr<SystemRuntime::FileEntry> SystemRuntime::lookupFile(int64_t handle) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = files.find(handle);
    return it == files.end() ? nullptr : it->second;
}

int64_t SystemRuntime::fileOpen(const std::string& path, int64_t mode) {
    bool needsRead = (mode == 0 || mode == 3);
    bool needsWrite = (mode == 1 || mode == 2 || mode == 3);
    if (needsRead && !canRead()) return -1;
    if (needsWrite && !canWrite()) return -1;
    if (path.empty()) return -1;
    int flags = 0;
    switch (mode) {
        case 0: flags = O_RDONLY; break;
        case 1: flags = O_WRONLY | O_CREAT | O_TRUNC; break;
        case 2: flags = O_WRONLY | O_CREAT | O_APPEND; break;
        case 3: flags = O_RDWR | O_CREAT; break;
        default: return -1;
    }
    int fd = ::open(path.c_str(), flags | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    if (!tryAcquireFileSlot()) {
        ::close(fd);
        return -1;
    }
    auto entry = std::make_shared<FileEntry>();
    entry->fd = fd;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    files.emplace(handle, std::move(entry));
    return handle;
}

std::string SystemRuntime::fileRead(int64_t handle, int64_t count) {
    if (!canRead()) return "";
    auto entry = lookupFile(handle);
    if (!entry) return "";
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return "";
    try {
    std::string out;
    constexpr size_t chunkSize = 64 * 1024;
    if (count < 0) {
        while (true) {
            size_t oldSize = out.size();
            out.resize(oldSize + chunkSize);
            ssize_t n = ::read(entry->fd, out.data() + oldSize, chunkSize);
            if (n > 0) {
                out.resize(oldSize + static_cast<size_t>(n));
                continue;
            }
            out.resize(oldSize);
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        return out;
    }
    size_t remaining = static_cast<size_t>(count);
    while (remaining > 0) {
        size_t take = std::min(remaining, chunkSize);
        if (out.size() > static_cast<size_t>(std::numeric_limits<int64_t>::max()) - take) break;
        size_t oldSize = out.size();
        out.resize(oldSize + take);
        ssize_t n = ::read(entry->fd, out.data() + oldSize, take);
        if (n > 0) {
            out.resize(oldSize + static_cast<size_t>(n));
            remaining -= static_cast<size_t>(n);
            continue;
        }
        out.resize(oldSize);
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    return out;
    } catch (...) {
        return "";
    }
}

int64_t SystemRuntime::fileWrite(int64_t handle, const std::string& data) {
    if (!canWrite()) return -1;
    auto entry = lookupFile(handle);
    if (!entry) return -1;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return -1;
    size_t written = 0;
    while (written < data.size()) {
        ssize_t n = ::write(entry->fd, data.data() + written, data.size() - written);
        if (n > 0) {
            written += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return written == 0 ? -1 : static_cast<int64_t>(written);
    }
    return static_cast<int64_t>(written);
}

int64_t SystemRuntime::fileSeek(int64_t handle, int64_t offset, int64_t whence) {
    auto entry = lookupFile(handle);
    if (!entry) return -1;
    int origin = SEEK_SET;
    if (whence == 1) origin = SEEK_CUR;
    else if (whence == 2) origin = SEEK_END;
    else if (whence != 0) return -1;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return -1;
    off_t result = ::lseek(entry->fd, static_cast<off_t>(offset), origin);
    return result < 0 ? -1 : static_cast<int64_t>(result);
}

int64_t SystemRuntime::fileFlush(int64_t handle) {
    auto entry = lookupFile(handle);
    if (!entry) return 0;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return 0;
    return ::fsync(entry->fd) == 0 ? 1 : 0;
}

int64_t SystemRuntime::fileClose(int64_t handle) {
    std::shared_ptr<FileEntry> entry;
    {
        std::lock_guard<std::mutex> lock(stripeFor(handle));
        auto it = files.find(handle);
        if (it == files.end()) return 0;
        entry = it->second;
        files.erase(it);
        fileCount.fetch_sub(1, std::memory_order_release);
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd >= 0) {
        ::close(entry->fd);
        entry->fd = -1;
    }
    return 1;
}

int64_t SystemRuntime::fileSize(const std::string& path) {
    if (!canRead()) return -1;
    return nevaarize::path_util::fileSize(path);
}

int64_t SystemRuntime::fileExists(const std::string& path) {
    if (!canRead()) return 0;
    return nevaarize::path_util::exists(path) ? 1 : 0;
}

int64_t SystemRuntime::isDir(const std::string& path) {
    if (!canRead()) return 0;
    return nevaarize::path_util::isDirectory(path) ? 1 : 0;
}

int64_t SystemRuntime::isFile(const std::string& path) {
    if (!canRead()) return 0;
    return nevaarize::path_util::isRegularFile(path) ? 1 : 0;
}

std::vector<std::string> SystemRuntime::listDir(const std::string& path) {
    if (!canRead()) return {};
    return nevaarize::path_util::listDirectoryNames(path);
}

int64_t SystemRuntime::mkdir(const std::string& path) {
    if (!canWrite()) return 0;
    return nevaarize::path_util::createDirectory(path) ? 1 : 0;
}

int64_t SystemRuntime::mkdirAll(const std::string& path) {
    if (!canWrite()) return 0;
    if (nevaarize::path_util::isDirectory(path)) return 1;
    return nevaarize::path_util::createDirectories(path) ? 1 : 0;
}

int64_t SystemRuntime::remove(const std::string& path) {
    if (!canWrite()) return 0;
    return nevaarize::path_util::removePath(path) ? 1 : 0;
}

int64_t SystemRuntime::removeAll(const std::string& path) {
    if (!canWrite()) return 0;
    uint64_t removed = 0;
    if (!nevaarize::path_util::removeAll(path, removed)) return 0;
    return removed > 0 ? 1 : 0;
}

int64_t SystemRuntime::rename(const std::string& oldPath, const std::string& newPath) {
    if (!canRead() || !canWrite()) return 0;
    return nevaarize::path_util::renamePath(oldPath, newPath) ? 1 : 0;
}

std::string SystemRuntime::cwd() {
    if (!canRead()) return "";
    return nevaarize::path_util::currentPath();
}

int64_t SystemRuntime::chdir(const std::string& path) {
    if (!canRead() || path.empty()) return 0;
    return ::chdir(path.c_str()) == 0 ? 1 : 0;
}

std::string SystemRuntime::envGet(const std::string& name) {
    if (!HarnessRuntime::instance().hasCapability(CAP_ENV)) return "";
    if (name.empty() || name.find('=') != std::string::npos) return "";
    const char* value = std::getenv(name.c_str());
    return value ? std::string(value) : std::string();
}

std::string SystemRuntime::which(const std::string& program) {
    if (!canRead() || program.empty()) return "";
    if (program.find('/') != std::string::npos) {
        if (nevaarize::path_util::isRegularFile(program) && ::access(program.c_str(), X_OK) == 0) {
            return nevaarize::path_util::lexicalNormalize(program);
        }
        return "";
    }
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv || pathEnv[0] == '\0') return "";
    std::string pathStr(pathEnv);
    size_t start = 0;
    while (start <= pathStr.size()) {
        size_t colon = pathStr.find(':', start);
        std::string dir = (colon == std::string::npos) ? pathStr.substr(start) : pathStr.substr(start, colon - start);
        if (dir.empty()) dir = ".";
        std::string candidate = (dir.back() == '/') ? (dir + program) : (dir + "/" + program);
        if (nevaarize::path_util::isRegularFile(candidate) && ::access(candidate.c_str(), X_OK) == 0) {
            return nevaarize::path_util::lexicalNormalize(candidate);
        }
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return "";
}

int64_t SystemRuntime::envSet(const std::string& name, const std::string& value) {
    if (!HarnessRuntime::instance().hasCapability(CAP_ENV)) return 0;
    if (name.empty() || name.find('=') != std::string::npos) return 0;
    int result = ::setenv(name.c_str(), value.c_str(), 1) == 0 ? 1 : 0;
    if (result) nevaarize::ResourceBudget::instance().refreshNow();
    return result;
}

int64_t SystemRuntime::processId() {
    return static_cast<int64_t>(::getpid());
}

int64_t SystemRuntime::waitSignal(int64_t timeoutMs) {
    if (!ensureSignalPipe()) return -1;
    auto drainOne = [&]() -> int64_t {
        for (;;) {
            uint8_t byte = 0;
            ssize_t n = ::read(g_signalPipe[0], &byte, sizeof(byte));
            if (n == 1) return static_cast<int64_t>(byte);
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
    };
    int64_t pending = drainOne();
    if (pending >= 0) return pending;
    if (timeoutMs == 0) return 0;
    const auto deadline = timeoutMs > 0
        ? std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs)
        : std::chrono::steady_clock::time_point::max();
    while (true) {
        int waitMs = -1;
        if (timeoutMs > 0) {
            auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0) return 0;
            waitMs = static_cast<int>(std::min<int64_t>(remaining, std::numeric_limits<int>::max()));
        }
        pollfd pfd{};
        pfd.fd = g_signalPipe[0];
        pfd.events = POLLIN;
        int ready = ::poll(&pfd, 1, waitMs);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (ready == 0) return 0;
        int64_t signalValue = drainOne();
        if (signalValue >= 0) return signalValue;
    }
}

ProcessResult SystemRuntime::runProcess(const std::string& program,
                                        const std::vector<std::string>& args,
                                        const std::string& input,
                                        int64_t timeoutMs) {
    ProcessResult result;
    if (!canRead() || !canWrite() || program.empty()) return result;

    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe(inPipe) != 0 || ::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        closeIfOpen(inPipe[0]); closeIfOpen(inPipe[1]);
        closeIfOpen(outPipe[0]); closeIfOpen(outPipe[1]);
        closeIfOpen(errPipe[0]); closeIfOpen(errPipe[1]);
        return result;
    }

    std::vector<std::string> argStorage;
    argStorage.reserve(args.size() + 1);
    argStorage.push_back(program);
    for (const auto& arg : args) argStorage.push_back(arg);
    std::vector<char*> argv;
    argv.reserve(argStorage.size() + 1);
    for (auto& arg : argStorage) argv.push_back(arg.data());
    argv.push_back(nullptr);

    uint32_t effectiveMask = HarnessRuntime::instance().capabilities() & 0xFu;
    std::vector<std::string> envStorage;
    std::vector<char*> envp;
    nevaarize::process_sandbox::buildScrubbedEnvironment(
        {}, nevaarize::process_sandbox::capabilityMaskString(effectiveMask),
        envStorage, envp);
    const char* rawPath = std::getenv("PATH");
    std::string pathValue = rawPath && *rawPath
        ? std::string(rawPath)
        : std::string("/usr/local/bin:/usr/bin:/bin");
    std::string resolved = nevaarize::process_sandbox::resolveExecutablePath(
        program, "", pathValue);
    uint64_t cpuSeconds = 0;
    if (timeoutMs > 0) {
        cpuSeconds = static_cast<uint64_t>((timeoutMs + 999) / 1000);
        if (cpuSeconds < 1) cpuSeconds = 1;
    }

    pid_t pid = ::_Fork();
    if (pid == 0) {
        ::setpgid(0, 0);
        if (::dup2(inPipe[0], STDIN_FILENO) < 0) ::_exit(126);
        if (::dup2(outPipe[1], STDOUT_FILENO) < 0) ::_exit(126);
        if (::dup2(errPipe[1], STDERR_FILENO) < 0) ::_exit(126);
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        nevaarize::process_sandbox::applyChildHardening(
            cpuSeconds,
            nevaarize::workerMemoryLimitBytes(),
            nevaarize::workerNoFileLimit(),
            nevaarize::workerFileSizeLimit(),
            nevaarize::workerProcessLimit());
        nevaarize::process_sandbox::closeExtraFileDescriptors();
        ::execve(resolved.c_str(), argv.data(), envp.data());
        ::_exit(127);
    }
    ::close(inPipe[0]);
    ::close(outPipe[1]);
    ::close(errPipe[1]);
    if (pid > 0) {
        ::setpgid(pid, pid);
    }
    if (pid < 0) {
        closeIfOpen(inPipe[1]); closeIfOpen(outPipe[0]); closeIfOpen(errPipe[0]);
        return result;
    }

    int inFd = inPipe[1];
    int outFd = outPipe[0];
    int errFd = errPipe[0];
    setNonBlocking(inFd);
    setNonBlocking(outFd);
    setNonBlocking(errFd);

    size_t inputOffset = 0;
    bool childDone = false;
    int status = 0;
    auto start = std::chrono::steady_clock::now();
    char buffer[64 * 1024];

    while (!childDone || outFd >= 0 || errFd >= 0) {
        if (timeoutMs > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
            if (elapsed >= timeoutMs) {
                if (::kill(-pid, SIGKILL) != 0) {
                    ::kill(pid, SIGKILL);
                }
                ::waitpid(pid, &status, 0);
                childDone = true;
                result.timedOut = true;
                break;
            }
        }
        if (!childDone) {
            pid_t waited = ::waitpid(pid, &status, WNOHANG);
            if (waited == pid) childDone = true;
        }

        struct pollfd fds[3];
        int fdCount = 0;
        int inIndex = -1;
        int outIndex = -1;
        int errIndex = -1;
        if (inFd >= 0) {
            inIndex = fdCount;
            fds[fdCount++] = {inFd, POLLOUT, 0};
        }
        if (outFd >= 0) {
            outIndex = fdCount;
            fds[fdCount++] = {outFd, POLLIN, 0};
        }
        if (errFd >= 0) {
            errIndex = fdCount;
            fds[fdCount++] = {errFd, POLLIN, 0};
        }
        if (fdCount > 0) {
            ::poll(fds, fdCount, 10);
        } else if (!childDone) {
            ::poll(nullptr, 0, 10);
            continue;
        }

        if (inIndex >= 0 && (fds[inIndex].revents & (POLLOUT | POLLERR | POLLHUP))) {
            if (inputOffset >= input.size()) {
                closeIfOpen(inFd);
            } else {
                ssize_t n = ::write(inFd, input.data() + inputOffset, input.size() - inputOffset);
                if (n > 0) inputOffset += static_cast<size_t>(n);
                else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) closeIfOpen(inFd);
                if (inputOffset >= input.size()) closeIfOpen(inFd);
            }
        }
        if (outIndex >= 0 && (fds[outIndex].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = ::read(outFd, buffer, sizeof(buffer));
            if (n > 0) result.stdoutText.append(buffer, static_cast<size_t>(n));
            else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) closeIfOpen(outFd);
        }
        if (errIndex >= 0 && (fds[errIndex].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = ::read(errFd, buffer, sizeof(buffer));
            if (n > 0) result.stderrText.append(buffer, static_cast<size_t>(n));
            else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) closeIfOpen(errFd);
        }
    }

    closeIfOpen(inFd);
    closeIfOpen(outFd);
    closeIfOpen(errFd);
    if (!childDone) {
        ::waitpid(pid, &status, 0);
    }
    if (result.timedOut) {
        result.exitCode = 137;
    } else if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exitCode = 128 + WTERMSIG(status);
    }
    return result;
}

namespace {

bool writeAllFd(int fd, const char* data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        ssize_t written = ::write(fd, data + offset, len - offset);
        if (written > 0) {
            offset += static_cast<size_t>(written);
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

bool matchGlobSegment(const std::string& pat, size_t pi, const std::string& text, size_t ti) {
    size_t starPi = std::string::npos;
    size_t starTi = 0;
    while (ti < text.size()) {
        if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pat.size() && pat[pi] == '*') {
            if (pi + 1 < pat.size() && pat[pi + 1] == '*') {
                size_t next = pi + 2;
                if (next < pat.size() && pat[next] == '/') ++next;
                for (size_t skip = ti; skip <= text.size(); ++skip) {
                    if (skip == ti || text[skip - 1] == '/') {
                        if (matchGlobSegment(pat, next, text, skip)) return true;
                    }
                }
                return false;
            }
            starPi = pi++;
            starTi = ti;
        } else if (starPi != std::string::npos && text[starTi] != '/') {
            pi = starPi + 1;
            ti = ++starTi;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

} // namespace

std::string SystemRuntime::pathJoin(const std::string& base, const std::string& child) {
    return nevaarize::path_util::joinPath(base, child);
}

std::string SystemRuntime::pathDirname(const std::string& path) {
    std::string parent = nevaarize::path_util::parentPath(path);
    return parent.empty() ? "." : parent;
}

std::string SystemRuntime::pathBasename(const std::string& path) {
    return nevaarize::path_util::filename(path);
}

std::string SystemRuntime::pathExt(const std::string& path) {
    return nevaarize::path_util::extension(path);
}

std::string SystemRuntime::pathNormalize(const std::string& path) {
    return nevaarize::path_util::lexicalNormalize(path);
}

std::string SystemRuntime::pathAbs(const std::string& path) {
    if (nevaarize::path_util::isAbsolute(path)) {
        return nevaarize::path_util::lexicalNormalize(path);
    }
    return nevaarize::path_util::lexicalNormalize(nevaarize::path_util::joinPath(cwd(), path));
}

int64_t SystemRuntime::copyFile(const std::string& src, const std::string& dst) {
    if (!canRead() || !canWrite()) return 0;
    struct stat st {};
    if (::stat(src.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    int inFd = ::open(src.c_str(), O_RDONLY | O_CLOEXEC);
    if (inFd < 0) return 0;
    int outFd = ::open(dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st.st_mode & 0777);
    if (outFd < 0) {
        ::close(inFd);
        return 0;
    }
    char buffer[64 * 1024];
    bool ok = true;
    for (;;) {
        ssize_t n = ::read(inFd, buffer, sizeof(buffer));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        if (!writeAllFd(outFd, buffer, static_cast<size_t>(n))) {
            ok = false;
            break;
        }
    }
    ::close(inFd);
    if (::close(outFd) != 0) ok = false;
    return ok ? 1 : 0;
}

int64_t SystemRuntime::moveFile(const std::string& src, const std::string& dst) {
    if (!canRead() || !canWrite()) return 0;
    if (::rename(src.c_str(), dst.c_str()) == 0) return 1;
    if (errno == EXDEV) {
        if (copyFile(src, dst) == 1 && remove(src) == 1) return 1;
    }
    return 0;
}

std::string SystemRuntime::tempDir() {
    const char* env = std::getenv("TMPDIR");
    if (env && env[0] != '\0') return std::string(env);
    return "/tmp";
}

std::string SystemRuntime::tempFile(const std::string& prefix) {
    if (!canWrite()) return "";
    std::string safePrefix;
    safePrefix.reserve(prefix.size());
    for (char c : prefix) {
        if (c == '/' || c == '\\' || c == '\0') safePrefix.push_back('_');
        else safePrefix.push_back(c);
    }
    std::string tmpl = nevaarize::path_util::joinPath(tempDir(), safePrefix + "XXXXXX");
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    int fd = ::mkstemp(buf.data());
    if (fd < 0) return "";
    ::close(fd);
    return std::string(buf.data());
}

std::vector<std::string> SystemRuntime::readLines(const std::string& path) {
    std::vector<std::string> lines;
    if (!canRead()) return lines;
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return lines;
    std::string content;
    char buffer[64 * 1024];
    for (;;) {
        ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return lines;
        }
        content.append(buffer, static_cast<size_t>(n));
    }
    ::close(fd);
    size_t start = 0;
    while (start < content.size()) {
        size_t nl = content.find('\n', start);
        size_t end = (nl == std::string::npos) ? content.size() : nl;
        size_t trimmedEnd = end;
        if (trimmedEnd > start && content[trimmedEnd - 1] == '\r') --trimmedEnd;
        lines.emplace_back(content.data() + start, trimmedEnd - start);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

int64_t SystemRuntime::writeAtomic(const std::string& path, const std::string& content) {
    if (!canWrite() || path.empty()) return 0;
    std::string parent = nevaarize::path_util::parentPath(path);
    if (parent.empty()) parent = ".";
    std::string base = nevaarize::path_util::filename(path);
    std::string tmpl = nevaarize::path_util::joinPath(parent, "." + base + ".tmpXXXXXX");
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    int fd = ::mkstemp(buf.data());
    if (fd < 0) return 0;
    bool ok = writeAllFd(fd, content.data(), content.size());
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        ::unlink(buf.data());
        return 0;
    }
    if (::rename(buf.data(), path.c_str()) != 0) {
        ::unlink(buf.data());
        return 0;
    }
    return 1;
}

std::vector<std::string> SystemRuntime::walkDir(const std::string& root) {
    std::vector<std::string> results;
    if (!canRead()) return results;
    if (!nevaarize::path_util::isDirectory(root)) return results;
    std::vector<std::string> stack = {root};
    while (!stack.empty()) {
        std::string current = std::move(stack.back());
        stack.pop_back();
        std::vector<std::string> names = nevaarize::path_util::listDirectoryNames(current);
        for (const std::string& name : names) {
            std::string full = nevaarize::path_util::joinPath(current, name);
            results.push_back(full);
            // Do not follow symlinks to directories to prevent symlink loops.
            if (nevaarize::path_util::isDirectoryLink(full)) {
                stack.push_back(full);
            }
        }
    }
    std::sort(results.begin(), results.end());
    return results;
}

std::vector<std::string> SystemRuntime::globPaths(const std::string& pattern) {
    std::vector<std::string> matches;
    if (!canRead() || pattern.empty()) return matches;
    size_t wildcardPos = pattern.find_first_of("*?");
    std::string baseDir = ".";
    if (wildcardPos != std::string::npos) {
        size_t slash = pattern.rfind('/', wildcardPos);
        if (slash != std::string::npos) {
            baseDir = (slash == 0) ? "/" : pattern.substr(0, slash);
        }
    } else {
        if (nevaarize::path_util::exists(pattern)) matches.push_back(pattern);
        return matches;
    }
    std::vector<std::string> entries = walkDir(baseDir);
    std::string normPat = nevaarize::path_util::lexicalNormalize(pattern);
    for (const std::string& entry : entries) {
        std::string normEntry = nevaarize::path_util::lexicalNormalize(entry);
        if (matchGlobSegment(normPat, 0, normEntry, 0)) {
            matches.push_back(entry);
        }
    }
    std::sort(matches.begin(), matches.end());
    return matches;
}

ParsedCliArgs parseCliArgs(const std::vector<std::string>& args) {
    ParsedCliArgs out;
    bool endOfOptions = false;
    for (const std::string& tok : args) {
        if (endOfOptions) {
            out.positionals.push_back(tok);
            continue;
        }
        if (tok == "--") {
            endOfOptions = true;
            continue;
        }
        if (tok == "-h" || tok == "--help") {
            out.help = true;
            out.booleans["help"] = true;
            continue;
        }
        if (tok.size() > 2 && tok[0] == '-' && tok[1] == '-') {
            std::string body = tok.substr(2);
            size_t eq = body.find('=');
            if (eq != std::string::npos) {
                std::string key = body.substr(0, eq);
                if (key.empty()) {
                    out.error = "Invalid empty option name: " + tok;
                    continue;
                }
                out.values[key] = body.substr(eq + 1);
            } else if (body.size() > 3 && body.compare(0, 3, "no-") == 0) {
                out.booleans[body.substr(3)] = false;
            } else {
                out.booleans[body] = true;
            }
            continue;
        }
        if (tok.size() >= 2 && tok[0] == '-' && tok[1] != '-') {
            for (size_t i = 1; i < tok.size(); ++i) {
                char ch = tok[i];
                if (ch == 'h') out.help = true;
                out.booleans[std::string(1, ch)] = true;
            }
            continue;
        }
        out.positionals.push_back(tok);
    }
    return out;
}

ParsedCliCommand parseCliCommand(const std::vector<std::string>& rawArgs,
                                 const std::unordered_map<std::string, std::string>& commandSpecs) {
    ParsedCliCommand out;
    bool endOfOptions = false;
    std::vector<std::string> positionals;
    for (size_t i = 0; i < rawArgs.size(); ++i) {
        const std::string& tok = rawArgs[i];
        if (endOfOptions) {
            positionals.push_back(tok);
            continue;
        }
        if (tok == "--") {
            endOfOptions = true;
            continue;
        }
        if (tok == "-h" || tok == "--help") {
            out.help = true;
            out.booleans["help"] = true;
            continue;
        }
        if (tok.size() > 2 && tok[0] == '-' && tok[1] == '-') {
            std::string body = tok.substr(2);
            size_t eq = body.find('=');
            if (eq != std::string::npos) {
                std::string key = body.substr(0, eq);
                if (key.empty()) {
                    out.error = "Invalid empty option name: " + tok;
                    continue;
                }
                out.values[key] = body.substr(eq + 1);
            } else if (body.size() > 3 && body.compare(0, 3, "no-") == 0) {
                out.booleans[body.substr(3)] = false;
            } else if (i + 1 < rawArgs.size() && !rawArgs[i + 1].empty() &&
                       rawArgs[i + 1][0] != '-') {
                out.values[body] = rawArgs[++i];
            } else {
                out.booleans[body] = true;
            }
            continue;
        }
        if (tok.size() >= 2 && tok[0] == '-' && tok[1] != '-') {
            for (size_t j = 1; j < tok.size(); ++j) {
                char ch = tok[j];
                if (ch == 'h') out.help = true;
                out.booleans[std::string(1, ch)] = true;
            }
            continue;
        }
        positionals.push_back(tok);
    }
    if (!positionals.empty()) {
        out.command = positionals[0];
        for (size_t i = 1; i < positionals.size(); ++i) {
            out.args.push_back(positionals[i]);
        }
        out.known = (commandSpecs.find(out.command) != commandSpecs.end());
        if (!out.known && !out.help && out.error.empty() && !commandSpecs.empty()) {
            out.error = "Unknown command: " + out.command;
        }
    }
    return out;
}

std::string formatCliHelp(const std::string& appName,
                          const std::string& description,
                          const std::unordered_map<std::string, std::string>& commandSpecs) {
    std::string out = appName;
    if (!description.empty()) {
        out += " - " + description;
    }
    out += "\n\nUsage:\n  " + appName + " <command> [arguments] [options]\n";
    if (!commandSpecs.empty()) {
        std::vector<std::string> names;
        names.reserve(commandSpecs.size());
        size_t maxLen = 0;
        for (const auto& [name, _] : commandSpecs) {
            names.push_back(name);
            if (name.size() > maxLen) maxLen = name.size();
        }
        std::sort(names.begin(), names.end());
        out += "\nCommands:\n";
        for (const std::string& name : names) {
            const auto it = commandSpecs.find(name);
            out += "  " + name;
            if (maxLen > name.size()) out.append(maxLen - name.size(), ' ');
            out += "  " + (it != commandSpecs.end() ? it->second : "") + "\n";
        }
    }
    out += "\nOptions:\n  -h, --help  Show this help message\n";
    return out;
}

} // namespace stdlib
} // namespace nevaarize
