/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * libc_overrides.cpp - Minimal C-locale overrides for unused glibc subsystems.
 *
 * The runtime never uses glibc message translation, stdio FILE streams, or
 * the libc resolver. Providing these compact symbols keeps static linking from
 * pulling locale, iconv, gettext, resolver, and printf translation tables into
 * the standalone binary.
 */

#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <pthread.h>

extern "C" char* gettext(const char* msgid) {
    return const_cast<char*>(msgid ? msgid : "");
}

extern "C" __thread void* __libc_resp = nullptr;

extern "C" __attribute__((weak)) long __isoc23_strtol(const char* text, char** endPtr, int base) {
    if (!text) return 0;
    const char* cursor = text;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r' ||
           *cursor == '\f' || *cursor == '\v') ++cursor;
    bool negative = false;
    if (*cursor == '+' || *cursor == '-') {
        negative = *cursor == '-';
        ++cursor;
    }
    if (base == 0) base = 10;
    if (base < 2 || base > 36) {
        if (endPtr) *endPtr = const_cast<char*>(text);
        return 0;
    }
    unsigned long value = 0;
    const char* start = cursor;
    while (*cursor) {
        char ch = *cursor;
        int digit = -1;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'z') digit = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'Z') digit = ch - 'A' + 10;
        if (digit < 0 || digit >= base) break;
        value = value * static_cast<unsigned long>(base) + static_cast<unsigned long>(digit);
        ++cursor;
    }
    if (endPtr) *endPtr = const_cast<char*>(cursor == start ? text : cursor);
    if (cursor == start) return 0;
    return negative ? -static_cast<long>(value) : static_cast<long>(value);
}

extern "C" __attribute__((weak)) unsigned long __isoc23_strtoul(const char* text, char** endPtr, int base) {
    if (!text) return 0;
    const char* cursor = text;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r' ||
           *cursor == '\f' || *cursor == '\v') ++cursor;
    if (base == 0) base = 10;
    if (base < 2 || base > 36) {
        if (endPtr) *endPtr = const_cast<char*>(text);
        return 0;
    }
    unsigned long value = 0;
    const char* start = cursor;
    while (*cursor) {
        char ch = *cursor;
        int digit = -1;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'z') digit = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'Z') digit = ch - 'A' + 10;
        if (digit < 0 || digit >= base) break;
        value = value * static_cast<unsigned long>(base) + static_cast<unsigned long>(digit);
        ++cursor;
    }
    if (endPtr) *endPtr = const_cast<char*>(cursor == start ? text : cursor);
    return cursor == start ? 0 : value;
}

extern "C" int __fprintf_chk(void* stream, int flag, const char* format, ...) {
    (void)stream;
    (void)flag;
    (void)format;
    return -1;
}

extern "C" { __attribute__((weak)) uintptr_t nva_main_stack_frame = 0; }

namespace {

struct ThreadAtExitEntry {
    void (*destructor)(void*);
    void* object;
    ThreadAtExitEntry* next;
};

thread_local ThreadAtExitEntry* threadAtExitHead = nullptr;
pthread_key_t threadAtExitKey;
pthread_once_t threadAtExitOnce = PTHREAD_ONCE_INIT;

void runThreadAtExit(void*) {
    ThreadAtExitEntry* entry = threadAtExitHead;
    threadAtExitHead = nullptr;
    while (entry) {
        ThreadAtExitEntry* next = entry->next;
        if (entry->destructor) entry->destructor(entry->object);
        std::free(entry);
        entry = next;
    }
}

void createThreadAtExitKey() {
    pthread_key_create(&threadAtExitKey, runThreadAtExit);
}

} // namespace

extern "C" int __cxa_thread_atexit(void (*destructor)(void*), void* object, void* dso) {
    (void)dso;
    if (!destructor) return 0;
    pthread_once(&threadAtExitOnce, createThreadAtExitKey);
    auto* entry = static_cast<ThreadAtExitEntry*>(std::malloc(sizeof(ThreadAtExitEntry)));
    if (!entry) return -1;
    entry->destructor = destructor;
    entry->object = object;
    entry->next = threadAtExitHead;
    threadAtExitHead = entry;
    pthread_setspecific(threadAtExitKey, reinterpret_cast<void*>(1));
    return 0;
}

namespace __gnu_cxx {

[[noreturn]] void __verbose_terminate_handler() {
    constexpr const char message[] = "terminate called\n";
    size_t offset = 0;
    while (offset + 1 < sizeof(message)) {
        ssize_t written = ::write(2, message + offset, sizeof(message) - 1 - offset);
        if (written > 0) offset += static_cast<size_t>(written);
        else if (written < 0 && errno == EINTR) continue;
        else break;
    }
    std::abort();
}

} // namespace __gnu_cxx

extern "C" void nva_throw_system_error(int code) asm("_ZSt20__throw_system_errori") __attribute__((noreturn, weak));
extern "C" void nva_throw_system_error(int code) {
    (void)code;
    std::abort();
}

extern "C" void nva_random_device_init(const char* token, unsigned long length)
    asm("_ZNSt13random_device7_M_initEPKcm");
extern "C" void nva_random_device_init(const char* token, unsigned long length) {
    (void)token;
    (void)length;
}

namespace {

struct FormatSink {
    char* buffer;
    size_t capacity;
    size_t length = 0;

    void put(char ch) {
        if (capacity > 0 && length + 1 < capacity) buffer[length] = ch;
        ++length;
    }

    void append(const char* text, size_t count) {
        for (size_t i = 0; i < count; ++i) put(text[i]);
    }
};

void appendUnsigned(FormatSink& sink, uint64_t value, int base, bool upper) {
    static constexpr char kLower[] = "0123456789abcdef";
    static constexpr char kUpper[] = "0123456789ABCDEF";
    const char* table = upper ? kUpper : kLower;
    char digits[32];
    int count = 0;
    do {
        digits[count++] = table[value % static_cast<uint64_t>(base)];
        value /= static_cast<uint64_t>(base);
    } while (value != 0);
    while (count > 0) sink.put(digits[--count]);
}

}

extern "C" __attribute__((weak)) int __snprintf(char* buffer, size_t size, const char* format, ...) {
    FormatSink sink{buffer, size};
    va_list args;
    va_start(args, format);
    if (format) {
        for (size_t i = 0; format[i] != '\0'; ++i) {
            if (format[i] != '%') {
                sink.put(format[i]);
                continue;
            }
            ++i;
            if (format[i] == '\0') break;
            if (format[i] == '%') {
                sink.put('%');
                continue;
            }
            bool isLongLong = false;
            bool isLong = false;
            while (format[i] == 'l') {
                ++i;
                if (format[i] == 'l') { isLongLong = true; ++i; }
                else isLong = true;
            }
            if (format[i] == 'z') { isLong = true; ++i; }
            while (format[i] == '0' || (format[i] >= '1' && format[i] <= '9') ||
                   format[i] == '.' || format[i] == '-') {
                ++i;
            }
            if (format[i] == '\0') break;
            switch (format[i]) {
                case 's': {
                    const char* text = va_arg(args, const char*);
                    if (!text) text = "(null)";
                    sink.append(text, std::strlen(text));
                    break;
                }
                case 'c': {
                    char ch = static_cast<char>(va_arg(args, int));
                    sink.put(ch);
                    break;
                }
                case 'd':
                case 'i': {
                    int64_t value = isLongLong ? va_arg(args, long long)
                                  : isLong ? va_arg(args, long)
                                           : static_cast<int64_t>(va_arg(args, int));
                    if (value < 0) {
                        sink.put('-');
                        uint64_t magnitude = static_cast<uint64_t>(-(value + 1)) + 1;
                        appendUnsigned(sink, magnitude, 10, false);
                    } else {
                        appendUnsigned(sink, static_cast<uint64_t>(value), 10, false);
                    }
                    break;
                }
                case 'u':
                case 'x':
                case 'X': {
                    uint64_t value = isLongLong ? va_arg(args, unsigned long long)
                                   : isLong ? va_arg(args, unsigned long)
                                            : static_cast<uint64_t>(va_arg(args, unsigned int));
                    int base = format[i] == 'u' ? 10 : 16;
                    appendUnsigned(sink, value, base, format[i] == 'X');
                    break;
                }
                case 'p': {
                    uint64_t value = reinterpret_cast<uint64_t>(va_arg(args, void*));
                    sink.put('0');
                    sink.put('x');
                    appendUnsigned(sink, value, 16, false);
                    break;
                }
                default:
                    sink.put('%');
                    sink.put(format[i]);
                    break;
            }
        }
    }
    va_end(args);
    if (size > 0) buffer[(sink.length < size) ? sink.length : size - 1] = '\0';
    return static_cast<int>(sink.length);
}

extern "C" size_t fwrite(const void* data, size_t size, size_t count, void* stream) {
    (void)data;
    (void)size;
    (void)count;
    (void)stream;
    return 0;
}

extern "C" int _IO_fputs(const char* text, void* stream) {
    (void)text;
    (void)stream;
    return 0;
}


