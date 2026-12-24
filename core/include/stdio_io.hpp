/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * stdio_io.hpp - Minimal stdio-backed file and formatting helpers.
 */

#ifndef NEVAARIZE_STDIO_IO_HPP
#define NEVAARIZE_STDIO_IO_HPP

#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include "numeric_text.hpp"
#include <unistd.h>
#include <vector>

namespace nevaarize::stdio_io {

inline bool readFile(const std::string& path, std::string& out) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    out.clear();
    struct stat st;
    if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
        static_cast<uint64_t>(st.st_size) <= (1ull << 28)) {
        size_t wanted = static_cast<size_t>(st.st_size);
        out.resize(wanted);
        size_t total = 0;
        while (total < wanted) {
            ssize_t count = ::read(fd, out.data() + total, wanted - total);
            if (count > 0) {
                total += static_cast<size_t>(count);
                continue;
            }
            if (count < 0 && errno == EINTR) continue;
            break;
        }
        out.resize(total);
        bool ok = ::close(fd) == 0;
        return ok;
    }
    char buffer[4096];
    for (;;) {
        ssize_t count = ::read(fd, buffer, sizeof(buffer));
        if (count > 0) {
            out.append(buffer, static_cast<size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        bool ok = count == 0;
        if (::close(fd) != 0) ok = false;
        return ok;
    }
}

inline bool writeFile(const std::string& path, const char* data, size_t size, bool append) {
    int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (append ? O_APPEND : O_TRUNC);
    int fd = ::open(path.c_str(), flags, 0666);
    if (fd < 0) return false;
    size_t written = 0;
    while (written < size) {
        ssize_t count = ::write(fd, data + written, size - written);
        if (count > 0) {
            written += static_cast<size_t>(count);
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        ::close(fd);
        return false;
    }
    bool ok = true;
    if (::close(fd) != 0) ok = false;
    return ok;
}

inline bool writeFile(const std::string& path, const std::string& data, bool append = false) {
    return writeFile(path, data.data(), data.size(), append);
}

inline bool writeFileAtomic(const std::string& path, const char* data, size_t size,
                            unsigned int mode = 0600) {
    if (path.empty()) return false;
    static std::atomic<uint64_t> sequence{1};
    std::string parent = ".";
    size_t slash = path.rfind('/');
    if (slash == 0) parent = "/";
    else if (slash != std::string::npos) parent = path.substr(0, slash);
    std::string tempPath = path + ".tmp." +
        nevaarize::formatDecimal(static_cast<long long>(::getpid())) + "." +
        nevaarize::formatDecimal(sequence.fetch_add(1, std::memory_order_relaxed));
    int fd = ::open(tempPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
                    static_cast<mode_t>(mode));
    if (fd < 0) return false;
    bool ok = true;
    size_t written = 0;
    while (written < size) {
        ssize_t count = ::write(fd, data + written, size - written);
        if (count > 0) {
            written += static_cast<size_t>(count);
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        ok = false;
        break;
    }
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        ::unlink(tempPath.c_str());
        return false;
    }
    if (::rename(tempPath.c_str(), path.c_str()) != 0) {
        ::unlink(tempPath.c_str());
        return false;
    }
    int dirFd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirFd >= 0) {
        ::fsync(dirFd);
        ::close(dirFd);
    }
    return true;
}

inline bool writeFileAtomic(const std::string& path, const std::string& data,
                            unsigned int mode = 0600) {
    return writeFileAtomic(path, data.data(), data.size(), mode);
}

inline bool fileExists(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0;
}

inline std::string formatDoubleGeneral(double value, int precision) {
    return nevaarize::formatDoubleGeneralDecimal(value, precision);
}

inline std::string formatDoubleDefault(double value) {
    return formatDoubleGeneral(value, 6);
}

inline std::string formatDoublePrecision(double value, int precision) {
    return formatDoubleGeneral(value, precision);
}

inline std::string formatDoubleFixed(double value, int precision) {
    return nevaarize::formatDoubleFixedDecimal(value, precision);
}

inline std::string formatDoubleFixed1(double value) {
    return formatDoubleFixed(value, 1);
}

inline std::string formatDoubleFixed20(double value) {
    return formatDoubleFixed(value, 20);
}

inline bool isAsciiWhitespace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f';
}

enum class DoubleParseStatus {
    Ok,
    Invalid,
    OutOfRange
};

inline DoubleParseStatus parseDecimalDouble(std::string_view token, double& value) {
    if (token.empty()) return DoubleParseStatus::Invalid;
    size_t index = 0;
    bool negative = false;
    if (token[index] == '-') {
        negative = true;
        ++index;
        if (index >= token.size()) return DoubleParseStatus::Invalid;
    }
    uint64_t mantissa = 0;
    bool anyNonZero = false;
    bool mantissaOverflow = false;
    int64_t fractionDigits = 0;
    auto consumeDigit = [&](char ch, bool afterDot) {
        if (afterDot) ++fractionDigits;
        if (ch == '0' && mantissa == 0) return;
        if (ch != '0') anyNonZero = true;
        if (mantissa > (UINT64_MAX - 9) / 10) {
            mantissaOverflow = true;
            return;
        }
        mantissa = mantissa * 10 + static_cast<uint64_t>(ch - '0');
    };
    bool digitsBefore = false;
    while (index < token.size() && token[index] >= '0' && token[index] <= '9') {
        digitsBefore = true;
        consumeDigit(token[index], false);
        ++index;
    }
    if (!digitsBefore) return DoubleParseStatus::Invalid;
    if (index < token.size() && token[index] == '.') {
        ++index;
        bool digitsAfter = false;
        while (index < token.size() && token[index] >= '0' && token[index] <= '9') {
            digitsAfter = true;
            consumeDigit(token[index], true);
            ++index;
        }
        if (!digitsAfter) return DoubleParseStatus::Invalid;
    }
    int64_t exponent = 0;
    if (index < token.size() && (token[index] == 'e' || token[index] == 'E')) {
        ++index;
        bool exponentNegative = false;
        if (index < token.size() && (token[index] == '+' || token[index] == '-')) {
            exponentNegative = token[index] == '-';
            ++index;
        }
        if (index >= token.size() || token[index] < '0' || token[index] > '9') {
            return DoubleParseStatus::Invalid;
        }
        int64_t parsedExponent = 0;
        while (index < token.size() && token[index] >= '0' && token[index] <= '9') {
            if (parsedExponent < 1000000) {
                parsedExponent = parsedExponent * 10 + (token[index] - '0');
                if (parsedExponent > 1000000) parsedExponent = 1000000;
            }
            ++index;
        }
        exponent = exponentNegative ? -parsedExponent : parsedExponent;
    }
    if (index != token.size()) return DoubleParseStatus::Invalid;
    if (!anyNonZero) {
        value = negative ? -0.0 : 0.0;
        return DoubleParseStatus::Ok;
    }
    if (!mantissaOverflow) {
        int64_t decimalExponent = exponent - fractionDigits;
        while (mantissa != 0 && mantissa % 10 == 0) {
            mantissa /= 10;
            ++decimalExponent;
        }
        if (mantissa <= (1ULL << 53) && decimalExponent >= -22 && decimalExponent <= 22) {
            static constexpr double kPow10[23] = {
                1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
            };
            double result = static_cast<double>(mantissa);
            if (decimalExponent >= 0) {
                result *= kPow10[decimalExponent];
            } else {
                result /= kPow10[-decimalExponent];
            }
            value = negative ? -result : result;
            return DoubleParseStatus::Ok;
        }
    }
    double parsed = 0.0;
    bool outOfRange = false;
    if (!parseDoubleDecimal(token, parsed, outOfRange)) {
        return outOfRange ? DoubleParseStatus::OutOfRange : DoubleParseStatus::Invalid;
    }
    if (std::isinf(parsed)) return DoubleParseStatus::OutOfRange;
    if (parsed == 0.0 && anyNonZero) return DoubleParseStatus::OutOfRange;
    value = parsed;
    return DoubleParseStatus::Ok;
}

inline bool parseDoubleStrict(std::string_view text, double& value) {
    double parsed = 0.0;
    bool outOfRange = false;
    if (!parseDoubleDecimal(text, parsed, outOfRange) || outOfRange) {
        return false;
    }
    value = parsed;
    return true;
}

inline std::string formatHex64(uint64_t value) {
    static constexpr char kHex[] = "0123456789abcdef";
    char buffer[32];
    size_t cursor = sizeof(buffer);
    do {
        buffer[--cursor] = kHex[value & 0xFu];
        value >>= 4;
    } while (value != 0);
    buffer[--cursor] = 'x';
    buffer[--cursor] = '0';
    return std::string(buffer + cursor, sizeof(buffer) - cursor);
}

inline std::vector<std::string_view> whitespaceTokens(std::string_view text) {
    std::vector<std::string_view> tokens;
    size_t index = 0;
    while (index < text.size()) {
        while (index < text.size() && isAsciiWhitespace(text[index])) ++index;
        if (index >= text.size()) break;
        size_t start = index;
        while (index < text.size() && !isAsciiWhitespace(text[index])) ++index;
        tokens.push_back(text.substr(start, index - start));
    }
    return tokens;
}

template <typename Fn>
inline void forEachLine(std::string_view content, Fn&& fn) {
    size_t start = 0;
    while (start < content.size()) {
        size_t end = content.find('\n', start);
        if (end == std::string_view::npos) {
            fn(content.substr(start));
            return;
        }
        fn(content.substr(start, end - start));
        start = end + 1;
    }
}

} // namespace nevaarize::stdio_io

#endif // NEVAARIZE_STDIO_IO_HPP
