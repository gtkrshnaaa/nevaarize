#ifndef NEVAARIZE_STDLIB_HARNESS_HPP
#define NEVAARIZE_STDLIB_HARNESS_HPP

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace nevaarize {
namespace stdlib {

// Native transport primitives for the headless JSON harness runtime.
// stdout is reserved for protocol frames; diagnostics go to stderr.
class HarnessRuntime {
public:
    static HarnessRuntime& instance();

    bool readLine(std::string& line);
    bool eof() const;
    bool lastLineTruncated() const;
    int64_t writeLine(const char* data, size_t length);
    int64_t writeRaw(const char* data, size_t length);
    int64_t flushStreams();
    int64_t logLine(const char* data, size_t length);
    int64_t bytesRead() const;
    int64_t bytesWritten() const;
    int64_t linesRead() const;
    int64_t resetMetrics();
    size_t maxLineBytes() const;

private:
    HarnessRuntime();
    bool fillReadBuffer();
    int writeAll(int fd, const char* data, size_t length);

    mutable std::mutex readMutex;
    mutable std::mutex writeMutex;
    char readBuffer[65536];
    size_t readPos;
    size_t readLen;
    bool eofFlag;
    bool truncatedFlag;
    size_t maxLineBytesLimit;
    int64_t totalBytesRead;
    int64_t totalBytesWritten;
    int64_t totalLinesRead;
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_HARNESS_HPP
