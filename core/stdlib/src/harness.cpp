#include "harness.hpp"
#include "code_layout.hpp"
#include "memory_trim.hpp"
#include "process_sandbox.hpp"
#include "sandbox_linux.hpp"
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"
#include "stdio_io.hpp"
#include "runtime_policy.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace nevaarize {
namespace stdlib {

namespace {

int createTempDescriptor(char* pathBuffer, size_t pathSize, const char* prefix) {
    static std::atomic<uint64_t> counter{1};
    for (int attempt = 0; attempt < 128; ++attempt) {
        uint64_t serial = counter.fetch_add(1, std::memory_order_relaxed);
        std::string path = std::string(prefix) +
            nevaarize::formatDecimal(static_cast<long long>(::getpid())) + "_" +
            nevaarize::formatDecimal(static_cast<unsigned long long>(serial));
        if (path.size() + 1 > pathSize) return -1;
        int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) {
            std::memcpy(pathBuffer, path.c_str(), path.size() + 1);
            return fd;
        }
        if (errno != EEXIST) return -1;
    }
    return -1;
}

}


namespace {

std::string readTempFile(const std::string& path) {
    std::string content;
    if (!nevaarize::stdio_io::readFile(path, content)) return "";
    return content;
}

std::string jsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    const char* hex = "0123456789abcdef";
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[(ch >> 4) & 0xF]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

bool normalizeLogLevel(const std::string& input, std::string& level, int& rank) {
    std::string lowered;
    lowered.reserve(input.size());
    for (char ch : input) {
        lowered.push_back(static_cast<char>(nevaarize::ascii::toLower(static_cast<unsigned char>(ch))));
    }
    if (lowered == "debug") { level = "debug"; rank = 0; return true; }
    if (lowered == "info") { level = "info"; rank = 1; return true; }
    if (lowered == "warn" || lowered == "warning") { level = "warn"; rank = 2; return true; }
    if (lowered == "error") { level = "error"; rank = 3; return true; }
    return false;
}

int configuredLogRank() {
    const char* raw = std::getenv("NEVAARIZE_LOG_LEVEL");
    std::string ignored;
    int rank = 1;
    if (raw && *raw && !normalizeLogLevel(raw, ignored, rank)) return 1;
    return rank;
}

bool validMetricName(const std::string& name) {
    if (name.empty() || name.size() > 200) return false;
    auto isAlpha = [](unsigned char ch) {
        return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
    };
    auto isDigit = [](unsigned char ch) { return ch >= '0' && ch <= '9'; };
    unsigned char first = static_cast<unsigned char>(name[0]);
    if (!isAlpha(first) && first != '_' && first != ':') return false;
    for (size_t i = 1; i < name.size(); ++i) {
        unsigned char ch = static_cast<unsigned char>(name[i]);
        if (!isAlpha(ch) && !isDigit(ch) && ch != '_' && ch != ':') return false;
    }
    return true;
}

} // namespace

NEVAARIZE_HOT_CODE HarnessRuntime& HarnessRuntime::instance() {
    static HarnessRuntime runtime;
    return runtime;
}

NEVAARIZE_HOT_CODE HarnessRuntime::HarnessRuntime()
    : readPos(0)
    , readLen(0)
    , inputFd(STDIN_FILENO)
    , outputFd(STDOUT_FILENO)
    , eofFlag(false)
    , truncatedFlag(false)
    , lineLimitEnv(std::getenv("NEVAARIZE_HARNESS_MAX_LINE_BYTES") != nullptr)
    , totalBytesRead(0)
    , totalBytesWritten(0)
    , totalLinesRead(0)
    , listenFd(-1)
    , clientFd(-1)
    , capabilityMask(0xFu)
    , maxConcurrentJobs(0)
    , maxJobsOverridden(false) {
    uint32_t inheritedMask = 0xFu;
    if (readCapabilityEnv(inheritedMask)) {
        capabilityMask.store(inheritedMask & 0xFu);
    }
}

NEVAARIZE_HOT_CODE bool HarnessRuntime::readCapabilityEnv(uint32_t& mask) const {
    const char* raw = std::getenv("NEVAARIZE_CAPABILITY_MASK");
    if (!raw || !*raw) return false;
    int64_t parsed = 0;
    if (!nevaarize::parseSignedDecimal(raw, parsed)) return false;
    if (parsed < 0) parsed = 0;
    mask = static_cast<uint32_t>(parsed) & 0xFu;
    return true;
}

size_t HarnessRuntime::maxLineBytes() const {
    return nevaarize::harnessMaxLineBytesLimit();
}

NEVAARIZE_HOT_CODE bool HarnessRuntime::fillReadBuffer() {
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

NEVAARIZE_HOT_CODE NEVAARIZE_HOT_CODE int HarnessRuntime::tryReadLineDirect(const char*& data, size_t& length) {
    std::lock_guard<std::mutex> lock(readMutex);
    if (readPos >= readLen) {
        if (!fillReadBuffer()) {
            return -1;
        }
    }
    const char* start = readBuffer + readPos;
    size_t available = readLen - readPos;
    const void* newlinePtr = std::memchr(start, '\n', available);
    if (!newlinePtr || lineLimitEnv) return 0;
    size_t chunkLen = static_cast<size_t>(static_cast<const char*>(newlinePtr) - start);
    readPos += chunkLen + 1;
    truncatedFlag = false;
    if (chunkLen > 0 && start[chunkLen - 1] == '\r') --chunkLen;
    totalLinesRead++;
    data = start;
    length = chunkLen;
    return 1;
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
            if (!lineLimitEnv && line.size() + chunkLen <= 65536) {
                line.append(start, chunkLen);
            } else {
                size_t maxLineBytes = nevaarize::harnessMaxLineBytesLimit();
                if (maxLineBytes != 0 && line.size() + chunkLen > maxLineBytes) {
                    size_t canTake = maxLineBytes > line.size()
                        ? maxLineBytes - line.size()
                        : 0;
                    line.append(start, canTake);
                    truncatedFlag = true;
                } else {
                    line.append(start, chunkLen);
                }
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

NEVAARIZE_HOT_CODE int HarnessRuntime::writeAll(int fd, const char* data, size_t length) {
    size_t written = 0;
    while (written < length) {
        ssize_t n = ::write(fd, data + written, length - written);
        if (n > 0) {
            written += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd pfd{fd, POLLOUT, 0};
            int ready = ::poll(&pfd, 1, -1);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

NEVAARIZE_HOT_CODE int64_t HarnessRuntime::writeLine(const char* data, size_t length) {
    std::lock_guard<std::mutex> lock(writeMutex);
    if (length <= 4095) {
        char frame[4096];
        if (data && length > 0) std::memcpy(frame, data, length);
        frame[length] = '\n';
        if (writeAll(outputFd, frame, length + 1) != 0) return -1;
        totalBytesWritten += static_cast<int64_t>(length + 1);
        if (totalLinesRead >= 2) nevaarize::jit_gc_prefault_working_pages();
        if (totalLinesRead >= 16 && (totalLinesRead % 8 == 0)) nevaarize::jit_gc_request_reclaim_if_needed();
        return static_cast<int64_t>(length + 1);
    }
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

int64_t HarnessRuntime::logEvent(const std::string& level, const std::string& message,
                                 const std::string& fieldsJson) {
    std::string normalized;
    int rank = 0;
    if (!normalizeLogLevel(level, normalized, rank)) return -1;
    if (rank < configuredLogRank()) return 0;
    std::string fields = fieldsJson.empty() ? "{}" : fieldsJson;
    if (fields.size() < 2 || fields.front() != '{' || fields.back() != '}') return -1;
    int64_t timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::string line = "{\"ts\":" + nevaarize::formatDecimal(timestampMs) +
        ",\"level\":\"" + normalized +
        "\",\"message\":\"" + jsonEscape(message) +
        "\",\"fields\":" + fields + "}";
    return logLine(line.data(), line.size());
}

int64_t HarnessRuntime::metricAdd(const std::string& name, int64_t delta) {
    if (!validMetricName(name)) return -1;
    std::lock_guard<std::mutex> lock(metricMutex);
    int64_t& value = metricValues[name];
    value += delta;
    return value;
}

int64_t HarnessRuntime::metricSet(const std::string& name, int64_t value) {
    if (!validMetricName(name)) return -1;
    std::lock_guard<std::mutex> lock(metricMutex);
    metricValues[name] = value;
    return value;
}

int64_t HarnessRuntime::metricGet(const std::string& name) const {
    if (!validMetricName(name)) return -1;
    std::lock_guard<std::mutex> lock(metricMutex);
    auto it = metricValues.find(name);
    return it == metricValues.end() ? 0 : it->second;
}

std::string HarnessRuntime::metricRender() const {
    std::lock_guard<std::mutex> lock(metricMutex);
    std::vector<std::string> keys;
    keys.reserve(metricValues.size());
    for (const auto& [name, value] : metricValues) {
        (void)value;
        keys.push_back(name);
    }
    std::sort(keys.begin(), keys.end());
    std::string output;
    for (const std::string& name : keys) {
        output += name;
        output.push_back(' ');
        output += nevaarize::formatDecimal(metricValues.at(name));
        output.push_back('\n');
    }
    return output;
}

int64_t HarnessRuntime::metricReset() {
    std::lock_guard<std::mutex> lock(metricMutex);
    int64_t cleared = static_cast<int64_t>(metricValues.size());
    metricValues.clear();
    return cleared;
}

namespace {

bool traceHex(const std::string& value, size_t expected) {
    if (value.size() != expected) return false;
    bool nonzero = false;
    for (char ch : value) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
        if (ch != '0') nonzero = true;
    }
    return nonzero;
}

std::string traceJsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    const char* hex = "0123456789abcdef";
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[ch >> 4]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
        }
    }
    return out;
}

int64_t traceMonotonicNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

std::string HarnessRuntime::traceStart(const std::string& name) {
    if (name.empty() || name.size() > 128 || name.find('\0') != std::string::npos) return "";
    std::lock_guard<std::mutex> lock(traceMutex);
    if (traceContextId.empty()) {
        traceContextId = hexEncode(cryptoRandomBytes(16));
        traceContextSpanId.clear();
    }
    std::string parent = traceContextSpanId;
    std::string spanId = hexEncode(cryptoRandomBytes(8)).substr(0, 16);
    if (traceSpans.size() >= 256) traceSpans.erase(traceSpans.begin());
    TraceSpan span;
    span.seq = traceSeq++;
    span.traceId = traceContextId;
    span.spanId = spanId;
    span.parentSpanId = parent;
    span.name = name;
    span.startNs = traceMonotonicNs();
    traceSpans.push_back(span);
    traceContextSpanId = spanId;
    return spanId;
}

int64_t HarnessRuntime::traceEnd(const std::string& spanId, const std::string& status) {
    if (spanId.size() != 16 || spanId.find('\0') != std::string::npos) return 0;
    std::lock_guard<std::mutex> lock(traceMutex);
    for (auto it = traceSpans.rbegin(); it != traceSpans.rend(); ++it) {
        if (it->spanId != spanId || it->endNs != 0) continue;
        it->endNs = traceMonotonicNs();
        it->status = status.size() > 32 ? status.substr(0, 32) : status;
        return 1;
    }
    return 0;
}

int64_t HarnessRuntime::traceParent(const std::string& header) {
    if (header.size() != 55 || header[2] != '-' || header[35] != '-' || header[52] != '-') {
        return 0;
    }
    if (header.compare(0, 2, "00") != 0) return 0;
    std::string traceId = header.substr(3, 32);
    std::string spanId = header.substr(36, 16);
    std::string flags = header.substr(53, 2);
    if (!traceHex(traceId, 32) || !traceHex(spanId, 16) ||
        (flags != "00" && flags != "01")) return 0;
    std::lock_guard<std::mutex> lock(traceMutex);
    traceContextId = traceId;
    traceContextSpanId = spanId;
    return 1;
}

std::string HarnessRuntime::traceCurrent() const {
    std::lock_guard<std::mutex> lock(traceMutex);
    if (traceContextId.size() != 32 || traceContextSpanId.size() != 16) return "";
    return "00-" + traceContextId + "-" + traceContextSpanId + "-01";
}

std::string HarnessRuntime::traceRender() const {
    std::lock_guard<std::mutex> lock(traceMutex);
    std::string out = "{\"traceId\":\"" + traceContextId + "\",\"spanId\":\"" +
        traceContextSpanId + "\",\"spans\":[";
    for (size_t i = 0; i < traceSpans.size(); ++i) {
        const TraceSpan& span = traceSpans[i];
        if (i > 0) out += ",";
        int64_t duration = span.endNs == 0 ? 0 : span.endNs - span.startNs;
        out += "{\"seq\":" + nevaarize::formatDecimal(static_cast<int64_t>(span.seq)) +
            ",\"traceId\":\"" + span.traceId + "\",\"spanId\":\"" + span.spanId +
            "\",\"parentSpanId\":\"" + span.parentSpanId +
            "\",\"name\":\"" + traceJsonEscape(span.name) +
            "\",\"startNs\":" + nevaarize::formatDecimal(span.startNs) +
            ",\"endNs\":" + nevaarize::formatDecimal(span.endNs) +
            ",\"durationNs\":" + nevaarize::formatDecimal(duration) +
            ",\"status\":\"" + traceJsonEscape(span.status) + "\"}";
    }
    out += "]}";
    return out;
}

int64_t HarnessRuntime::traceReset() {
    std::lock_guard<std::mutex> lock(traceMutex);
    int64_t cleared = static_cast<int64_t>(traceSpans.size());
    traceSpans.clear();
    traceContextId.clear();
    traceContextSpanId.clear();
    traceSeq = 1;
    return cleared;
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
    uint32_t requested = mask < 0 ? 0u : static_cast<uint32_t>(mask & 0xF);
    uint32_t current = capabilityMask.load(std::memory_order_acquire);
    while (true) {
        uint32_t next = current & requested;
        if (capabilityMask.compare_exchange_weak(
                current, next, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return static_cast<int64_t>(next);
        }
    }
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
    size_t jobLimit = maxJobsOverridden
        ? maxConcurrentJobs : nevaarize::harnessMaxJobsLimit();
    if (jobLimit != 0 && activeJobs.size() >= jobLimit) return 0;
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
    maxJobsOverridden = true;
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
    if (!hasCapability(CAP_FS_READ)) {
        result.exitCode = -1;
        return result;
    }
    if (scriptPath.empty() || timeoutMs <= 0) {
        result.exitCode = -1;
        return result;
    }
    char inTemplate[128] = {};
    char outTemplate[128] = {};
    char errTemplate[128] = {};
    int inFd = createTempDescriptor(inTemplate, sizeof(inTemplate), "/tmp/nva_worker_in_");
    int outFd = createTempDescriptor(outTemplate, sizeof(outTemplate), "/tmp/nva_worker_out_");
    int errFd = createTempDescriptor(errTemplate, sizeof(errTemplate), "/tmp/nva_worker_err_");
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

    uint32_t effectiveMask = capabilityMask.load() & 0xFu;
    std::vector<std::string> envStorage;
    std::vector<char*> envp;
    nevaarize::process_sandbox::buildScrubbedEnvironment(
        {}, nevaarize::process_sandbox::capabilityMaskString(effectiveMask),
        envStorage, envp);
    std::string argv0 = "nevaarize";
    std::string sandboxInput = scriptPath;
    if (!sandboxInput.empty() && sandboxInput[0] != '/') {
        char cwdBuffer[4096];
        if (::getcwd(cwdBuffer, sizeof(cwdBuffer))) {
            sandboxInput = std::string(cwdBuffer) + "/" + sandboxInput;
        }
    }
    bool sandboxed = nevaarize::process_sandbox::sandboxRequestedByEnv();
    std::string scriptArg = sandboxed ? sandboxInput : scriptPath;
    std::string sandboxCgroup;
    std::string sandboxRoot;
    if (sandboxed) {
        if (!nevaarize::process_sandbox::prepareSandboxCgroup(0, sandboxCgroup) ||
            !nevaarize::process_sandbox::prepareSandboxRoot(0, sandboxRoot)) {
            nevaarize::process_sandbox::cleanupSandboxCgroup(sandboxCgroup);
            nevaarize::process_sandbox::cleanupSandboxRoot(sandboxRoot);
            ::unlink(inTemplate); ::unlink(outTemplate); ::unlink(errTemplate);
            result.exitCode = -1;
            return result;
        }
    }
    std::vector<char*> argv;
    argv.reserve(3);
    argv.push_back(argv0.data());
    argv.push_back(scriptArg.data());
    argv.push_back(nullptr);

    pid_t pid = ::_Fork();
    if (pid == 0) {
        ::setpgid(0, 0);
        if (::dup2(inFd, STDIN_FILENO) < 0) ::_exit(126);
        if (::dup2(outFd, STDOUT_FILENO) < 0) ::_exit(126);
        if (::dup2(errFd, STDERR_FILENO) < 0) ::_exit(126);
        ::close(inFd);
        ::close(outFd);
        ::close(errFd);
        uint64_t seconds = static_cast<uint64_t>((timeoutMs + 999) / 1000);
        if (seconds < 1) seconds = 1;
        nevaarize::process_sandbox::applyChildHardening(
            seconds,
            nevaarize::workerMemoryLimitBytes(),
            nevaarize::workerNoFileLimit(),
            nevaarize::workerFileSizeLimit(),
            nevaarize::workerProcessLimit());
        nevaarize::process_sandbox::closeExtraFileDescriptors();
        if (sandboxed) {
            nevaarize::process_sandbox::runSandboxedChild(
                "/proc/self/exe", argv.data(), envp.data(), std::string(), sandboxRoot,
                sandboxInput);
        }
        ::execve("/proc/self/exe", argv.data(), envp.data());
        ::_exit(127);
    }
    ::close(inFd);
    ::close(outFd);
    ::close(errFd);
    if (pid > 0) {
        ::setpgid(pid, pid);
        if (sandboxed &&
            !nevaarize::process_sandbox::attachSandboxCgroup(sandboxCgroup, pid)) {
            ::kill(-pid, SIGKILL);
            ::waitpid(pid, nullptr, 0);
            nevaarize::process_sandbox::cleanupSandboxCgroup(sandboxCgroup);
            nevaarize::process_sandbox::cleanupSandboxRoot(sandboxRoot);
            ::unlink(inTemplate); ::unlink(outTemplate); ::unlink(errTemplate);
            result.exitCode = -1;
            return result;
        }
    }

    if (pid < 0) {
        nevaarize::process_sandbox::cleanupSandboxCgroup(sandboxCgroup);
        nevaarize::process_sandbox::cleanupSandboxRoot(sandboxRoot);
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
            if (::kill(-pid, SIGKILL) != 0) {
                ::kill(pid, SIGKILL);
            }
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
    nevaarize::process_sandbox::cleanupSandboxCgroup(sandboxCgroup);
    nevaarize::process_sandbox::cleanupSandboxRoot(sandboxRoot);
    ::unlink(inTemplate);
    ::unlink(outTemplate);
    ::unlink(errTemplate);
    return result;
}

} // namespace stdlib
} // namespace nevaarize
