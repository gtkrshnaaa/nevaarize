/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * stdio_io.hpp - Minimal stdio-backed file and formatting helpers.
 */

#ifndef NEVAARIZE_STDIO_IO_HPP
#define NEVAARIZE_STDIO_IO_HPP

#include <charconv>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

namespace nevaarize::stdio_io {

inline bool readFile(const std::string& path, std::string& out) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    out.clear();
    char buffer[8192];
    for (;;) {
        size_t count = std::fread(buffer, 1, sizeof(buffer), file);
        if (count != 0) out.append(buffer, count);
        if (count < sizeof(buffer)) {
            bool ok = std::ferror(file) == 0;
            std::fclose(file);
            return ok;
        }
    }
}

inline bool writeFile(const std::string& path, const char* data, size_t size, bool append) {
    std::FILE* file = std::fopen(path.c_str(), append ? "ab" : "wb");
    if (!file) return false;
    size_t written = size == 0 ? 0 : std::fwrite(data, 1, size, file);
    bool ok = written == size;
    if (std::fclose(file) != 0) ok = false;
    return ok;
}

inline bool writeFile(const std::string& path, const std::string& data, bool append = false) {
    return writeFile(path, data.data(), data.size(), append);
}

inline bool fileExists(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    std::fclose(file);
    return true;
}

inline std::string formatTm(const std::tm& tmValue, const char* format) {
    if (!format || *format == '\0') return "";
    size_t capacity = 256;
    for (int attempt = 0; attempt < 8; ++attempt) {
        std::string buffer(capacity, '\0');
        size_t length = std::strftime(buffer.data(), buffer.size(), format, &tmValue);
        if (length != 0) {
            buffer.resize(length);
            return buffer;
        }
        capacity *= 2;
    }
    return "";
}

inline std::string formatDoubleGeneral(double value, int precision) {
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value,
                                std::chars_format::general, precision);
    if (result.ec != std::errc()) return "";
    return std::string(buffer, static_cast<size_t>(result.ptr - buffer));
}

inline std::string formatDoubleDefault(double value) {
    return formatDoubleGeneral(value, 6);
}

inline std::string formatDoublePrecision(double value, int precision) {
    return formatDoubleGeneral(value, precision);
}

inline std::string formatDoubleFixed(double value, int precision) {
    char buffer[512];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value,
                                std::chars_format::fixed, precision);
    if (result.ec != std::errc()) return "";
    return std::string(buffer, static_cast<size_t>(result.ptr - buffer));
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

inline bool parseDoubleStrict(std::string_view text, double& value) {
    size_t index = 0;
    while (index < text.size() && isAsciiWhitespace(text[index])) ++index;
    if (index >= text.size()) return false;
    if (text[index] == '+') {
        ++index;
        if (index >= text.size() || text[index] == '+' || text[index] == '-') return false;
    }
    std::string_view slice = text.substr(index);
    auto result = std::from_chars(slice.data(), slice.data() + slice.size(), value,
                                  std::chars_format::general);
    if (result.ec != std::errc() || result.ptr != slice.data() + slice.size()) return false;
    return true;
}

inline std::string formatHex64(uint64_t value) {
    char buffer[32];
    buffer[0] = '0';
    buffer[1] = 'x';
    auto result = std::to_chars(buffer + 2, buffer + sizeof(buffer), value, 16);
    if (result.ec != std::errc()) return "0x0";
    return std::string(buffer, static_cast<size_t>(result.ptr - buffer));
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
