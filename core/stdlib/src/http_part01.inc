/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * HTTP.cpp - Hardened HTTP/1.1 server implementation.
 */

#include "http.hpp"
#include "harness.hpp"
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

