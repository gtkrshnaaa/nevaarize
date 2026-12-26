#ifndef NEVAARIZE_STDLIB_HARNESS_HPP
#define NEVAARIZE_STDLIB_HARNESS_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nevaarize {
namespace stdlib {

constexpr uint32_t CAP_FS_READ = 1u;
constexpr uint32_t CAP_FS_WRITE = 2u;
constexpr uint32_t CAP_NET = 4u;
constexpr uint32_t CAP_ENV = 8u;

struct WorkerResult {
    int exitCode = -1;
    bool timedOut = false;
    std::string stdoutText;
    std::string stderrText;
};

// Native transport, capability, session, job, and worker isolation runtime
// for the headless JSON harness.
class HarnessRuntime {
public:
    static HarnessRuntime& instance();

    bool readLine(std::string& line);
    int tryReadLineDirect(const char*& data, size_t& length);
    bool eof() const;
    bool lastLineTruncated() const;
    int64_t writeLine(const char* data, size_t length);
    int64_t writeRaw(const char* data, size_t length);
    int64_t flushStreams();
    int64_t logLine(const char* data, size_t length);
    int64_t logEvent(const std::string& level, const std::string& message,
                     const std::string& fieldsJson);
    int64_t metricAdd(const std::string& name, int64_t delta);
    int64_t metricSet(const std::string& name, int64_t value);
    int64_t metricGet(const std::string& name) const;
    std::string metricRender() const;
    int64_t metricReset();
    std::string traceStart(const std::string& name);
    int64_t traceEnd(const std::string& spanId, const std::string& status);
    int64_t traceParent(const std::string& header);
    std::string traceCurrent() const;
    std::string traceRender() const;
    int64_t traceReset();
    int64_t bytesRead() const;
    int64_t bytesWritten() const;
    int64_t linesRead() const;
    int64_t resetMetrics();
    size_t maxLineBytes() const;

    int64_t listenUnix(const std::string& path);
    int64_t acceptUnix();
    int64_t closeUnix();

    std::string env(const std::string& name) const;
    int64_t setCapabilities(int64_t mask);
    int64_t capabilities() const;
    bool hasCapability(uint32_t bit) const;

    int64_t jobOpen(const std::string& jobId);
    int64_t jobClose(const std::string& jobId);
    int64_t jobCancel(const std::string& jobId);
    int64_t jobIsCancelled(const std::string& jobId) const;
    int64_t jobActiveCount() const;
    int64_t setMaxJobs(int64_t maxJobs);
    int64_t sessionOpen(const std::string& sessionId);
    int64_t sessionClose(const std::string& sessionId);
    int64_t sessionExists(const std::string& sessionId) const;
    int64_t sessionCount() const;
    bool readCapabilityEnv(uint32_t& mask) const;

    WorkerResult runWorker(const std::string& scriptPath, const std::string& input, int64_t timeoutMs);

private:
    HarnessRuntime();
    bool fillReadBuffer();
    int writeAll(int fd, const char* data, size_t length);

    mutable std::mutex readMutex;
    mutable std::mutex writeMutex;
    char readBuffer[65536];
    size_t readPos;
    size_t readLen;
    int inputFd;
    int outputFd;
    bool eofFlag;
    bool truncatedFlag;
    bool lineLimitEnv;
    int64_t totalBytesRead;
    int64_t totalBytesWritten;
    int64_t totalLinesRead;

    std::mutex unixMutex;
    int listenFd;
    int clientFd;
    std::string unixPath;

    std::atomic<uint32_t> capabilityMask;

    mutable std::mutex metricMutex;
    mutable std::unordered_map<std::string, int64_t> metricValues;

    struct TraceSpan {
        uint64_t seq = 0;
        std::string traceId;
        std::string spanId;
        std::string parentSpanId;
        std::string name;
        int64_t startNs = 0;
        int64_t endNs = 0;
        std::string status;
    };
    mutable std::mutex traceMutex;
    std::vector<TraceSpan> traceSpans;
    std::string traceContextId;
    std::string traceContextSpanId;
    uint64_t traceSeq = 1;

    mutable std::mutex jobMutex;
    std::unordered_map<std::string, bool> activeJobs;
    std::unordered_map<std::string, bool> cancelledJobs;
    std::unordered_set<std::string> sessions;
    size_t maxConcurrentJobs;
    bool maxJobsOverridden = false;
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_HARNESS_HPP
