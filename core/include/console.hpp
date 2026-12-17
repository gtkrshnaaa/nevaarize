/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * console.hpp - Lightweight stdio-backed console streams.
 */

#ifndef NEVAARIZE_CONSOLE_HPP
#define NEVAARIZE_CONSOLE_HPP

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
        size_t cursor = sizeof(buffer);
        bool negative = false;
        uint64_t magnitude = 0;
        if constexpr (std::is_signed_v<T>) {
            negative = value < 0;
            magnitude = negative ? static_cast<uint64_t>(-(value + 1)) + 1 :
                                   static_cast<uint64_t>(value);
        } else {
            magnitude = static_cast<uint64_t>(value);
        }
        do {
            buffer[--cursor] = static_cast<char>('0' + magnitude % 10);
            magnitude /= 10;
        } while (magnitude != 0);
        if (negative) buffer[--cursor] = '-';
        write(buffer + cursor, sizeof(buffer) - cursor);
        return *this;
    }

    template <std::floating_point T>
    Stream& operator<<(T value) {
        char buffer[64];
        int length = 0;
        if constexpr (std::same_as<T, long double>) {
            length = std::snprintf(buffer, sizeof(buffer), "%Lg", value);
        } else {
            length = std::snprintf(buffer, sizeof(buffer), "%g", static_cast<double>(value));
        }
        if (length > 0) {
            write(buffer, static_cast<size_t>(length < static_cast<int>(sizeof(buffer))
                ? length : static_cast<int>(sizeof(buffer)) - 1));
        }
        return *this;
    }

    Stream& operator<<(const void* pointer) {
        static constexpr char kHex[] = "0123456789abcdef";
        char buffer[32];
        size_t cursor = sizeof(buffer);
        uint64_t raw = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pointer));
        do {
            buffer[--cursor] = kHex[raw & 0xFu];
            raw >>= 4;
        } while (raw != 0);
        buffer[--cursor] = 'x';
        buffer[--cursor] = '0';
        write(buffer + cursor, sizeof(buffer) - cursor);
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
