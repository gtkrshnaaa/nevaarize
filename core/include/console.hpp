/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * console.hpp - Lightweight stdio-backed console streams.
 */

#ifndef NEVAARIZE_CONSOLE_HPP
#define NEVAARIZE_CONSOLE_HPP

#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace nevaarize::console {

struct Endl {};
struct Flush {};

inline constexpr Endl endl{};
inline constexpr Flush flush{};

class Stream {
public:
    explicit Stream(std::FILE* file) : file_(file) {}

    Stream& write(const char* data, size_t length) {
        if (length != 0 && data != nullptr) {
            std::fwrite(data, 1, length, file_);
        }
        return *this;
    }

    Stream& write(const char* data, long length) {
        if (length > 0) {
            std::fwrite(data, 1, static_cast<size_t>(length), file_);
        }
        return *this;
    }

    void flush() { std::fflush(file_); }

    Stream& operator<<(const char* text) {
        if (text == nullptr) return *this;
        return write(text, std::strlen(text));
    }

    Stream& operator<<(char* text) {
        return *this << static_cast<const char*>(text);
    }

    Stream& operator<<(const std::string& text) {
        return write(text.data(), text.size());
    }

    Stream& operator<<(std::string_view text) {
        return write(text.data(), text.size());
    }

    Stream& operator<<(char value) {
        std::fputc(static_cast<unsigned char>(value), file_);
        return *this;
    }

    Stream& operator<<(bool value) {
        return *this << (value ? "1" : "0");
    }

    template <std::integral T>
    requires(!std::same_as<T, bool> && !std::same_as<T, char>)
    Stream& operator<<(T value) {
        char buffer[32];
        auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
        if (result.ec == std::errc()) {
            write(buffer, static_cast<size_t>(result.ptr - buffer));
        }
        return *this;
    }

    template <std::floating_point T>
    Stream& operator<<(T value) {
        char buffer[64];
        auto result = std::to_chars(buffer, buffer + sizeof(buffer), static_cast<double>(value),
                                    std::chars_format::general, 6);
        if (result.ec == std::errc()) {
            write(buffer, static_cast<size_t>(result.ptr - buffer));
        }
        return *this;
    }

    Stream& operator<<(const void* pointer) {
        char buffer[32];
        buffer[0] = '0';
        buffer[1] = 'x';
        uint64_t raw = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pointer));
        auto result = std::to_chars(buffer + 2, buffer + sizeof(buffer), raw, 16);
        if (result.ec == std::errc()) {
            write(buffer, static_cast<size_t>(result.ptr - buffer));
        }
        return *this;
    }

    Stream& operator<<(Endl) {
        std::fputc('\n', file_);
        std::fflush(file_);
        return *this;
    }

    Stream& operator<<(Flush) {
        std::fflush(file_);
        return *this;
    }

private:
    std::FILE* file_;
};

inline Stream out{stdout};
inline Stream err{stderr};

inline bool readLine(std::string& line) {
    line.clear();
    bool readAny = false;
    int ch = 0;
    while ((ch = std::fgetc(stdin)) != EOF) {
        readAny = true;
        if (ch == '\n') return true;
        line.push_back(static_cast<char>(ch));
    }
    return readAny;
}

} // namespace nevaarize::console

#endif // NEVAARIZE_CONSOLE_HPP
