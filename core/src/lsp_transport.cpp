#include "lsp_transport.hpp"

#include <cerrno>
#include <mutex>
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"
#include <cctype>
#include <cstddef>
#include <string>
#include <unistd.h>

namespace nevaarize {
namespace lsp {
namespace {

constexpr size_t kMaxMessageBytes = 16 * 1024 * 1024;

int readByte(char& out) {
    while (true) {
        ssize_t count = ::read(STDIN_FILENO, &out, 1);
        if (count == 1) return 1;
        if (count == 0) return 0;
        if (errno == EINTR) continue;
        return -1;
    }
}

std::string lowerAscii(std::string value) {
    for (char& ch : value) {
        ch = static_cast<char>(nevaarize::ascii::toLower(static_cast<unsigned char>(ch)));
    }
    return value;
}

std::string trimOws(const std::string& value) {
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && (value[begin] == ' ' || value[begin] == '\t')) ++begin;
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t')) --end;
    return value.substr(begin, end - begin);
}

bool readHeaderLine(std::string& line, bool& sawAnyByte, bool& eof, std::string& error) {
    line.clear();
    while (true) {
        char ch = 0;
        int result = readByte(ch);
        if (result == 0) {
            if (!sawAnyByte) {
                eof = true;
                return false;
            }
            error = "Unexpected end of file while reading LSP headers";
            return false;
        }
        if (result < 0) {
            error = "Failed to read LSP input";
            return false;
        }
        sawAnyByte = true;
        if (ch == '\n') return true;
        if (ch == '\r') continue;
        line.push_back(ch);
        if (line.size() > 4096) {
            error = "LSP header line exceeds 4096 bytes";
            return false;
        }
    }
}

} // namespace

ReadStatus readFramedMessage(std::string& message, std::string& error) {
    error.clear();
    message.clear();
    bool sawAnyByte = false;
    bool eof = false;
    bool hasContentLength = false;
    size_t contentLength = 0;

    while (true) {
        std::string line;
        if (!readHeaderLine(line, sawAnyByte, eof, error)) {
            if (eof) return ReadStatus::EndOfFile;
            return ReadStatus::Error;
        }
        if (line.empty()) break;
        auto colon = line.find(':');
        if (colon == std::string::npos || colon == 0) {
            error = "Malformed LSP header";
            return ReadStatus::Error;
        }
        std::string name = lowerAscii(trimOws(line.substr(0, colon)));
        std::string value = trimOws(line.substr(colon + 1));
        if (name != "content-length") continue;
        if (hasContentLength) {
            error = "Duplicate Content-Length header";
            return ReadStatus::Error;
        }
        if (value.empty()) {
            error = "Empty Content-Length header";
            return ReadStatus::Error;
        }
        size_t parsed = 0;
        for (unsigned char ch : value) {
            if (ch < '0' || ch > '9') {
                error = "Invalid Content-Length header";
                return ReadStatus::Error;
            }
            size_t digit = static_cast<size_t>(ch - '0');
            if (parsed > (kMaxMessageBytes - digit) / 10) {
                error = "LSP message exceeds 16 MiB limit";
                return ReadStatus::Error;
            }
            parsed = parsed * 10 + digit;
        }
        contentLength = parsed;
        hasContentLength = true;
    }
    if (!hasContentLength) {
        error = "Missing Content-Length header";
        return ReadStatus::Error;
    }

    message.assign(contentLength, '\0');
    size_t offset = 0;
    while (offset < contentLength) {
        ssize_t count = ::read(STDIN_FILENO, message.data() + offset, contentLength - offset);
        if (count > 0) {
            offset += static_cast<size_t>(count);
            continue;
        }
        if (count == 0) {
            error = "Unexpected end of file in LSP message body";
            return ReadStatus::Error;
        }
        if (errno == EINTR) continue;
        error = "Failed to read LSP message body";
        return ReadStatus::Error;
    }
    return ReadStatus::Message;
}

bool writeFramedMessage(const std::string& message) {
    static std::mutex writeMutex;
    std::lock_guard<std::mutex> lock(writeMutex);
    std::string frame = "Content-Length: " + nevaarize::formatDecimal(message.size()) + "\r\n\r\n" + message;
    size_t offset = 0;
    while (offset < frame.size()) {
        ssize_t count = ::write(STDOUT_FILENO, frame.data() + offset, frame.size() - offset);
        if (count > 0) {
            offset += static_cast<size_t>(count);
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

} // namespace lsp
} // namespace nevaarize
