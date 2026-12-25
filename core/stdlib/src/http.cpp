/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * HTTP.cpp - Hardened HTTP/1.1 server implementation.
 */

#include "http.hpp"
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"
#include "resolver.hpp"
#include "runtime_policy.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstring>
#include <fcntl.h>
#include <immintrin.h>
#include <limits>
#include <poll.h>
#include <sys/epoll.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>
#include <arpa/inet.h>
#endif

namespace nevaarize { void releaseThreadGC(); }

namespace nevaarize {

namespace {

#if defined(__linux__) && defined(__x86_64__)
[[gnu::always_inline]] static inline long rawSyscall6(long number, long arg1, long arg2,
                                                       long arg3, long arg4, long arg5,
                                                       long arg6) {
    long result = 0;
    register long r10 __asm__("r10") = arg4;
    register long r8 __asm__("r8") = arg5;
    register long r9 __asm__("r9") = arg6;
    __asm__ volatile(
        "syscall"
        : "=a"(result)
        : "a"(number), "D"(arg1), "S"(arg2), "d"(arg3), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "cc", "memory");
    return result;
}

[[gnu::always_inline]] static inline long rawSyscall3(long number, long arg1, long arg2, long arg3) {
    long result = 0;
    __asm__ volatile(
        "syscall"
        : "=a"(result)
        : "a"(number), "D"(arg1), "S"(arg2), "d"(arg3)
        : "rcx", "r11", "cc", "memory");
    return result;
}

[[gnu::always_inline]] static inline ssize_t socketRecv(int fd, void* buffer, size_t length) {
    long result = rawSyscall3(SYS_read, static_cast<long>(fd),
                              reinterpret_cast<long>(buffer),
                              static_cast<long>(length));
    if (__builtin_expect(result < 0 && result >= -4095, 0)) {
        errno = static_cast<int>(-result);
        return -1;
    }
    return static_cast<ssize_t>(result);
}

[[gnu::always_inline]] static inline ssize_t socketSend(int fd, const void* buffer,
                                                         size_t length, int flags) {
    long result = rawSyscall6(SYS_sendto, static_cast<long>(fd),
                              reinterpret_cast<long>(buffer),
                              static_cast<long>(length), static_cast<long>(flags), 0, 0);
    if (__builtin_expect(result < 0 && result >= -4095, 0)) {
        errno = static_cast<int>(-result);
        return -1;
    }
    return static_cast<ssize_t>(result);
}
#else
[[gnu::always_inline]] static inline ssize_t socketRecv(int fd, void* buffer, size_t length) {
    return ::recv(fd, buffer, length, 0);
}

[[gnu::always_inline]] static inline ssize_t socketSend(int fd, const void* buffer,
                                                         size_t length, int flags) {
    return ::send(fd, buffer, length, flags);
}
#endif

int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

[[gnu::always_inline]] constexpr char asciiLowerChar(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[gnu::always_inline]] constexpr char asciiUpperChar(char ch) {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

struct RawResponseBuffer {
    char* data = nullptr;
    size_t capacity = 0;

    ~RawResponseBuffer() { delete[] data; }

    char* ensure(size_t required) {
        if (required > capacity) {
            size_t next = capacity == 0 ? 512 : capacity;
            while (next < required) next *= 2;
            char* replacement = new char[next];
            delete[] data;
            data = replacement;
            capacity = next;
        }
        return data;
    }
};

struct AsciiValidationTables {
    uint8_t token[256] = {};
    uint8_t headerValue[256] = {};
    constexpr AsciiValidationTables() {
        for (int c = 'a'; c <= 'z'; ++c) token[c] = true;
        for (int c = 'A'; c <= 'Z'; ++c) token[c] = true;
        for (int c = '0'; c <= '9'; ++c) token[c] = true;
        const char* extra = "!#$%&'*+-.^_`|~";
        for (const char* p = extra; *p; ++p) token[static_cast<unsigned char>(*p)] = true;
        for (int c = 0x20; c <= 0x7E; ++c) headerValue[c] = true;
        for (int c = 0x80; c <= 0xFF; ++c) headerValue[c] = true;
        headerValue[0x7F] = false;
        headerValue['\t'] = true;
    }
};

inline constexpr AsciiValidationTables kAsciiValidation{};

[[gnu::always_inline]] constexpr uint8_t isTokenChar(unsigned char ch) {
    return kAsciiValidation.token[ch];
}

[[gnu::always_inline]] bool isValidTokenRange(const char* data, size_t length) {
    if (length == 0) return false;
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(data);
    size_t i = 0;
    for (; i + 4 <= length; i += 4) {
        if (!(isTokenChar(bytes[i]) & isTokenChar(bytes[i + 1]) &
              isTokenChar(bytes[i + 2]) & isTokenChar(bytes[i + 3]))) {
            return false;
        }
    }
    for (; i < length; ++i) {
        if (!isTokenChar(bytes[i])) return false;
    }
    return true;
}

[[gnu::always_inline]] bool isValidTokenRangeFast(const char* data, size_t length,
                                                     size_t availableAfterStart) {
    if (length == 0) return false;
#if defined(__x86_64__)
    if (length >= 8 && availableAfterStart >= 16) {
        const unsigned char* bytes = reinterpret_cast<const unsigned char*>(data);
        const __m128i zero = _mm_setzero_si128();
        const __m128i bit20 = _mm_set1_epi8(0x20);
        const __m128i lowerA = _mm_set1_epi8('a');
        const __m128i lowerZ = _mm_set1_epi8('z');
        const __m128i digit0 = _mm_set1_epi8('0');
        const __m128i digit9 = _mm_set1_epi8('9');
        const __m128i dash = _mm_set1_epi8('-');
        const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes));
        const __m128i lower = _mm_or_si128(block, bit20);
        const __m128i isAlpha = _mm_and_si128(
            _mm_cmpeq_epi8(_mm_subs_epu8(lowerA, lower), zero),
            _mm_cmpeq_epi8(_mm_subs_epu8(lower, lowerZ), zero));
        const __m128i isDigit = _mm_and_si128(
            _mm_cmpeq_epi8(_mm_subs_epu8(digit0, block), zero),
            _mm_cmpeq_epi8(_mm_subs_epu8(block, digit9), zero));
        const __m128i valid = _mm_or_si128(
            _mm_or_si128(isAlpha, isDigit), _mm_cmpeq_epi8(block, dash));
        uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(valid));
        uint32_t lengthMask = length >= 16 ? 0xFFFFu : ((1u << length) - 1u);
        if ((mask & lengthMask) != lengthMask) {
            return isValidTokenRange(data, length);
        }
        if (length <= 16) return true;
        size_t i = 16;
        while (i + 16 <= length) {
            const __m128i nextBlock = _mm_loadu_si128(
                reinterpret_cast<const __m128i*>(bytes + i));
            const __m128i nextLower = _mm_or_si128(nextBlock, bit20);
            const __m128i nextAlpha = _mm_and_si128(
                _mm_cmpeq_epi8(_mm_subs_epu8(lowerA, nextLower), zero),
                _mm_cmpeq_epi8(_mm_subs_epu8(nextLower, lowerZ), zero));
            const __m128i nextDigit = _mm_and_si128(
                _mm_cmpeq_epi8(_mm_subs_epu8(digit0, nextBlock), zero),
                _mm_cmpeq_epi8(_mm_subs_epu8(nextBlock, digit9), zero));
            const __m128i nextValid = _mm_or_si128(
                _mm_or_si128(nextAlpha, nextDigit), _mm_cmpeq_epi8(nextBlock, dash));
            if (_mm_movemask_epi8(nextValid) != 0xFFFF) {
                return isValidTokenRange(data, length);
            }
            i += 16;
        }
        if (i < length) return isValidTokenRange(data, length);
        return true;
    }
#else
    (void)availableAfterStart;
#endif
    return isValidTokenRange(data, length);
}

[[gnu::always_inline]] bool isValidToken(std::string_view value) {
    return isValidTokenRange(value.data(), value.size());
}

[[gnu::always_inline]] bool isValidHeaderValueRange(const char* data, size_t length) {
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(data);
    size_t i = 0;
#if defined(__x86_64__)
    if (length >= 16) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i lowLimit = _mm_set1_epi8(0x1F);
        const __m128i tab = _mm_set1_epi8('\t');
        const __m128i del = _mm_set1_epi8(0x7F);
        while (i + 16 <= length) {
            const __m128i block = _mm_loadu_si128(
                reinterpret_cast<const __m128i*>(bytes + i));
            const __m128i isLow = _mm_cmpeq_epi8(_mm_subs_epu8(block, lowLimit), zero);
            const __m128i badLow = _mm_andnot_si128(_mm_cmpeq_epi8(block, tab), isLow);
            const __m128i bad = _mm_or_si128(badLow, _mm_cmpeq_epi8(block, del));
            if (_mm_movemask_epi8(bad) != 0) return false;
            i += 16;
        }
        for (; i < length; ++i) {
            unsigned char c = bytes[i];
            if (c == 0x7F || (c < 0x20 && c != '\t')) return false;
        }
        return true;
    }
#endif
    for (; i + 4 <= length; i += 4) {
        if (!(kAsciiValidation.headerValue[bytes[i]] &
              kAsciiValidation.headerValue[bytes[i + 1]] &
              kAsciiValidation.headerValue[bytes[i + 2]] &
              kAsciiValidation.headerValue[bytes[i + 3]])) {
            return false;
        }
    }
    for (; i < length; ++i) {
        if (!kAsciiValidation.headerValue[bytes[i]]) return false;
    }
    return true;
}

[[gnu::always_inline]] bool hasInvalidHeaderValue(std::string_view value) {
    return !isValidHeaderValueRange(value.data(), value.size());
}

template <size_t N>
struct LowerLiteral {
    char data[N];
    consteval LowerLiteral(const char (&text)[N]) {
        for (size_t i = 0; i < N; ++i) data[i] = text[i];
    }
};

template <LowerLiteral L>
consteval uint64_t lowerChunkExpected(size_t offset) {
    uint64_t expected = 0;
    for (size_t i = 0; i < 8; ++i) {
        unsigned char ch = static_cast<unsigned char>(L.data[offset + i]);
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<unsigned char>(ch - 'A' + 'a');
        expected |= static_cast<uint64_t>(ch) << (8 * i);
    }
    return expected;
}

template <LowerLiteral L>
consteval uint64_t lowerChunkMask(size_t offset) {
    uint64_t mask = 0;
    for (size_t i = 0; i < 8; ++i) {
        unsigned char ch = static_cast<unsigned char>(L.data[offset + i]);
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
            mask |= 0x20ULL << (8 * i);
        }
    }
    return mask;
}

template <LowerLiteral L>
consteval uint32_t lowerChunkExpected32(size_t offset) {
    uint32_t expected = 0;
    for (size_t i = 0; i < 4; ++i) {
        unsigned char ch = static_cast<unsigned char>(L.data[offset + i]);
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<unsigned char>(ch - 'A' + 'a');
        expected |= static_cast<uint32_t>(ch) << (8 * i);
    }
    return expected;
}

template <LowerLiteral L>
consteval uint32_t lowerChunkMask32(size_t offset) {
    uint32_t mask = 0;
    for (size_t i = 0; i < 4; ++i) {
        unsigned char ch = static_cast<unsigned char>(L.data[offset + i]);
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
            mask |= 0x20u << (8 * i);
        }
    }
    return mask;
}

template <LowerLiteral L>
[[gnu::always_inline]] bool equalsLowerAscii(std::string_view value) {
    constexpr size_t length = sizeof(L.data) - 1;
    if (value.size() != length) return false;
    const unsigned char* data = reinterpret_cast<const unsigned char*>(value.data());
    if constexpr (length >= 8) {
        uint64_t first = 0;
        std::memcpy(&first, data, 8);
        if ((first | lowerChunkMask<L>(0)) != lowerChunkExpected<L>(0)) return false;
        if constexpr (length > 8) {
            uint64_t last = 0;
            std::memcpy(&last, data + length - 8, 8);
            if ((last | lowerChunkMask<L>(length - 8)) != lowerChunkExpected<L>(length - 8)) {
                return false;
            }
        }
        return true;
    } else if constexpr (length >= 4) {
        uint32_t first = 0;
        std::memcpy(&first, data, 4);
        if ((first | lowerChunkMask32<L>(0)) != lowerChunkExpected32<L>(0)) return false;
        if constexpr (length > 4) {
            uint32_t last = 0;
            std::memcpy(&last, data + length - 4, 4);
            if ((last | lowerChunkMask32<L>(length - 4)) != lowerChunkExpected32<L>(length - 4)) {
                return false;
            }
        }
        return true;
    } else {
        for (size_t i = 0; i < length; ++i) {
            if ((data[i] | 0x20u) != static_cast<unsigned char>(L.data[i])) return false;
        }
        return true;
    }
}

template <size_t N>
bool containsLowerAsciiToken(std::string_view value, const char (&lowerToken)[N]) {
    constexpr size_t tokenLength = N - 1;
    if (value.size() < tokenLength) return false;
    if (tokenLength == 0) return true;
    for (size_t start = 0; start + tokenLength <= value.size(); ++start) {
        bool match = true;
        for (size_t i = 0; i < tokenLength; ++i) {
            if (asciiLowerChar(value[start + i]) != lowerToken[i]) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

int hexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::string decodeQueryComponent(std::string_view input) {
    std::string output;
    output.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        char ch = input[i];
        if (ch == '+') {
            output.push_back(' ');
        } else if (ch == '%' && i + 2 < input.size()) {
            int hi = hexDigit(input[i + 1]);
            int lo = hexDigit(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                output.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                output.push_back(ch);
            }
        } else {
            output.push_back(ch);
        }
    }
    return output;
}

std::string jsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    const char* hex = "0123456789abcdef";
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[(ch >> 4) & 0xF]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

const char* defaultStatusText(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 202: return "Accepted";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 415: return "Unsupported Media Type";
        case 422: return "Unprocessable Entity";
        case 429: return "Too Many Requests";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        default: return "Unknown";
    }
}

[[gnu::always_inline]] static inline size_t sendAllWithTimeout(int fd, const char* data, size_t length,
                                                                    int64_t timeoutMs) {
    (void)timeoutMs;
    if (!data || length == 0) return 0;
    size_t sent = 0;
    while (sent < length) {
        ssize_t n = socketSend(fd, data + sent, length - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    return sent;
}

enum class ChunkDecodeResult {
    Complete,
    Incomplete,
    Invalid,
    TooLarge
};

ChunkDecodeResult decodeChunkedBody(const std::string& raw, std::string& decoded,
                                   size_t bodyLimit, size_t& consumed) {
    decoded.clear();
    consumed = 0;
    size_t pos = 0;
    while (true) {
        size_t lineEnd = raw.find("\r\n", pos);
        if (lineEnd == std::string::npos) return ChunkDecodeResult::Incomplete;
        std::string_view sizeView(raw.data() + pos, lineEnd - pos);
        auto semi = sizeView.find(';');
        if (semi != std::string_view::npos) sizeView = sizeView.substr(0, semi);
        if (sizeView.empty()) return ChunkDecodeResult::Invalid;
        size_t chunkSize = 0;
        for (char c : sizeView) {
            if (c == ' ' || c == '\t') continue;
            int digit = hexDigit(c);
            if (digit < 0) return ChunkDecodeResult::Invalid;
            if (chunkSize > (std::numeric_limits<size_t>::max() - static_cast<size_t>(digit)) / 16) {
                return ChunkDecodeResult::Invalid;
            }
            chunkSize = chunkSize * 16 + static_cast<size_t>(digit);
        }
        if (chunkSize == 0) {
            size_t dataStart = lineEnd + 2;
            if (raw.size() < dataStart + 2) return ChunkDecodeResult::Incomplete;
            if (raw.compare(dataStart, 2, "\r\n") == 0) {
                consumed = dataStart + 2;
                return ChunkDecodeResult::Complete;
            }
            size_t end = raw.find("\r\n\r\n", dataStart);
            if (end == std::string::npos) {
                if (bodyLimit != 0 && raw.size() > dataStart + 64 * 1024) return ChunkDecodeResult::TooLarge;
                return ChunkDecodeResult::Incomplete;
            }
            consumed = end + 4;
            return ChunkDecodeResult::Complete;
        }
        if (bodyLimit != 0 && chunkSize > bodyLimit - std::min(bodyLimit, decoded.size())) {
            return ChunkDecodeResult::TooLarge;
        }
        size_t dataStart = lineEnd + 2;
        if (chunkSize > std::numeric_limits<size_t>::max() - dataStart - 2) {
            return ChunkDecodeResult::Invalid;
        }
        if (raw.size() < dataStart + chunkSize + 2) return ChunkDecodeResult::Incomplete;
        if (raw.compare(dataStart + chunkSize, 2, "\r\n") != 0) return ChunkDecodeResult::Invalid;
        decoded.append(raw, dataStart, chunkSize);
        pos = dataStart + chunkSize + 2;
    }
}

} // namespace

void HTTPHeaderList::clear() {
    inlineCount = 0;
    overflow.clear();
}

void HTTPHeaderList::set(std::string_view name, std::string_view value) {
    if (!isValidToken(name) || hasInvalidHeaderValue(value)) return;
    setUnchecked(name, value);
}

HTTPHeaderView HTTPHeaderList::at(size_t index) const {
    if (index < inlineCount) {
        const InlineEntry& entry = inlineEntries[index];
        return {{entry.name, entry.nameLength}, {entry.value, entry.valueLength}};
    }
    const auto& entry = overflow[index - inlineCount];
    return {{entry.first.data(), entry.first.size()}, {entry.second.data(), entry.second.size()}};
}

void HTTPResponse::setHeader(std::string_view name, std::string_view value) {
    headers.set(name, value);
}

void HTTPResponse::setStatus(int code, std::string_view text) {
    statusCode = (code >= 100 && code <= 599) ? code : 500;
    if (!text.empty()) {
        std::string cleaned;
        cleaned.reserve(text.size());
        for (char ch : text) {
            if (ch != '\r' && ch != '\n' && ch != 0) cleaned.push_back(ch);
        }
        if (!cleaned.empty()) {
            statusText = std::move(cleaned);
            return;
        }
    }
    if (statusCode == 200) {
        if (statusText.size() == 2 && statusText[0] == 'O' && statusText[1] == 'K') return;
        statusText = "OK";
        return;
    }
    statusText = defaultStatusText(statusCode);
}

[[gnu::always_inline]] static inline char* writeDecimal(char* cursor, unsigned long long value) {
    if (value < 10) {
        *cursor++ = static_cast<char>('0' + value);
        return cursor;
    }
    if (value < 100) {
        *cursor++ = static_cast<char>('0' + value / 10);
        *cursor++ = static_cast<char>('0' + value % 10);
        return cursor;
    }
    if (value < 1000) {
        *cursor++ = static_cast<char>('0' + value / 100);
        *cursor++ = static_cast<char>('0' + (value / 10) % 10);
        *cursor++ = static_cast<char>('0' + value % 10);
        return cursor;
    }
    char digits[24];
    size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value != 0);
    while (count > 0) *cursor++ = digits[--count];
    return cursor;
}

template <size_t N>
[[gnu::always_inline]] static inline char* writeLiteralBytes(char* cursor, const char (&literal)[N]) {
    std::memcpy(cursor, literal, N - 1);
    return cursor + (N - 1);
}

[[gnu::always_inline]] static inline size_t decimalDigitCount(unsigned long long value) {
    if (value < 10) return 1;
    if (value < 100) return 2;
    if (value < 1000) return 3;
    if (value < 10000) return 4;
    size_t digits = 4;
    do { value /= 10000; ++digits; } while (value >= 10000);
    return digits + (value >= 10 ? (value >= 100 ? (value >= 1000 ? 3 : 2) : 1) : 0);
}

void HTTPResponse::buildInto(std::string& out, bool keepAlive) const {
    const bool defaultOk = statusCode == 200 &&
        (statusText.empty() || (statusText.size() == 2 && statusText[0] == 'O' && statusText[1] == 'K'));
    if (defaultOk && headers.size() == 1) {
        const HTTPHeaderView entry = headers.at(0);
        const size_t nameSize = entry.name.size();
        if (nameSize != 14 && nameSize != 10 && nameSize != 17) {
            const size_t bodySize = body.size();
            const size_t digits = decimalDigitCount(static_cast<unsigned long long>(bodySize));
            const size_t totalCapacity = 17 + nameSize + 2 + entry.value.size() + 2 +
                16 + digits + (keepAlive ? 28 : 23) + bodySize;
            out.resize_and_overwrite(totalCapacity, [&](char* data, size_t) {
                char* cursor = data;
                cursor = writeLiteralBytes(cursor, "HTTP/1.1 200 OK\r\n");
                httpCopyBytes(cursor, entry.name.data(), nameSize);
                cursor += nameSize;
                cursor = writeLiteralBytes(cursor, ": ");
                httpCopyBytes(cursor, entry.value.data(), entry.value.size());
                cursor += entry.value.size();
                cursor = writeLiteralBytes(cursor, "\r\nContent-Length: ");
                cursor = writeDecimal(cursor, static_cast<unsigned long long>(bodySize));
                if (keepAlive) {
                    cursor = writeLiteralBytes(cursor, "\r\nConnection: keep-alive\r\n\r\n");
                } else {
                    cursor = writeLiteralBytes(cursor, "\r\nConnection: close\r\n\r\n");
                }
                if (bodySize != 0) {
                    httpCopyBytes(cursor, body.data(), bodySize);
                    cursor += bodySize;
                }
                return static_cast<size_t>(cursor - data);
            });
            return;
        }
    }
    int code = (statusCode >= 100 && statusCode <= 599) ? statusCode : 500;
    const char* defaultReason = defaultStatusText(code);
    std::string_view reason = statusText.empty()
        ? std::string_view(defaultReason) : std::string_view(statusText);
    for (char ch : reason) {
        if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7F) {
            reason = defaultReason;
            break;
        }
    }
    size_t headerBytes = 15 + reason.size() + 16 + 20 + (keepAlive ? 28 : 23);
    for (size_t i = 0; i < headers.size(); ++i) {
        const HTTPHeaderView entry = headers.at(i);
        if (equalsLowerAscii<"content-length">(entry.name) ||
            equalsLowerAscii<"connection">(entry.name) ||
            equalsLowerAscii<"transfer-encoding">(entry.name)) {
            continue;
        }
        headerBytes += entry.name.size() + 2 + entry.value.size() + 2;
    }
    size_t totalCapacity = headerBytes + body.size();
    out.resize_and_overwrite(totalCapacity, [&](char* data, size_t) {
        char* cursor = data;
        cursor = writeLiteralBytes(cursor, "HTTP/1.1 ");
        cursor = writeDecimal(cursor, static_cast<unsigned long long>(code));
        *cursor++ = ' ';
        if (!reason.empty()) {
            httpCopyBytes(cursor, reason.data(), reason.size());
            cursor += reason.size();
        }
        cursor = writeLiteralBytes(cursor, "\r\n");
        for (size_t i = 0; i < headers.size(); ++i) {
            const HTTPHeaderView entry = headers.at(i);
            if (equalsLowerAscii<"content-length">(entry.name) ||
                equalsLowerAscii<"connection">(entry.name) ||
                equalsLowerAscii<"transfer-encoding">(entry.name)) {
                continue;
            }
            httpCopyBytes(cursor, entry.name.data(), entry.name.size());
            cursor += entry.name.size();
            cursor = writeLiteralBytes(cursor, ": ");
            httpCopyBytes(cursor, entry.value.data(), entry.value.size());
            cursor += entry.value.size();
            cursor = writeLiteralBytes(cursor, "\r\n");
        }
        cursor = writeLiteralBytes(cursor, "Content-Length: ");
        cursor = writeDecimal(cursor, static_cast<unsigned long long>(body.size()));
        if (keepAlive) {
            cursor = writeLiteralBytes(cursor, "\r\nConnection: keep-alive\r\n\r\n");
        } else {
            cursor = writeLiteralBytes(cursor, "\r\nConnection: close\r\n\r\n");
        }
        if (!body.empty()) {
            httpCopyBytes(cursor, body.data(), body.size());
            cursor += body.size();
        }
        return static_cast<size_t>(cursor - data);
    });
}

size_t HTTPResponse::buildIntoRaw(char* out, size_t capacity, bool keepAlive) const {
    if (!out) return 0;
    const bool defaultOk = statusCode == 200 &&
        (statusText.empty() || (statusText.size() == 2 && statusText[0] == 'O' && statusText[1] == 'K'));
    if (defaultOk && headers.size() == 1) {
        const HTTPHeaderView entry = headers.at(0);
        const size_t nameSize = entry.name.size();
        if (nameSize != 14 && nameSize != 10 && nameSize != 17) {
            const size_t bodySize = body.size();
            const size_t digits = decimalDigitCount(static_cast<unsigned long long>(bodySize));
            const size_t total = 17 + nameSize + 2 + entry.value.size() + 2 +
                16 + digits + (keepAlive ? 28 : 23) + bodySize;
            if (total > capacity) return 0;
            char* cursor = out;
            cursor = writeLiteralBytes(cursor, "HTTP/1.1 200 OK\r\n");
            httpCopyBytes(cursor, entry.name.data(), nameSize);
            cursor += nameSize;
            cursor = writeLiteralBytes(cursor, ": ");
            httpCopyBytes(cursor, entry.value.data(), entry.value.size());
            cursor += entry.value.size();
            cursor = writeLiteralBytes(cursor, "\r\nContent-Length: ");
            cursor = writeDecimal(cursor, static_cast<unsigned long long>(bodySize));
            if (keepAlive) {
                cursor = writeLiteralBytes(cursor, "\r\nConnection: keep-alive\r\n\r\n");
            } else {
                cursor = writeLiteralBytes(cursor, "\r\nConnection: close\r\n\r\n");
            }
            if (bodySize != 0) {
                httpCopyBytes(cursor, body.data(), bodySize);
                cursor += bodySize;
            }
            return static_cast<size_t>(cursor - out);
        }
    }
    int code = (statusCode >= 100 && statusCode <= 599) ? statusCode : 500;
    const char* defaultReason = defaultStatusText(code);
    std::string_view reason = statusText.empty()
        ? std::string_view(defaultReason) : std::string_view(statusText);
    for (char ch : reason) {
        if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7F) {
            reason = defaultReason;
            break;
        }
    }
    size_t headerBytes = 15 + reason.size() + 16 + 20 + (keepAlive ? 28 : 23);
    for (size_t i = 0; i < headers.size(); ++i) {
        const HTTPHeaderView entry = headers.at(i);
        if (equalsLowerAscii<"content-length">(entry.name) ||
            equalsLowerAscii<"connection">(entry.name) ||
            equalsLowerAscii<"transfer-encoding">(entry.name)) {
            continue;
        }
        headerBytes += entry.name.size() + 2 + entry.value.size() + 2;
    }
    const size_t bodySize = body.size();
    const size_t total = headerBytes + bodySize;
    if (total > capacity) return 0;
    char* cursor = out;
    cursor = writeLiteralBytes(cursor, "HTTP/1.1 ");
    cursor = writeDecimal(cursor, static_cast<unsigned long long>(code));
    *cursor++ = ' ';
    if (!reason.empty()) {
        httpCopyBytes(cursor, reason.data(), reason.size());
        cursor += reason.size();
    }
    cursor = writeLiteralBytes(cursor, "\r\n");
    for (size_t i = 0; i < headers.size(); ++i) {
        const HTTPHeaderView entry = headers.at(i);
        if (equalsLowerAscii<"content-length">(entry.name) ||
            equalsLowerAscii<"connection">(entry.name) ||
            equalsLowerAscii<"transfer-encoding">(entry.name)) {
            continue;
        }
        httpCopyBytes(cursor, entry.name.data(), entry.name.size());
        cursor += entry.name.size();
        cursor = writeLiteralBytes(cursor, ": ");
        httpCopyBytes(cursor, entry.value.data(), entry.value.size());
        cursor += entry.value.size();
        cursor = writeLiteralBytes(cursor, "\r\n");
    }
    cursor = writeLiteralBytes(cursor, "Content-Length: ");
    cursor = writeDecimal(cursor, static_cast<unsigned long long>(bodySize));
    if (keepAlive) {
        cursor = writeLiteralBytes(cursor, "\r\nConnection: keep-alive\r\n\r\n");
    } else {
        cursor = writeLiteralBytes(cursor, "\r\nConnection: close\r\n\r\n");
    }
    if (bodySize != 0) {
        httpCopyBytes(cursor, body.data(), bodySize);
        cursor += bodySize;
    }
    return static_cast<size_t>(cursor - out);
}

std::string HTTPResponse::build(bool keepAlive) const {
    std::string out;
    buildInto(out, keepAlive);
    return out;
}

// ============================================================================
// HTTPServer implementation
// ============================================================================

namespace {

size_t resolveHTTPWorkerCount() {
    size_t configured = nevaarize::httpWorkerCountLimit();
    if (configured != 0) return std::min<size_t>(256, std::max<size_t>(1, configured));
    return std::min<size_t>(256, nevaarize::ResourceBudget::instance().httpWorkers());
}

class BodyByteReservation {
public:
    explicit BodyByteReservation(std::atomic<int64_t>& counter) : counter_(counter) {}
    ~BodyByteReservation() {
        if (reserved_ > 0) counter_.fetch_sub(reserved_, std::memory_order_acq_rel);
    }
    bool tryAcquire(size_t bytes) {
        if (bytes == 0) return true;
        const int64_t maxValue = std::numeric_limits<int64_t>::max();
        if (bytes > static_cast<size_t>(maxValue)) return false;
        int64_t amount = static_cast<int64_t>(bytes);
        size_t budget = nevaarize::httpActiveBodyBudgetBytes();
        if (budget == 0) {
            counter_.fetch_add(amount, std::memory_order_acq_rel);
            reserved_ += amount;
            return true;
        }
        int64_t limit = budget > static_cast<size_t>(maxValue)
            ? maxValue : static_cast<int64_t>(budget);
        int64_t current = counter_.load(std::memory_order_acquire);
        while (true) {
            if (current > limit - amount) return false;
            if (counter_.compare_exchange_weak(current, current + amount,
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                reserved_ += amount;
                return true;
            }
        }
    }

private:
    std::atomic<int64_t>& counter_;
    int64_t reserved_ = 0;
};

} // namespace

namespace {
std::atomic<uint64_t> g_httpServerInstanceCounter{1};
}

HTTPServer::HTTPServer(int port)
    : port_(port)
    , serverSocket_(-1)
    , bindAddress_(nevaarize::httpBindAddress())
    , maxHeaderBytes_(nevaarize::httpMaxHeaderBytesLimit())
    , keepAliveMaxRequests_(nevaarize::httpKeepAliveMaxRequestsLimit())
    , readTimeoutMs_(nevaarize::httpReadTimeoutMs())
    , writeTimeoutMs_(nevaarize::httpWriteTimeoutMs())
    , workerCount_(resolveHTTPWorkerCount())
    , instanceId_(g_httpServerInstanceCounter.fetch_add(1, std::memory_order_relaxed))
    , running_(false) {}

HTTPServer::HTTPServer(const std::string& unixPath)
    : port_(0)
    , serverSocket_(-1)
    , bindAddress_()
    , unixPath_(unixPath)
    , maxHeaderBytes_(nevaarize::httpMaxHeaderBytesLimit())
    , keepAliveMaxRequests_(nevaarize::httpKeepAliveMaxRequestsLimit())
    , readTimeoutMs_(nevaarize::httpReadTimeoutMs())
    , writeTimeoutMs_(nevaarize::httpWriteTimeoutMs())
    , workerCount_(resolveHTTPWorkerCount())
    , instanceId_(g_httpServerInstanceCounter.fetch_add(1, std::memory_order_relaxed))
    , running_(false) {}

HTTPServer::~HTTPServer() {
    stop();
    if (!unixPath_.empty()) {
        ::unlink(unixPath_.c_str());
    }
}

void HTTPServer::use(HTTPHandler middleware) {
    std::lock_guard<std::mutex> lock(routesMutex_);
    auto next = std::make_shared<std::vector<HTTPHandler>>(*middlewares_);
    next->push_back(std::move(middleware));
    middlewares_ = std::move(next);
}

HTTPStats HTTPServer::stats() const {
    HTTPStats snapshot;
    snapshot.accepted = acceptedClients_.load();
    snapshot.active = activeClients_.load();
    snapshot.completed = fallbackCompletedRequests_.load();
    snapshot.rejected = rejectedRequests_.load();
    snapshot.parseErrors = parseErrorCount_.load();
    snapshot.handlerErrors = handlerErrorCount_.load();
    snapshot.bytesIn = fallbackBytesIn_.load();
    snapshot.bytesOut = fallbackBytesOut_.load();
    for (const auto& counters : workerCounters_) {
        if (!counters) continue;
        snapshot.completed += counters->completed.load(std::memory_order_relaxed);
        snapshot.bytesIn += counters->bytesIn.load(std::memory_order_relaxed);
        snapshot.bytesOut += counters->bytesOut.load(std::memory_order_relaxed);
    }
    nevaarize::ResourceBudgetStatus budget = nevaarize::ResourceBudget::instance().status();
    snapshot.maxConnections = static_cast<int64_t>(budget.httpMaxConnections);
    snapshot.maxHeaderBytes = static_cast<int64_t>(maxHeaderBytes_);
    snapshot.maxBodyBytes = static_cast<int64_t>(budget.httpMaxBodyBytes);
    snapshot.maxResponseBytes = static_cast<int64_t>(budget.httpMaxResponseBytes);
    snapshot.activeBodyBytes = activeBodyBytes_.load(std::memory_order_acquire);
    snapshot.activeBodyBudget = static_cast<int64_t>(budget.httpActiveBodyBytes);
    snapshot.workers = static_cast<int64_t>(workerCount_);
    snapshot.readTimeoutMs = readTimeoutMs_;
    snapshot.writeTimeoutMs = writeTimeoutMs_;
    snapshot.memoryBudgetBytes = static_cast<int64_t>(
        budget.gcHeapBytes > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.gcHeapBytes));
    snapshot.bufferMaxBytes = static_cast<int64_t>(
        budget.bufferMaxBytes > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.bufferMaxBytes));
    snapshot.bufferMaxTotalBytes = static_cast<int64_t>(
        budget.bufferMaxTotalBytes > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.bufferMaxTotalBytes));
    snapshot.asyncQueueLimit = static_cast<int64_t>(
        budget.asyncQueueLimit > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.asyncQueueLimit));
    snapshot.maxHandles = static_cast<int64_t>(
        budget.maxHandleLimit > static_cast<size_t>(std::numeric_limits<int64_t>::max())
            ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(budget.maxHandleLimit));
    snapshot.smartLimits = budget.smartEnabled ? 1 : 0;
    snapshot.budgetSource = static_cast<int64_t>(budget.source);
    snapshot.staleBudget = budget.stale ? 1 : 0;
    snapshot.memoryPressure10 = budget.memoryPressure10;
    snapshot.cpuPressure10 = budget.cpuPressure10;
    return snapshot;
}

void HTTPServer::get(const std::string& path, HTTPHandler handler) {
    registerRoute("GET", path, std::move(handler));
}

void HTTPServer::post(const std::string& path, HTTPHandler handler) {
    registerRoute("POST", path, std::move(handler));
}

void HTTPServer::registerRoute(const std::string& method, const std::string& path,
                               HTTPHandler handler, uint8_t requestFieldMask) {
    std::string upperMethod = method.empty() ? "GET" : method;
    for (char& ch : upperMethod) ch = asciiUpperChar(ch);
    std::string normalizedPath = path.empty() ? "/" : path;
    std::lock_guard<std::mutex> lock(routesMutex_);
    RouteEntry entry;
    entry.handler = std::move(handler);
    entry.requestFieldMask = requestFieldMask;
    routes_[upperMethod][normalizedPath] = std::move(entry);
    routeVersion_.fetch_add(1, std::memory_order_release);
}

void HTTPServer::registerStaticRoute(const std::string& method, const std::string& path,
                                     const std::string& body) {
    std::string upperMethod = method.empty() ? "GET" : method;
    for (char& ch : upperMethod) ch = asciiUpperChar(ch);
    std::string normalizedPath = path.empty() ? "/" : path;
    HTTPResponse response;
    if (!body.empty() && (body[0] == '{' || body[0] == '[')) {
        response.setJSON(body);
    } else {
        response.setText(body);
    }
    RouteEntry entry;
    entry.requestFieldMask = 0;
    entry.isStatic = true;
    entry.staticKeepAliveResponse = response.build(true);
    entry.staticCloseResponse = response.build(false);
    std::lock_guard<std::mutex> lock(routesMutex_);
    routes_[upperMethod][normalizedPath] = std::move(entry);
    routeVersion_.fetch_add(1, std::memory_order_release);
}

[[gnu::always_inline]] static inline uint64_t routeTextMask(size_t length) {
    return length >= 8 ? ~0ULL : ((1ULL << (length * 8)) - 1ULL);
}

[[gnu::always_inline]] static inline bool sameRouteText(const std::string& cached,
                                                         size_t cachedLength,
                                                         uint64_t cachedMask,
                                                         std::string_view incoming) {
    const size_t length = incoming.size();
    if (cachedLength != length) return false;
    if (length == 0) return true;
    if (length <= 8) {
        uint64_t a = 0;
        uint64_t b = 0;
        std::memcpy(&a, cached.data(), 8);
        std::memcpy(&b, incoming.data(), 8);
        return ((a ^ b) & cachedMask) == 0;
    }
    return std::memcmp(cached.data(), incoming.data(), length) == 0;
}

void HTTPServer::resolveRoute(std::string_view method, std::string_view path,
                             ResolvedRoute& route, HTTPRequest* requestOut) const {
    struct RouteCacheEntry {
        const HTTPServer* server = nullptr;
        uint64_t instanceId = 0;
        uint64_t version = 0;
        size_t methodLength = 0;
        size_t pathLength = 0;
        uint64_t methodMask = 0;
        uint64_t pathMask = 0;
        std::string method;
        std::string path;
        HTTPHandler handler;
        uint8_t requestMask = 0;
        bool isStatic = false;
        bool hasParams = false;
        std::string pattern;
        std::string staticKeepAlive;
        std::string staticClose;
    };
    thread_local RouteCacheEntry cache;
    if (requestOut) requestOut->params.clear();
    auto applyParams = [&](const std::string& pattern, std::string_view concrete) {
        if (!requestOut) return;
        std::vector<std::pair<std::string, std::string>> params;
        if (httpMatchRoutePattern(pattern, std::string(concrete), params)) {
            requestOut->params = std::move(params);
        }
    };
    const uint64_t currentVersion = routeVersion_.load(std::memory_order_acquire);
    if (!(cache.server == this && cache.instanceId == instanceId_ &&
          cache.version == currentVersion &&
          sameRouteText(cache.method, cache.methodLength, cache.methodMask, method) &&
          sameRouteText(cache.path, cache.pathLength, cache.pathMask, path))) {
        std::string methodKey(method);
        std::string pathKey(path);
        std::lock_guard<std::mutex> lock(routesMutex_);
        cache.hasParams = false;
        cache.pattern.clear();
        auto methodIt = routes_.find(methodKey);
        if (methodIt != routes_.end()) {
            auto pathIt = methodIt->second.find(pathKey);
            const std::string* matchedPattern = nullptr;
            if (pathIt == methodIt->second.end()) {
                const std::string* bestWildcard = nullptr;
                for (const auto& routeEntry : methodIt->second) {
                    const std::string& pattern = routeEntry.first;
                    if (pattern.empty() || pattern.back() != '*') continue;
                    size_t prefixLength = pattern.size() - 1;
                    if (path.size() < prefixLength) continue;
                    if (path.compare(0, prefixLength, pattern.data(), prefixLength) != 0) continue;
                    if (!bestWildcard || pattern.size() > bestWildcard->size()) {
                        bestWildcard = &pattern;
                    }
                }
                if (bestWildcard) {
                    pathIt = methodIt->second.find(*bestWildcard);
                }
            }
            if (pathIt == methodIt->second.end()) {
                const std::string* paramRoute = nullptr;
                for (const auto& routeEntry : methodIt->second) {
                    const std::string& pattern = routeEntry.first;
                    if (pattern.find(':') == std::string::npos) continue;
                    std::vector<std::pair<std::string, std::string>> ignored;
                    if (httpMatchRoutePattern(pattern, pathKey, ignored)) {
                        paramRoute = &pattern;
                        break;
                    }
                }
                if (paramRoute) {
                    pathIt = methodIt->second.find(*paramRoute);
                    matchedPattern = paramRoute;
                }
            }
            if (pathIt != methodIt->second.end()) {
                cache.handler = pathIt->second.handler;
                cache.requestMask = pathIt->second.requestFieldMask;
                cache.isStatic = pathIt->second.isStatic;
                cache.staticKeepAlive = pathIt->second.staticKeepAliveResponse;
                cache.staticClose = pathIt->second.staticCloseResponse;
                if (matchedPattern && matchedPattern->find(':') != std::string::npos) {
                    cache.hasParams = true;
                    cache.pattern = *matchedPattern;
                }
            } else {
                cache.handler = nullptr;
                cache.requestMask = 0x3F;
                cache.isStatic = false;
                cache.staticKeepAlive.clear();
                cache.staticClose.clear();
            }
        } else {
            cache.handler = nullptr;
            cache.requestMask = 0x3F;
            cache.isStatic = false;
            cache.staticKeepAlive.clear();
            cache.staticClose.clear();
        }
        cache.server = this;
        cache.instanceId = instanceId_;
        cache.version = currentVersion;
        cache.method = std::move(methodKey);
        cache.path = std::move(pathKey);
        cache.methodLength = cache.method.size();
        cache.pathLength = cache.path.size();
        cache.methodMask = routeTextMask(cache.methodLength);
        cache.pathMask = routeTextMask(cache.pathLength);
    }
    route.requestFieldMask = cache.requestMask;
    if (cache.isStatic) {
        route.handler = nullptr;
        route.staticKeepAliveResponse = &cache.staticKeepAlive;
        route.staticCloseResponse = &cache.staticClose;
    } else {
        route.handler = cache.handler ? &cache.handler : nullptr;
        route.staticKeepAliveResponse = nullptr;
        route.staticCloseResponse = nullptr;
        if (cache.hasParams) applyParams(cache.pattern, path);
    }
}

[[gnu::always_inline]] static inline void assignStringBytes(std::string& target, const char* data, size_t length) {
    target.assign(data, length);
}

[[gnu::always_inline]] static inline void assignBodyBytes(HTTPBody& target, const char* data, size_t length) {
    target.assign(data, length);
}

[[gnu::always_inline]] static inline size_t findByteFast(const char* data, size_t length,
                                                           unsigned char needle) {
    if (length == 0) return std::string_view::npos;
#if defined(__x86_64__)
    if (length < 64) {
        const __m128i target = _mm_set1_epi8(static_cast<char>(needle));
        size_t i = 0;
        while (i + 16 <= length) {
            const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, target)));
            if (mask != 0) return i + static_cast<size_t>(__builtin_ctz(mask));
            i += 16;
        }
        if (i < length && length >= 16) {
            const size_t tailStart = length - 16;
            const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + tailStart));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, target)));
            mask &= ~((1u << (i - tailStart)) - 1u);
            if (mask != 0) return tailStart + static_cast<size_t>(__builtin_ctz(mask));
            return std::string_view::npos;
        }
        while (i + 8 <= length) {
            const __m128i block = _mm_loadl_epi64(
                reinterpret_cast<const __m128i*>(data + i));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, target))) & 0xFFu;
            if (mask != 0) return i + static_cast<size_t>(__builtin_ctz(mask));
            i += 8;
        }
        for (; i < length; ++i) {
            if (static_cast<unsigned char>(data[i]) == needle) return i;
        }
        return std::string_view::npos;
    }
#endif
    const void* found = std::memchr(data, needle, length);
    if (!found) return std::string_view::npos;
    return static_cast<size_t>(static_cast<const char*>(found) - data);
}

[[gnu::always_inline]] static inline size_t findChar(std::string_view text, char ch, size_t start = 0) {
    if (start >= text.size()) return std::string_view::npos;
    size_t found = findByteFast(text.data() + start, text.size() - start,
                                static_cast<unsigned char>(ch));
    return found == std::string_view::npos ? found : found + start;
}

[[gnu::always_inline]] static inline size_t findCRLFFrom(const char* data, size_t size,
                                                           size_t start) {
    if (start + 1 >= size) return std::string_view::npos;
    const size_t limit = size - 1;
    size_t pos = start;
#if defined(__x86_64__)
    const __m128i lf = _mm_set1_epi8('\n');
    while (pos + 16 <= size) {
        const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + pos));
        uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, lf)));
        while (mask != 0) {
            size_t index = pos + static_cast<size_t>(__builtin_ctz(mask));
            if (index > start && index <= limit && data[index - 1] == '\r') return index - 1;
            mask &= mask - 1;
        }
        pos += 16;
    }
    if (pos < size && size >= 16) {
        const size_t tailStart = size - 16;
        const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + tailStart));
        uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, lf)));
        const size_t skip = pos - tailStart;
        if (skip < 32) mask &= ~((1u << skip) - 1u);
        while (mask != 0) {
            size_t index = tailStart + static_cast<size_t>(__builtin_ctz(mask));
            if (index > start && index <= limit && data[index - 1] == '\r') return index - 1;
            mask &= mask - 1;
        }
        return std::string_view::npos;
    }
#endif
    while (pos < limit) {
        const void* found = std::memchr(data + pos, '\r', limit - pos);
        if (!found) return std::string_view::npos;
        size_t index = static_cast<size_t>(static_cast<const char*>(found) - data);
        if (data[index + 1] == '\n') return index;
        pos = index + 1;
    }
    return std::string_view::npos;
}

[[gnu::always_inline]] static inline size_t findCRLF(std::string_view text, size_t start = 0) {
    return findCRLFFrom(text.data(), text.size(), start);
}

[[gnu::always_inline]] static inline void scanHeaderLine(const char* data, size_t size,
                                                             size_t start, size_t& lineEndOut,
                                                             size_t& colonOut,
                                                             size_t& nextCursorOut) {
    size_t pos = start;
    size_t lineEnd = size;
    size_t colon = std::string_view::npos;
    bool foundEnd = false;
#if defined(__x86_64__)
    const __m128i colonVec = _mm_set1_epi8(':');
    const __m128i crVec = _mm_set1_epi8('\r');
    while (pos + 16 <= size) {
        const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + pos));
        uint32_t colonMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, colonVec)));
        uint32_t crMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, crVec)));
        if (colon == std::string_view::npos && colonMask != 0) {
            colon = pos + static_cast<size_t>(__builtin_ctz(colonMask));
        }
        while (crMask != 0) {
            size_t index = pos + static_cast<size_t>(__builtin_ctz(crMask));
            if (index + 1 < size && data[index + 1] == '\n') {
                lineEnd = index;
                foundEnd = true;
                break;
            }
            crMask &= crMask - 1;
        }
        if (foundEnd) break;
        pos += 16;
    }
    if (!foundEnd && pos < size && size >= 16) {
        const size_t tailStart = size - 16;
        const __m128i block = _mm_loadu_si128(
            reinterpret_cast<const __m128i*>(data + tailStart));
        uint32_t colonMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, colonVec)));
        uint32_t crMask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(block, crVec)));
        size_t skip = pos > tailStart ? pos - tailStart : 0;
        if (skip >= 16) {
            colonMask = 0;
            crMask = 0;
        } else if (skip > 0) {
            uint32_t keep = ~0u << skip;
            colonMask &= keep;
            crMask &= keep;
        }
        if (colon == std::string_view::npos && colonMask != 0) {
            colon = tailStart + static_cast<size_t>(__builtin_ctz(colonMask));
        }
        while (crMask != 0) {
            size_t index = tailStart + static_cast<size_t>(__builtin_ctz(crMask));
            if (index + 1 < size && data[index + 1] == '\n') {
                lineEnd = index;
                foundEnd = true;
                break;
            }
            crMask &= crMask - 1;
        }
    }
    if (!foundEnd && pos < size && size < 16) {
        for (size_t index = pos; index < size; ++index) {
            char c = data[index];
            if (colon == std::string_view::npos && c == ':') colon = index;
            if (c == '\r' && index + 1 < size && data[index + 1] == '\n') {
                lineEnd = index;
                foundEnd = true;
                break;
            }
        }
    }
#else
    for (size_t index = pos; index < size; ++index) {
        char c = data[index];
        if (colon == std::string_view::npos && c == ':') colon = index;
        if (c == '\r' && index + 1 < size && data[index + 1] == '\n') {
            lineEnd = index;
            foundEnd = true;
            break;
        }
    }
#endif
    if (foundEnd && colon != std::string_view::npos && colon > lineEnd) {
        colon = std::string_view::npos;
    }
    lineEndOut = lineEnd;
    colonOut = colon;
    nextCursorOut = foundEnd ? lineEnd + 2 : size;
}

[[gnu::noinline]] static size_t parseQueryInto(std::string_view queryStr, HTTPRequest& req) {
    size_t queryCount = 0;
    size_t pairStart = 0;
    while (pairStart <= queryStr.size()) {
        size_t amp = findChar(queryStr, '&', pairStart);
        std::string_view pair = amp == std::string_view::npos
            ? queryStr.substr(pairStart)
            : queryStr.substr(pairStart, amp - pairStart);
        if (!pair.empty()) {
            size_t eqPos = findChar(pair, '=');
            std::string key;
            std::string value;
            if (eqPos != std::string_view::npos) {
                key = decodeQueryComponent(pair.substr(0, eqPos));
                value = decodeQueryComponent(pair.substr(eqPos + 1));
            } else {
                key = decodeQueryComponent(pair);
            }
            bool updated = false;
            for (size_t idx = 0; idx < queryCount; ++idx) {
                auto& entry = req.query[idx];
                if (entry.first == key) {
                    entry.second = std::move(value);
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                if (queryCount < req.query.size()) {
                    req.query[queryCount].first = std::move(key);
                    req.query[queryCount].second = std::move(value);
                } else {
                    req.query.emplace_back(std::move(key), std::move(value));
                }
                ++queryCount;
            }
        }
        if (amp == std::string_view::npos) break;
        pairStart = amp + 1;
    }
    return queryCount;
}

HTTPServer::RequestHeadResult HTTPServer::parseRequestHead(
    std::string_view raw, HTTPRequest& req, HTTPRequestHead& head, int& errorStatus,
    ResolvedRoute& routeOut, size_t& bodyStartOut) const {
    head = HTTPRequestHead{};
    const size_t rawSize = raw.size();
    if (rawSize == 0) return RequestHeadResult::Incomplete;
    const char* rawData = raw.data();
    size_t lineEnd = findCRLF(raw);
    if (lineEnd == std::string_view::npos) return RequestHeadResult::Incomplete;
    std::string_view requestLine = raw.substr(0, lineEnd);
    size_t firstSpace = findChar(requestLine, ' ');
    size_t secondSpace = firstSpace == std::string_view::npos
        ? std::string_view::npos : findChar(requestLine, ' ', firstSpace + 1);
    if (firstSpace == std::string_view::npos || secondSpace == std::string_view::npos ||
        firstSpace == 0 || secondSpace == firstSpace + 1 ||
        secondSpace + 1 >= requestLine.size()) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    std::string_view methodView = requestLine.substr(0, firstSpace);
    std::string_view target = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    std::string_view version = requestLine.substr(secondSpace + 1);
    if (!isValidToken(methodView) || methodView.size() > 32) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    if (target.empty() || target.size() > 8192 || (target[0] != '/' && target != "*")) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    bool http11 = version.size() == 8 && std::memcmp(version.data(), "HTTP/1.1", 8) == 0;
    bool http10 = version.size() == 8 && std::memcmp(version.data(), "HTTP/1.0", 8) == 0;
    if (!http11 && !http10) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    head.http11 = http11;
    size_t cursor = lineEnd + 2;

    size_t queryPos = std::string_view::npos;
    if (target.size() <= 16) {
        static constexpr uint64_t kOnes = 0x0101010101010101ULL;
        static constexpr uint64_t kHighBits = 0x8080808080808080ULL;
        static constexpr uint64_t kQuestion = 0x3f3f3f3f3f3f3f3fULL;
        const char* targetData = target.data();
        auto hasQuestion = [&](uint64_t word) {
            uint64_t masked = word ^ kQuestion;
            return (masked - kOnes) & ~masked & kHighBits;
        };
        if (target.size() <= 8) {
            uint64_t word = 0;
            std::memcpy(&word, targetData, 8);
            uint64_t validMask = target.size() == 8
                ? ~0ULL : ((1ULL << (target.size() * 8)) - 1ULL);
            uint64_t hits = hasQuestion(word) & validMask;
            if (hits != 0) queryPos = static_cast<size_t>(__builtin_ctzll(hits) >> 3);
        } else {
            uint64_t first = 0;
            uint64_t last = 0;
            std::memcpy(&first, targetData, 8);
            std::memcpy(&last, targetData + target.size() - 8, 8);
            uint64_t hits = hasQuestion(first);
            if (hits != 0) {
                queryPos = static_cast<size_t>(__builtin_ctzll(hits) >> 3);
            } else {
                hits = hasQuestion(last);
                if (hits != 0) {
                    queryPos = target.size() - 8 + static_cast<size_t>(__builtin_ctzll(hits) >> 3);
                }
            }
        }
    } else {
        queryPos = findChar(target, '?');
    }
    std::string_view pathView = queryPos == std::string_view::npos
        ? target : target.substr(0, queryPos);
    req.params.clear();
    resolveRoute(methodView, pathView, routeOut, &req);
    const bool storeHeaders = (routeOut.requestFieldMask & 8) != 0;

    bool haveContentLength = false;
    bool haveTransferEncoding = false;
    bool chunked = false;
    bool haveHost = false;
    size_t contentLength = 0;
    size_t headerCount = 0;
    bool headersComplete = false;
    while (cursor < rawSize) {
        if (cursor + 1 < rawSize && rawData[cursor] == '\r' && rawData[cursor + 1] == '\n') {
            bodyStartOut = cursor + 2;
            headersComplete = true;
            break;
        }
        size_t lineStart = cursor;
        size_t lineEndPos = rawSize;
        size_t colonAbs = std::string_view::npos;
        size_t nextCursor = rawSize;
        scanHeaderLine(rawData, rawSize, cursor, lineEndPos, colonAbs, nextCursor);
        size_t lineSize = lineEndPos - lineStart;
        if (lineEndPos == rawSize) {
            return RequestHeadResult::Incomplete;
        }
        cursor = nextCursor;
        const char* line = rawData + lineStart;
        size_t colon = colonAbs == std::string_view::npos
            ? std::string_view::npos : colonAbs - lineStart;
        if (colon == std::string_view::npos || colon == 0) {
            errorStatus = 400;
            return RequestHeadResult::Error;
        }
        std::string_view nameView(line, colon);
        enum class HeaderKind { Unknown, Host, Connection, ContentLength, TransferEncoding, ContentType };
        HeaderKind kind = HeaderKind::Unknown;
        switch (colon) {
            case 4:
                if (equalsLowerAscii<"host">(nameView)) kind = HeaderKind::Host;
                break;
            case 10:
                if (equalsLowerAscii<"connection">(nameView)) kind = HeaderKind::Connection;
                break;
            case 12:
                if (equalsLowerAscii<"content-type">(nameView)) kind = HeaderKind::ContentType;
                break;
            case 14:
                if (equalsLowerAscii<"content-length">(nameView)) kind = HeaderKind::ContentLength;
                break;
            case 17:
                if (equalsLowerAscii<"transfer-encoding">(nameView)) kind = HeaderKind::TransferEncoding;
                break;
            default:
                break;
        }
        if (kind == HeaderKind::Unknown &&
            !isValidTokenRangeFast(line, colon, rawSize - lineStart)) {
            errorStatus = 400;
            return RequestHeadResult::Error;
        }
        size_t valueBegin = colon + 1;
        size_t valueEnd = lineSize;
        if (__builtin_expect(valueBegin < valueEnd, 1)) {
            char first = line[valueBegin];
            if (__builtin_expect(first == ' ', 1)) {
                ++valueBegin;
                if (__builtin_expect(valueBegin < valueEnd, 1)) {
                    char next = line[valueBegin];
                    if (__builtin_expect(next == ' ' || next == '\t', 0)) {
                        do { ++valueBegin; } while (valueBegin < valueEnd &&
                                                       (line[valueBegin] == ' ' || line[valueBegin] == '\t'));
                    }
                }
            } else if (__builtin_expect(first == '\t', 0)) {
                do { ++valueBegin; } while (valueBegin < valueEnd &&
                                               (line[valueBegin] == ' ' || line[valueBegin] == '\t'));
            }
            if (__builtin_expect(valueEnd > valueBegin, 1)) {
                char last = line[valueEnd - 1];
                if (__builtin_expect(last == ' ' || last == '\t', 0)) {
                    do { --valueEnd; } while (valueEnd > valueBegin &&
                                               (line[valueEnd - 1] == ' ' || line[valueEnd - 1] == '\t'));
                }
            }
        }
        if (!isValidHeaderValueRange(line + valueBegin, valueEnd - valueBegin)) {
            errorStatus = 400;
            return RequestHeadResult::Error;
        }
        std::string_view name(line, colon);
        std::string_view value(line + valueBegin, valueEnd - valueBegin);
        size_t nameSize = colon;
        switch (kind) {
            case HeaderKind::Host:
                if (haveHost) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                haveHost = true;
                break;
            case HeaderKind::Connection:
                if (containsLowerAsciiToken(value, "close")) head.connectionClose = true;
                if (containsLowerAsciiToken(value, "keep-alive")) head.connectionKeepAlive = true;
                break;
            case HeaderKind::ContentLength: {
                const size_t valueSize = value.size();
                if (valueSize == 0) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                size_t parsed = 0;
                if (valueSize <= 18) {
                    for (size_t i = 0; i < valueSize; ++i) {
                        unsigned char ch = static_cast<unsigned char>(value[i]);
                        if (ch < '0' || ch > '9') {
                            errorStatus = 400;
                            return RequestHeadResult::Error;
                        }
                        parsed = parsed * 10 + static_cast<size_t>(ch - '0');
                    }
                } else {
                    for (size_t i = 0; i < valueSize; ++i) {
                        unsigned char ch = static_cast<unsigned char>(value[i]);
                        if (ch < '0' || ch > '9') {
                            errorStatus = 400;
                            return RequestHeadResult::Error;
                        }
                        size_t digit = static_cast<size_t>(ch - '0');
                        if (parsed > (std::numeric_limits<size_t>::max() - digit) / 10) {
                            errorStatus = 400;
                            return RequestHeadResult::Error;
                        }
                        parsed = parsed * 10 + digit;
                    }
                }
                if (haveContentLength && parsed != contentLength) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                haveContentLength = true;
                contentLength = parsed;
                break;
            }
            case HeaderKind::TransferEncoding:
                haveTransferEncoding = true;
                if (!equalsLowerAscii<"chunked">(value)) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                chunked = true;
                break;
            case HeaderKind::ContentType:
            case HeaderKind::Unknown:
                break;
        }
        if (!storeHeaders) continue;
        char loweredStack[128];
        std::string loweredHeap;
        const char* lowerName = nullptr;
        if (nameSize <= sizeof(loweredStack)) {
            for (size_t i = 0; i < nameSize; ++i) loweredStack[i] = asciiLowerChar(name[i]);
            lowerName = loweredStack;
        } else {
            loweredHeap.resize(nameSize);
            for (size_t i = 0; i < nameSize; ++i) loweredHeap[i] = asciiLowerChar(name[i]);
            lowerName = loweredHeap.data();
        }
        bool updated = false;
        for (size_t idx = 0; idx < headerCount; ++idx) {
            auto& entry = req.headers[idx];
            if (entry.first.size() == nameSize &&
                std::memcmp(entry.first.data(), lowerName, nameSize) == 0) {
                assignStringBytes(entry.second, value.data(), value.size());
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (headerCount < req.headers.size()) {
                auto& entry = req.headers[headerCount];
                assignStringBytes(entry.first, lowerName, nameSize);
                assignStringBytes(entry.second, value.data(), value.size());
            } else {
                req.headers.emplace_back(std::string(lowerName, nameSize),
                                         std::string(value.data(), value.size()));
            }
            ++headerCount;
        }
    }
    if (!headersComplete) return RequestHeadResult::Incomplete;
    if (maxHeaderBytes_ != 0 && bodyStartOut > maxHeaderBytes_) {
        errorStatus = 431;
        return RequestHeadResult::Error;
    }
    if (storeHeaders && req.headers.size() != headerCount) req.headers.resize(headerCount);
    if (haveTransferEncoding && haveContentLength) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    head.chunked = haveTransferEncoding && chunked;
    head.contentLength = contentLength;
    head.keepAlive = head.http11 ? !head.connectionClose : head.connectionKeepAlive;
    if (routeOut.requestFieldMask & 1) {
        assignStringBytes(req.method, methodView.data(), methodView.size());
    }
    if (routeOut.requestFieldMask & 2) {
        assignStringBytes(req.path, pathView.data(), pathView.size());
    }
    size_t queryCount = 0;
    if (queryPos != std::string_view::npos) {
        queryCount = parseQueryInto(target.substr(queryPos + 1), req);
    }
    if (req.query.size() != queryCount) req.query.resize(queryCount);
    return RequestHeadResult::Complete;
}

bool HTTPServer::sendResponseRaw(int clientSocket, const char* response, size_t length,
                                 int64_t timeoutMs) {
    size_t sent = sendAllWithTimeout(clientSocket, response, length, timeoutMs);
    if (sent > 0) {
        if (activeWorkerCounters_) {
            WorkerCounters* counters = activeWorkerCounters_;
            counters->bytesOut.store(counters->bytesOut.load(std::memory_order_relaxed) +
                                     static_cast<int64_t>(sent),
                                     std::memory_order_relaxed);
        } else {
            fallbackBytesOut_.fetch_add(static_cast<int64_t>(sent));
        }
    }
    return sent == length;
}

bool HTTPServer::sendResponse(int clientSocket, const std::string& response, int64_t timeoutMs) {
    return sendResponseRaw(clientSocket, response.data(), response.size(), timeoutMs);
}

void HTTPServer::startWorkers() {
    if (!workerThreads_.empty()) return;
    queueStopping_.store(false, std::memory_order_release);
    queuedCount_.store(0, std::memory_order_release);
    waitingWorkers_.store(0, std::memory_order_release);
    workerCounters_.clear();
    workerCounters_.reserve(workerCount_);
    for (size_t i = 0; i < workerCount_; ++i) {
        workerCounters_.emplace_back(std::make_unique<WorkerCounters>());
    }
    workerThreads_.reserve(workerCount_);
    for (size_t i = 0; i < workerCount_; ++i) {
        workerThreads_.emplace_back([this, i]() { workerLoop(i); });
    }
}

void HTTPServer::stopWorkers() {
    queueStopping_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(waitMutex_);
    }
    waitCv_.notify_all();
    for (auto& worker : workerThreads_) {
        if (worker.joinable()) worker.join();
    }
    workerThreads_.clear();
}

static inline void lockSpin(std::atomic_flag& flag) {
    while (flag.test_and_set(std::memory_order_acquire)) {
#if defined(__x86_64__)
        __builtin_ia32_pause();
#endif
    }
}

void HTTPServer::workerLoop(size_t workerIndex) {
    WorkerCounters* counters = workerCounters_[workerIndex].get();
    activeWorkerCounters_ = counters;
    std::shared_ptr<ClientConnection> connection;
    while (true) {
        if (!connection) {
            bool gotTask = false;
            lockSpin(queueSpin_);
            if (!pendingTasks_.empty()) {
                connection = std::move(pendingTasks_.front());
                pendingTasks_.pop();
                queuedCount_.fetch_sub(1, std::memory_order_release);
                gotTask = true;
            }
            queueSpin_.clear(std::memory_order_release);
            if (!gotTask) {
                std::unique_lock<std::mutex> waitLock(waitMutex_);
                waitingWorkers_.fetch_add(1, std::memory_order_acq_rel);
                lockSpin(queueSpin_);
                if (!pendingTasks_.empty()) {
                    connection = std::move(pendingTasks_.front());
                    pendingTasks_.pop();
                    queuedCount_.fetch_sub(1, std::memory_order_release);
                    gotTask = true;
                }
                queueSpin_.clear(std::memory_order_release);
                if (!gotTask) {
                    waitCv_.wait(waitLock, [this]() {
                        return queueStopping_.load(std::memory_order_acquire) ||
                               queuedCount_.load(std::memory_order_acquire) > 0;
                    });
                }
                waitingWorkers_.fetch_sub(1, std::memory_order_acq_rel);
                if (!gotTask) {
                    if (queueStopping_.load(std::memory_order_acquire) &&
                        queuedCount_.load(std::memory_order_acquire) == 0) {
                        lockSpin(queueSpin_);
                        bool empty = pendingTasks_.empty();
                        queueSpin_.clear(std::memory_order_release);
                        if (empty) {
                            activeWorkerCounters_ = nullptr;
                            nevaarize::releaseThreadGC();
                            return;
                        }
                    }
                    continue;
                }
            }
        }
        int status = 0;
        try {
            status = handleClientRequest(*connection);
        } catch (...) {
            status = 0;
        }
        const bool stillRunning = running_.load(std::memory_order_relaxed);
        if (status == 1 && stillRunning) {
            std::shared_ptr<ClientConnection> next;
            if (requeueAndTake(connection, next)) {
                connection = std::move(next);
                continue;
            }
        } else if (status == 2 && stillRunning) {
            if (scheduleIdle(connection)) {
                connection.reset();
                continue;
            }
        }
        closeConnection(*connection);
        activeClients_.fetch_sub(1);
        clientsCv_.notify_all();
        connection.reset();
    }
}

bool HTTPServer::requeueAndTake(std::shared_ptr<ClientConnection>& finished,
                                std::shared_ptr<ClientConnection>& next) {
    if (queuedCount_.load(std::memory_order_acquire) == 0) {
        if (queueStopping_.load(std::memory_order_acquire) ||
            !running_.load(std::memory_order_acquire)) {
            return false;
        }
        next = std::move(finished);
        return true;
    }
    lockSpin(queueSpin_);
    if (queueStopping_.load(std::memory_order_relaxed) || !running_.load(std::memory_order_relaxed)) {
        queueSpin_.clear(std::memory_order_release);
        return false;
    }
    if (pendingTasks_.empty()) {
        next = std::move(finished);
        queueSpin_.clear(std::memory_order_release);
        return true;
    }
    pendingTasks_.push(std::move(finished));
    next = std::move(pendingTasks_.front());
    pendingTasks_.pop();
    queueSpin_.clear(std::memory_order_release);
    return true;
}

bool HTTPServer::enqueueConnection(std::shared_ptr<ClientConnection> connection) {
    lockSpin(queueSpin_);
    if (queueStopping_.load(std::memory_order_relaxed) || !running_.load(std::memory_order_relaxed)) {
        queueSpin_.clear(std::memory_order_release);
        return false;
    }
    pendingTasks_.emplace(std::move(connection));
    queuedCount_.fetch_add(1, std::memory_order_release);
    queueSpin_.clear(std::memory_order_release);
    if (waitingWorkers_.load(std::memory_order_acquire) > 0) {
        std::lock_guard<std::mutex> lock(waitMutex_);
        waitCv_.notify_one();
    }
    return true;
}

void HTTPServer::wakePoller() {
    if (wakePipeWrite_ < 0) return;
    char signal = 1;
    ssize_t ignored = ::write(wakePipeWrite_, &signal, 1);
    (void)ignored;
}

bool HTTPServer::scheduleIdle(std::shared_ptr<ClientConnection> connection) {
    if (!connection || connection->fd < 0) return false;
    const int fd = connection->fd;
    const int epfd = epollFd_.load(std::memory_order_acquire);
    if (epfd < 0) return false;
    {
        std::lock_guard<std::mutex> lock(idleMutex_);
        if (!running_.load() || queueStopping_.load(std::memory_order_acquire)) return false;
        idleConnections_[fd] = std::move(connection);
    }
#ifdef __linux__
    epoll_event event{};
    event.events = EPOLLIN | EPOLLRDHUP;
    event.data.fd = fd;
    if (::epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &event) != 0) {
        std::lock_guard<std::mutex> lock(idleMutex_);
        idleConnections_.erase(fd);
        return false;
    }
    return true;
#else
    return false;
#endif
}

void HTTPServer::closeConnection(ClientConnection& conn) {
    if (conn.fd >= 0) {
        ::close(conn.fd);
        conn.fd = -1;
    }
}

int HTTPServer::handleClientRequest(ClientConnection& conn) {
#ifdef __linux__
    const int clientSocket = conn.fd;
    if (clientSocket < 0) return 0;

    auto sendSimple = [&](int status, const char* statusText, const std::string& body) -> bool {
        HTTPResponse res;
        res.setStatus(status, statusText);
        res.setText(body);
        return sendResponse(clientSocket, res.build(false), writeTimeoutMs_);
    };

    char buffer[8192];
    std::string& rawRequest = conn.rawRequest;
    std::string_view requestView;
    bool requestFromRaw = false;
    if (!rawRequest.empty()) {
        requestView = rawRequest;
        requestFromRaw = true;
    }
    thread_local RawResponseBuffer responseBuffer;
    thread_local HTTPRequest req;
    BodyByteReservation bodyReservation(activeBodyBytes_);
    size_t maxBodyBytes = nevaarize::httpMaxBodyBytesLimit();
    HTTPRequestHead head;
    size_t bodyStart = 0;
    req.body.clear();
    bool headersParsed = false;
    bool invalidRequest = false;
    bool timedOut = false;
    int errorStatus = 0;
    size_t contentLength = 0;
    bool chunked = false;
    size_t chunkConsumed = 0;
    ResolvedRoute route;
    const bool firstRequest = (conn.requestsServed == 0);
    int64_t requestDeadline = 0;

    while (true) {
        if (!headersParsed && !requestView.empty()) {
            RequestHeadResult headResult = parseRequestHead(
                requestView, req, head, errorStatus, route, bodyStart);
            if (headResult == RequestHeadResult::Error) {
                invalidRequest = true;
                break;
            }
            if (headResult == RequestHeadResult::Complete) {
                maxBodyBytes = nevaarize::httpMaxBodyBytesLimit();
                if (maxBodyBytes != 0 && head.contentLength > maxBodyBytes) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
                if (!head.chunked && head.contentLength > 0 &&
                    !bodyReservation.tryAcquire(head.contentLength)) {
                    invalidRequest = true;
                    errorStatus = 503;
                    break;
                }
                headersParsed = true;
                chunked = head.chunked;
                contentLength = head.contentLength;
            } else if (maxHeaderBytes_ != 0 && requestView.size() > maxHeaderBytes_) {
                invalidRequest = true;
                errorStatus = 431;
                break;
            }
        }
        bool complete = false;
        if (headersParsed) {
            if (chunked) {
                std::string bodyRaw(requestView.data() + bodyStart, requestView.size() - bodyStart);
                std::string decodedBody;
                auto result = decodeChunkedBody(bodyRaw, decodedBody, maxBodyBytes, chunkConsumed);
                if (result == ChunkDecodeResult::Invalid) {
                    invalidRequest = true;
                    errorStatus = 400;
                    break;
                }
                if (result == ChunkDecodeResult::TooLarge) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
                if (result == ChunkDecodeResult::Complete) {
                    if (!bodyReservation.tryAcquire(decodedBody.size())) {
                        invalidRequest = true;
                        errorStatus = 503;
                        break;
                    }
                    assignBodyBytes(req.body, decodedBody.data(), decodedBody.size());
                    complete = true;
                }
                if (maxBodyBytes != 0 &&
                    requestView.size() > bodyStart + maxBodyBytes + 64 * 1024) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
            } else if (requestView.size() >= bodyStart + contentLength) {
                if (contentLength > 0) {
                    assignBodyBytes(req.body, requestView.data() + bodyStart, contentLength);
                }
                complete = true;
            }
        }
        if (complete) break;

        if (!requestView.empty() && !requestFromRaw) {
            rawRequest.assign(requestView.data(), requestView.size());
            requestView = rawRequest;
            requestFromRaw = true;
        }
        ssize_t bytesRead = socketRecv(clientSocket, buffer, sizeof(buffer));
        if (bytesRead > 0) {
            if (requestView.empty()) {
                requestView = std::string_view(buffer, static_cast<size_t>(bytesRead));
                requestFromRaw = false;
            } else {
                rawRequest.append(buffer, static_cast<size_t>(bytesRead));
                requestView = rawRequest;
            }
            if (activeWorkerCounters_) {
                WorkerCounters* counters = activeWorkerCounters_;
                counters->bytesIn.store(counters->bytesIn.load(std::memory_order_relaxed) +
                                        static_cast<int64_t>(bytesRead),
                                        std::memory_order_relaxed);
            } else {
                fallbackBytesIn_.fetch_add(static_cast<int64_t>(bytesRead));
            }
            continue;
        }
        if (bytesRead == 0) break;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (requestView.empty() && !headersParsed && conn.requestsServed > 0) {
                return 2;
            }
            if (readTimeoutMs_ > 0) {
                if (requestDeadline == 0) requestDeadline = steadyNowMs() + readTimeoutMs_;
                if (steadyNowMs() >= requestDeadline) {
                    timedOut = true;
                    break;
                }
            }
            continue;
        }
        break;
    }

    if (invalidRequest) {
        parseErrorCount_.fetch_add(1);
        rejectedRequests_.fetch_add(1);
        const char* statusText = errorStatus == 413 ? "Payload Too Large" :
                                 errorStatus == 431 ? "Request Header Fields Too Large" :
                                 errorStatus == 503 ? "Service Unavailable" : "Bad Request";
        sendSimple(errorStatus, statusText, "request rejected");
        return 0;
    }
    if (timedOut) {
        if (firstRequest) {
            parseErrorCount_.fetch_add(1);
            rejectedRequests_.fetch_add(1);
            sendSimple(408, "Request Timeout", "request timeout");
        }
        return 0;
    }
    if (requestView.empty() || !headersParsed) {
        return 0;
    }

    size_t consumed = bodyStart + (chunked ? chunkConsumed : contentLength);
    if (consumed > requestView.size()) consumed = requestView.size();
    bool keepAlive = keepAliveMaxRequests_ != 0 && head.keepAlive && running_.load() &&
                     conn.requestsServed + 1 < keepAliveMaxRequests_;
    bool streamedResponse = false;

    if (route.staticKeepAliveResponse) {
        const std::string& staticResponse = keepAlive
            ? *route.staticKeepAliveResponse : *route.staticCloseResponse;
        if (!sendResponse(clientSocket, staticResponse, writeTimeoutMs_)) {
            return 0;
        }
    } else {
        std::shared_ptr<std::vector<HTTPHandler>> middlewares;
        {
            std::lock_guard<std::mutex> lock(routesMutex_);
            middlewares = middlewares_;
        }
        HTTPStreamScope streamScope(clientSocket, writeTimeoutMs_);
        HTTPResponse res = [&]() -> HTTPResponse {
            if (!route.handler) {
                HTTPResponse missing;
                missing.setStatus(404);
                missing.setJSON("{\"error\":\"Not Found\"}");
                return missing;
            }
            try {
                if (middlewares) {
                    for (const auto& middleware : *middlewares) {
                        HTTPResponse handled = middleware(req);
                        if (handled.statusCode == -1) continue;
                        return handled;
                    }
                }
                return (*route.handler)(req);
            } catch (const std::exception& e) {
                handlerErrorCount_.fetch_add(1);
                HTTPResponse failed;
                failed.setStatus(500);
                failed.setJSON("{\"error\":\"" + jsonEscape(e.what() ? e.what() : "Internal Server Error") + "\"}");
                return failed;
            } catch (...) {
                handlerErrorCount_.fetch_add(1);
                HTTPResponse failed;
                failed.setStatus(500);
                failed.setJSON("{\"error\":\"Internal Server Error\"}");
                return failed;
            }
        }();
        streamedResponse = streamScope.started();

        if (!streamedResponse) {
            size_t responseSize = 0;
            for (;;) {
                char* out = responseBuffer.ensure(responseBuffer.capacity == 0 ? 512 : responseBuffer.capacity);
                responseSize = res.buildIntoRaw(out, responseBuffer.capacity, keepAlive);
                if (responseSize != 0) break;
                responseBuffer.ensure(responseBuffer.capacity * 2);
            }
            if (!sendResponseRaw(clientSocket, responseBuffer.data, responseSize, writeTimeoutMs_)) {
                return 0;
            }
        }
    }
    if (activeWorkerCounters_) {
        WorkerCounters* counters = activeWorkerCounters_;
        counters->completed.store(counters->completed.load(std::memory_order_relaxed) + 1,
                                  std::memory_order_relaxed);
    } else {
        fallbackCompletedRequests_.fetch_add(1);
    }
    conn.requestsServed++;
    if (streamedResponse || !keepAlive) return 0;
    if (consumed < requestView.size()) {
        if (requestFromRaw) {
            rawRequest.erase(0, consumed);
        } else {
            rawRequest.assign(requestView.data() + consumed, requestView.size() - consumed);
        }
    } else {
        rawRequest.clear();
    }
    return 1;
#else
    (void)conn;
    return 0;
#endif
}

bool HTTPServer::bindAndListen() {
#ifdef __linux__
    if (serverSocket_.load() >= 0) return true;
    int boundSocket = -1;
    if (!unixPath_.empty()) {
        if (unixPath_.size() >= sizeof(sockaddr_un::sun_path)) {
            throw std::runtime_error("Unix HTTP socket path is too long");
        }
        int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) throw std::runtime_error("Failed to create Unix HTTP socket");
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, unixPath_.c_str(), unixPath_.size() + 1);
        ::unlink(unixPath_.c_str());
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
            ::close(fd);
            throw std::runtime_error("Failed to bind Unix HTTP socket: " + unixPath_);
        }
        if (::listen(fd, 128) < 0) {
            ::close(fd);
            throw std::runtime_error("Failed to listen on Unix HTTP socket: " + unixPath_);
        }
        boundSocket = fd;
    } else {
        if (port_ < 0 || port_ > 65535) {
            throw std::runtime_error("Invalid HTTP server port: " + nevaarize::formatDecimal(port_));
        }
        std::vector<nevaarize::stdlib::ResolvedEndpoint> endpoints =
            nevaarize::stdlib::resolveHostAddresses(bindAddress_, port_, true);
        if (endpoints.empty()) {
            throw std::runtime_error("Failed to resolve HTTP bind address: " + bindAddress_);
        }
        for (const auto& endpoint : endpoints) {
            int fd = ::socket(endpoint.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd < 0) continue;
            int opt = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
            const sockaddr* address = reinterpret_cast<const sockaddr*>(&endpoint.address);
            if (::bind(fd, address, endpoint.length) != 0) {
                ::close(fd);
                continue;
            }
            if (port_ == 0) {
                sockaddr_storage boundAddr{};
                socklen_t boundLen = sizeof(boundAddr);
                if (::getsockname(fd, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen) == 0) {
                    if (boundAddr.ss_family == AF_INET) {
                        port_ = static_cast<int>(ntohs(reinterpret_cast<sockaddr_in*>(&boundAddr)->sin_port));
                    } else if (boundAddr.ss_family == AF_INET6) {
                        port_ = static_cast<int>(ntohs(reinterpret_cast<sockaddr_in6*>(&boundAddr)->sin6_port));
                    }
                }
            }
            if (::listen(fd, 128) < 0) {
                ::close(fd);
                continue;
            }
            boundSocket = fd;
            break;
        }
        if (boundSocket < 0) {
            throw std::runtime_error("Failed to bind HTTP server to " + bindAddress_ + ":" + nevaarize::formatDecimal(port_));
        }
    }
    serverSocket_.store(boundSocket);
    if (wakePipeRead_ < 0 || wakePipeWrite_ < 0) {
        int pipeFds[2] = {-1, -1};
        if (::pipe(pipeFds) == 0) {
            ::fcntl(pipeFds[0], F_SETFL, O_NONBLOCK);
            ::fcntl(pipeFds[1], F_SETFL, O_NONBLOCK);
            wakePipeRead_ = pipeFds[0];
            wakePipeWrite_ = pipeFds[1];
        }
    }
    startWorkers();
    running_.store(true);
    return true;
#else
    throw std::runtime_error("HTTP server only supported on Linux");
#endif
}

void HTTPServer::acceptLoop() {
#ifdef __linux__
    const int epfd = ::epoll_create1(EPOLL_CLOEXEC);
    if (epfd < 0) {
        return;
    }
    epollFd_.store(epfd, std::memory_order_release);
    auto armFd = [&](int fd, uint32_t events) -> bool {
        epoll_event event{};
        event.events = events;
        event.data.fd = fd;
        return ::epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &event) == 0;
    };
    auto disarmFd = [&](int fd) {
        ::epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
    };
    int listener = serverSocket_.load(std::memory_order_acquire);
    if (listener >= 0) armFd(listener, EPOLLIN);
    if (wakePipeRead_ >= 0) armFd(wakePipeRead_, EPOLLIN);

    epoll_event events[128];
    while (running_.load(std::memory_order_acquire)) {
        int ready = ::epoll_wait(epfd, events, 128, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) continue;
        for (int i = 0; i < ready; ++i) {
            const int fd = events[i].data.fd;
            if (wakePipeRead_ >= 0 && fd == wakePipeRead_) {
                char drain[64];
                while (::read(wakePipeRead_, drain, sizeof(drain)) > 0) {}
                continue;
            }
            const int currentListener = serverSocket_.load(std::memory_order_acquire);
            if (currentListener >= 0 && fd == currentListener && (events[i].events & EPOLLIN)) {
                nevaarize::ResourceBudget::instance().refreshIfDue();
                size_t maxConnections = nevaarize::httpMaxConnectionsLimit();
                sockaddr_storage clientAddr{};
                socklen_t clientLen = sizeof(clientAddr);
                int clientSocket = ::accept4(currentListener, reinterpret_cast<sockaddr*>(&clientAddr),
                                             &clientLen, SOCK_CLOEXEC);
                if (clientSocket < 0) continue;
                int nodelay = 1;
                ::setsockopt(clientSocket, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
                constexpr int64_t kReceivePollTimeoutMs = 50;
                int64_t sliceMs = readTimeoutMs_ > 0 ? std::min<int64_t>(readTimeoutMs_, kReceivePollTimeoutMs)
                                                     : kReceivePollTimeoutMs;
                timeval tv{};
                tv.tv_sec = static_cast<time_t>(sliceMs / 1000);
                tv.tv_usec = static_cast<suseconds_t>((sliceMs % 1000) * 1000);
                ::setsockopt(clientSocket, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                if (writeTimeoutMs_ > 0) {
                    timeval wtv{};
                    wtv.tv_sec = static_cast<time_t>(writeTimeoutMs_ / 1000);
                    wtv.tv_usec = static_cast<suseconds_t>((writeTimeoutMs_ % 1000) * 1000);
                    ::setsockopt(clientSocket, SOL_SOCKET, SO_SNDTIMEO, &wtv, sizeof(wtv));
                }
                acceptedClients_.fetch_add(1);
                int64_t activeSlot = activeClients_.fetch_add(1);
                if (maxConnections != 0 && activeSlot >= static_cast<int64_t>(maxConnections)) {
                    activeClients_.fetch_sub(1);
                    rejectedRequests_.fetch_add(1);
                    HTTPResponse res;
                    res.setStatus(503, "Service Unavailable");
                    res.setJSON("{\"error\":\"Server overloaded\"}");
                    std::string payload = res.build();
                    size_t sent = sendAllWithTimeout(clientSocket, payload.data(), payload.size(), writeTimeoutMs_);
                    if (sent > 0) fallbackBytesOut_.fetch_add(static_cast<int64_t>(sent));
                    ::shutdown(clientSocket, SHUT_WR);
                    const int64_t drainDeadline = steadyNowMs() + 100;
                    char drainBuffer[2048];
                    while (steadyNowMs() < drainDeadline) {
                        int waitMs = static_cast<int>(std::min<int64_t>(drainDeadline - steadyNowMs(), 25));
                        if (waitMs <= 0) break;
                        pollfd drainPfd{};
                        drainPfd.fd = clientSocket;
                        drainPfd.events = POLLIN;
                        int drainReady = ::poll(&drainPfd, 1, waitMs);
                        if (drainReady < 0) {
                            if (errno == EINTR) continue;
                            break;
                        }
                        if (drainReady == 0) break;
                        ssize_t drained = socketRecv(clientSocket, drainBuffer, sizeof(drainBuffer));
                        if (drained <= 0) {
                            if (drained < 0 && errno == EINTR) continue;
                            break;
                        }
                    }
                    ::close(clientSocket);
                    continue;
                }
                auto connection = std::make_shared<ClientConnection>();
                connection->fd = clientSocket;
                connection->rawRequest.reserve(256);
                if (!scheduleIdle(connection)) {
                    activeClients_.fetch_sub(1);
                    rejectedRequests_.fetch_add(1);
                    closeConnection(*connection);
                    clientsCv_.notify_all();
                }
                continue;
            }
            std::shared_ptr<ClientConnection> connection;
            {
                std::lock_guard<std::mutex> lock(idleMutex_);
                auto it = idleConnections_.find(fd);
                if (it != idleConnections_.end()) {
                    connection = std::move(it->second);
                    idleConnections_.erase(it);
                }
            }
            if (!connection) continue;
            disarmFd(fd);
            if (!enqueueConnection(std::move(connection))) {
                activeClients_.fetch_sub(1);
                rejectedRequests_.fetch_add(1);
                clientsCv_.notify_all();
            }
        }
    }
    epollFd_.store(-1, std::memory_order_release);
    ::close(epfd);
    nevaarize::releaseThreadGC();
#else
    while (running_.load()) {}
    nevaarize::releaseThreadGC();
#endif
}

void HTTPServer::run() {
    if (serverThread_.joinable()) {
        serverThread_.join();
        return;
    }
    if (!running_.load() && serverSocket_.load() < 0) {
        bindAndListen();
    }
    acceptLoop();
}

bool HTTPServer::startAsync() {
    if (running_.load() && serverThread_.joinable()) {
        return true;
    }
    if (serverSocket_.load() < 0) {
        bindAndListen();
    }
    serverThread_ = std::thread(&HTTPServer::acceptLoop, this);
    return true;
}

void HTTPServer::stop() {
    running_.store(false);
    wakePoller();
#ifdef __linux__
    int sock = serverSocket_.exchange(-1, std::memory_order_acq_rel);
    if (sock >= 0) {
        ::shutdown(sock, SHUT_RDWR);
    }
#else
    int sock = -1;
#endif
    if (serverThread_.joinable()) {
        serverThread_.join();
    }
#ifdef __linux__
    if (sock >= 0) {
        ::close(sock);
    }
#endif
    std::unordered_map<int, std::shared_ptr<ClientConnection>> idleToClose;
    {
        std::lock_guard<std::mutex> lock(idleMutex_);
        idleToClose.swap(idleConnections_);
    }
    for (auto& entry : idleToClose) {
        if (!entry.second) continue;
        closeConnection(*entry.second);
        activeClients_.fetch_sub(1);
    }
    if (!idleToClose.empty()) clientsCv_.notify_all();
    {
        std::unique_lock<std::mutex> lock(clientsMutex_);
        clientsCv_.wait(lock, [this]() { return activeClients_.load() == 0; });
    }
    stopWorkers();
    if (wakePipeRead_ >= 0) { ::close(wakePipeRead_); wakePipeRead_ = -1; }
    if (wakePipeWrite_ >= 0) { ::close(wakePipeWrite_); wakePipeWrite_ = -1; }
}

// JSON utilities
namespace JSON {

std::unordered_map<std::string, std::string> parse(const std::string& json) {
    std::unordered_map<std::string, std::string> result;

    // Simple JSON parser (handles flat objects only)
    size_t pos = json.find('{');
    if (pos == std::string::npos) return result;

    std::string content = json.substr(pos + 1);
    pos = content.rfind('}');
    if (pos != std::string::npos) {
        content = content.substr(0, pos);
    }

    // Parse key-value pairs
    size_t i = 0;
    while (i < content.size()) {
        // Skip whitespace
        while (i < content.size() && (content[i] == ' ' || content[i] == '\n' || content[i] == '\t')) ++i;

        // Find key
        if (i >= content.size() || content[i] != '"') break;
        ++i;
        size_t keyStart = i;
        while (i < content.size() && content[i] != '"') ++i;
        std::string key = content.substr(keyStart, i - keyStart);
        ++i;

        // Skip colon
        while (i < content.size() && content[i] != ':') ++i;
        ++i;
        while (i < content.size() && content[i] == ' ') ++i;

        // Find value
        std::string value;
        if (i < content.size() && content[i] == '"') {
            ++i;
            size_t valStart = i;
            while (i < content.size() && content[i] != '"') ++i;
            value = content.substr(valStart, i - valStart);
            ++i;
        } else if (i < content.size() && content[i] == '[') {
            // Array - capture as string
            size_t valStart = i;
            int depth = 1;
            ++i;
            while (i < content.size() && depth > 0) {
                if (content[i] == '[') ++depth;
                else if (content[i] == ']') --depth;
                ++i;
            }
            value = content.substr(valStart, i - valStart);
        } else {
            // Number or boolean
            size_t valStart = i;
            while (i < content.size() && content[i] != ',' && content[i] != '}') ++i;
            value = content.substr(valStart, i - valStart);
            // Trim
            while (!value.empty() && (value.back() == ' ' || value.back() == '\n')) {
                value.pop_back();
            }
        }

        result[key] = value;

        // Skip comma
        while (i < content.size() && content[i] != ',') ++i;
        ++i;
    }

    return result;
}

std::string stringify(const std::unordered_map<std::string, std::string>& obj) {
    std::string out = "{";

    bool first = true;
    for (const auto& [key, value] : obj) {
        if (!first) out += ", ";
        first = false;
        out += "\"";
        out += key;
        out += "\": ";

        // Check if value looks like a number
        bool isNumber = !value.empty() && (nevaarize::ascii::isDigit(value[0]) || value[0] == '-');
        if (value == "true" || value == "false" || value == "null" || isNumber) {
            out += value;
        } else {
            out += "\"";
            out += value;
            out += "\"";
        }
    }

    out += "}";
    return out;
}

std::string object(std::initializer_list<std::pair<std::string, std::string>> pairs) {
    std::unordered_map<std::string, std::string> obj;
    for (const auto& p : pairs) {
        obj[p.first] = p.second;
    }
    return stringify(obj);
}

} // namespace JSON

} // namespace nevaarize
