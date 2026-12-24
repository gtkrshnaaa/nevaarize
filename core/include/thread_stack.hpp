#ifndef NEVAARIZE_THREAD_STACK_HPP
#define NEVAARIZE_THREAD_STACK_HPP

#include <cstdint>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <sys/resource.h>
#include <algorithm>
#include <cstddef>

namespace nevaarize {

extern "C" uintptr_t nva_main_stack_frame __attribute__((weak));

inline bool queryCurrentThreadStack(void*& stackAddr, size_t& stackSize) {
#if defined(__linux__)
    volatile char probe = 0;
    uintptr_t sp = reinterpret_cast<uintptr_t>(const_cast<char*>(&probe));
    uintptr_t mainFrame = nva_main_stack_frame;
    if (mainFrame != 0 && sp <= mainFrame && mainFrame - sp < (1u << 20)) {
        struct rlimit stackLimit;
        if (::getrlimit(RLIMIT_STACK, &stackLimit) == 0 &&
            stackLimit.rlim_cur != RLIM_INFINITY && stackLimit.rlim_cur > 0) {
            size_t extent = static_cast<size_t>(stackLimit.rlim_cur);
            uintptr_t low = mainFrame > extent ? mainFrame - extent : 0;
            stackAddr = reinterpret_cast<void*>(low);
            stackSize = extent;
            return true;
        }
    }
    int fd = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buffer[8192];
    size_t used = 0;
    bool found = false;
    uintptr_t foundStart = 0;
    uintptr_t foundEnd = 0;
    for (;;) {
        ssize_t got = ::read(fd, buffer + used, sizeof(buffer) - 1 - used);
        if (got < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (got == 0) {
            buffer[used] = '\0';
            size_t lineStart = 0;
            while (lineStart < used) {
                size_t lineEnd = lineStart;
                while (lineEnd < used && buffer[lineEnd] != '\n' && buffer[lineEnd] != '\r') ++lineEnd;
                const char* line = buffer + lineStart;
                const char* p = line;
                uintptr_t begin = 0;
                bool hasHex = false;
                while (p < buffer + lineEnd) {
                    char ch = *p;
                    int digit = -1;
                    if (ch >= '0' && ch <= '9') digit = ch - '0';
                    else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
                    else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
                    if (digit < 0) break;
                    hasHex = true;
                    begin = (begin << 4) | static_cast<uintptr_t>(digit);
                    ++p;
                }
                if (hasHex && p < buffer + lineEnd && *p == '-') {
                    ++p;
                    uintptr_t endAddr = 0;
                    bool hasEnd = false;
                    while (p < buffer + lineEnd) {
                        char ch = *p;
                        int digit = -1;
                        if (ch >= '0' && ch <= '9') digit = ch - '0';
                        else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
                        else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
                        if (digit < 0) break;
                        hasEnd = true;
                        endAddr = (endAddr << 4) | static_cast<uintptr_t>(digit);
                        ++p;
                    }
                    if (hasEnd && begin <= sp && sp < endAddr) {
                        foundStart = begin;
                        foundEnd = endAddr;
                        found = true;
                        break;
                    }
                }
                lineStart = lineEnd;
                while (lineStart < used && (buffer[lineStart] == '\n' || buffer[lineStart] == '\r')) ++lineStart;
            }
            break;
        }
        used += static_cast<size_t>(got);
        if (used >= sizeof(buffer) - 1) {
            // Parse complete lines to keep memory bounded on large map tables.
            size_t lastNewline = used;
            while (lastNewline > 0 && buffer[lastNewline - 1] != '\n') --lastNewline;
            if (lastNewline == 0) break;
            size_t lineStart = 0;
            while (lineStart < lastNewline) {
                size_t lineEnd = lineStart;
                while (lineEnd < lastNewline && buffer[lineEnd] != '\n') ++lineEnd;
                const char* p = buffer + lineStart;
                uintptr_t begin = 0;
                bool hasHex = false;
                while (p < buffer + lineEnd) {
                    char ch = *p;
                    int digit = -1;
                    if (ch >= '0' && ch <= '9') digit = ch - '0';
                    else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
                    else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
                    if (digit < 0) break;
                    hasHex = true;
                    begin = (begin << 4) | static_cast<uintptr_t>(digit);
                    ++p;
                }
                if (hasHex && p < buffer + lineEnd && *p == '-') {
                    ++p;
                    uintptr_t endAddr = 0;
                    bool hasEnd = false;
                    while (p < buffer + lineEnd) {
                        char ch = *p;
                        int digit = -1;
                        if (ch >= '0' && ch <= '9') digit = ch - '0';
                        else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
                        else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
                        if (digit < 0) break;
                        hasEnd = true;
                        endAddr = (endAddr << 4) | static_cast<uintptr_t>(digit);
                        ++p;
                    }
                    if (hasEnd && begin <= sp && sp < endAddr) {
                        foundStart = begin;
                        foundEnd = endAddr;
                        found = true;
                        break;
                    }
                }
                lineStart = lineEnd + 1;
            }
            if (found) break;
            used = used - lastNewline;
            if (used > 0) std::memmove(buffer, buffer + lastNewline, used);
            if (used == sizeof(buffer) - 1) break;
        }
    }
    ::close(fd);
    if (!found || foundEnd <= foundStart) return false;
    uintptr_t stackLow = foundStart;
    size_t extent = static_cast<size_t>(foundEnd - foundStart);
    struct rlimit stackLimit;
    if (::getrlimit(RLIMIT_STACK, &stackLimit) == 0 &&
        stackLimit.rlim_cur != RLIM_INFINITY &&
        stackLimit.rlim_cur > extent) {
        extent = static_cast<size_t>(stackLimit.rlim_cur);
        stackLow = foundEnd > extent ? foundEnd - extent : 0;
    }
    stackAddr = reinterpret_cast<void*>(stackLow);
    stackSize = extent;
    return true;
#else
    (void)stackAddr;
    (void)stackSize;
    return false;
#endif
}

} // namespace nevaarize

#endif
