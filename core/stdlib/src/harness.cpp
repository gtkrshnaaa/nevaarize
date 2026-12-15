#include "harness.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace nevaarize {
namespace stdlib {

namespace {

size_t readMaxLineEnv() {
    const char* raw = std::getenv("NEVAARIZE_HARNESS_MAX_LINE_BYTES");
    if (!raw || !*raw) return 16ull * 1024ull * 1024ull;
    char* end = nullptr;
    unsigned long long parsed = std::strtoull(raw, &end, 10);
    if (end == raw || *end != '\0' || parsed == 0) return 16ull * 1024ull * 1024ull;
    return static_cast<size_t>(parsed);
}

} // namespace

HarnessRuntime& HarnessRuntime::instance() {
    static HarnessRuntime runtime;
    return runtime;
}

HarnessRuntime::HarnessRuntime()
    : readPos(0)
    , readLen(0)
    , eofFlag(false)
    , truncatedFlag(false)
    , maxLineBytesLimit(readMaxLineEnv())
    , totalBytesRead(0)
    , totalBytesWritten(0)
    , totalLinesRead(0) {}

size_t HarnessRuntime::maxLineBytes() const {
    return maxLineBytesLimit;
}

bool HarnessRuntime::fillReadBuffer() {
    if (readPos < readLen) return true;
    if (eofFlag) return false;
    while (true) {
        ssize_t got = ::read(STDIN_FILENO, readBuffer, sizeof(readBuffer));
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
            if (line.size() + chunkLen > maxLineBytesLimit) {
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
            // Continue draining until newline or EOF without growing the line.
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
    if (writeAll(STDOUT_FILENO, frame.data(), frame.size()) != 0) return -1;
    totalBytesWritten += static_cast<int64_t>(frame.size());
    return static_cast<int64_t>(frame.size());
}

int64_t HarnessRuntime::writeRaw(const char* data, size_t length) {
    std::lock_guard<std::mutex> lock(writeMutex);
    if (length > 0 && data && writeAll(STDOUT_FILENO, data, length) != 0) return -1;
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

} // namespace stdlib
} // namespace nevaarize
