#ifndef NEVAARIZE_NUMERIC_TEXT_HPP
#define NEVAARIZE_NUMERIC_TEXT_HPP

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <concepts>

namespace nevaarize {

inline bool parseSignedDecimal(std::string_view text, int64_t& out) {
    if (text.empty()) return false;
    if (text.front() == '+') {
        text.remove_prefix(1);
        if (text.empty() || text.front() == '-') return false;
    }
    int64_t value = 0;
    auto res = std::from_chars(text.data(), text.data() + text.size(), value);
    if (res.ec != std::errc{} || res.ptr != text.data() + text.size()) return false;
    out = value;
    return true;
}

inline bool parseUnsignedDecimal(std::string_view text, uint64_t& out) {
    if (text.empty()) return false;
    if (text.front() == '+') {
        text.remove_prefix(1);
        if (text.empty() || text.front() == '-') return false;
    }
    if (text.front() == '-') return false;
    uint64_t value = 0;
    auto res = std::from_chars(text.data(), text.data() + text.size(), value);
    if (res.ec != std::errc{} || res.ptr != text.data() + text.size()) return false;
    out = value;
    return true;
}

inline bool parseDoubleDecimal(std::string_view text, double& out, bool& outOfRange) {
    outOfRange = false;
    if (text.empty()) return false;
    if (text.front() == '+') {
        text.remove_prefix(1);
        if (text.empty() || text.front() == '-') return false;
    }
    double value = 0.0;
    auto res = std::from_chars(text.data(), text.data() + text.size(), value);
    if (res.ec == std::errc::result_out_of_range) {
        outOfRange = true;
        return false;
    }
    if (res.ec != std::errc{} || res.ptr != text.data() + text.size()) return false;
    out = value;
    return true;
}

inline bool parseDoublePrefix(const char* begin, double& out, const char*& endPtr) {
    if (!begin || !*begin) return false;
    const char* end = begin;
    while (*end) ++end;
    double value = 0.0;
    auto res = std::from_chars(begin, end, value);
    if (res.ec != std::errc{} || res.ptr == begin) return false;
    out = value;
    endPtr = res.ptr;
    return true;
}

template <typename T>
    requires std::integral<T> && (!std::same_as<std::remove_cv_t<T>, bool>)
inline std::string formatDecimal(T value) {
    char buffer[32];
    auto res = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (res.ec != std::errc{}) return "0";
    return std::string(buffer, res.ptr);
}

inline std::string formatInt64Decimal(int64_t value) {
    char buffer[32];
    auto res = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (res.ec != std::errc{}) return "0";
    return std::string(buffer, res.ptr);
}

inline std::string formatUint64Decimal(uint64_t value) {
    char buffer[32];
    auto res = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (res.ec != std::errc{}) return "0";
    return std::string(buffer, res.ptr);
}

inline std::string formatDoubleGeneralDecimal(double value, int precision) {
    char buffer[1024];
    auto res = std::to_chars(buffer, buffer + sizeof(buffer), value,
                             std::chars_format::general, precision);
    if (res.ec != std::errc{}) return "";
    return std::string(buffer, res.ptr);
}

inline std::string formatDoubleFixedDecimal(double value, int precision) {
    char buffer[1024];
    auto res = std::to_chars(buffer, buffer + sizeof(buffer), value,
                             std::chars_format::fixed, precision);
    if (res.ec != std::errc{}) return "";
    return std::string(buffer, res.ptr);
}

template <typename T>
    requires std::floating_point<T>
inline std::string formatDecimal(T value) {
    return formatDoubleFixedDecimal(static_cast<double>(value), 6);
}

} // namespace nevaarize

#endif
