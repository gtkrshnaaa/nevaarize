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
#include <cstring>
#include <cerrno>
#include <poll.h>
#include <unistd.h>
#include <string>
#include "numeric_text.hpp"
#include <string_view>
#include <type_traits>

namespace nevaarize::console {

struct Endl {};
struct Flush {};

inline constexpr Endl endl{};
inline constexpr Flush flush{};

class Stream {
public:
    explicit Stream(int fd) : fd_(fd) {}

    Stream& write(const char* data, size_t length) {
        if (length != 0 && data != nullptr) {
            size_t offset = 0;
            while (offset < length) {
                ssize_t written = ::write(fd_, data + offset, length - offset);
                if (written > 0) {
                    offset += static_cast<size_t>(written);
                    continue;
                }
                if (written < 0 && errno == EINTR) continue;
                if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    pollfd pfd{fd_, POLLOUT, 0};
                    int ready = ::poll(&pfd, 1, -1);
                    if (ready < 0 && errno == EINTR) continue;
                    if (ready < 0) break;
                    continue;
                }
                break;
            }
        }
        return *this;
    }

    void flush() {}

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
        return write(&value, 1);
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
        std::string formatted = nevaarize::formatDoubleGeneralDecimal(
            static_cast<double>(value), 6);
        if (!formatted.empty()) write(formatted.data(), formatted.size());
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
        write("\n", 1);
        return *this;
    }

    Stream& operator<<(Flush) {
        flush();
        return *this;
    }

private:
    int fd_;
};

inline Stream out{1};
inline Stream err{2};

inline bool readLine(std::string& line) {
    line.clear();
    bool readAny = false;
    thread_local char buffer[4096];
    thread_local size_t pos = 0;
    thread_local size_t len = 0;
    for (;;) {
        if (pos >= len) {
            ssize_t count = ::read(0, buffer, sizeof(buffer));
            if (count < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (count == 0) break;
            pos = 0;
            len = static_cast<size_t>(count);
        }
        readAny = true;
        char ch = buffer[pos++];
        if (ch == '\n') return true;
        line.push_back(ch);
    }
    return readAny;
}

} // namespace nevaarize::console

#endif // NEVAARIZE_CONSOLE_HPP
