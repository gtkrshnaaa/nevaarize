#include "time_iso.hpp"

#include <cstdio>
#include "numeric_text.hpp"
#include <string>

namespace nevaarize {
namespace stdlib {

namespace {

constexpr int64_t kMillisPerDay = 86400000LL;
constexpr int64_t kMaxEpochMs = 253402300799999LL;

bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int daysInMonth(int year, int month) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && isLeapYear(year)) return 29;
    return days[month - 1];
}

int parseDigits(const std::string& text, size_t offset, size_t count) {
    if (offset + count > text.size()) return -1;
    int value = 0;
    for (size_t i = 0; i < count; ++i) {
        char ch = text[offset + i];
        if (ch < '0' || ch > '9') return -1;
        value = value * 10 + (ch - '0');
    }
    return value;
}

int64_t daysFromCivil(int year, unsigned month, unsigned day) {
    int y = year - (month <= 2 ? 1 : 0);
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = static_cast<unsigned>(y - static_cast<int>(era * 400));
    unsigned doy = (153U * (month + (month > 2 ? -3U : 9U)) + 2U) / 5U + day - 1U;
    unsigned doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    return era * 146097LL + static_cast<int64_t>(doe) - 719468LL;
}

void civilFromDays(int64_t days, int& year, unsigned& month, unsigned& day) {
    int64_t z = days + 719468LL;
    int64_t era = (z >= 0 ? z : z - 146096LL) / 146097LL;
    unsigned doe = static_cast<unsigned>(z - era * 146097LL);
    unsigned yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
    int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    unsigned doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    unsigned mp = (5U * doy + 2U) / 153U;
    day = doy - (153U * mp + 2U) / 5U + 1U;
    month = mp < 10U ? mp + 3U : mp - 9U;
    year = y + (month <= 2 ? 1 : 0);
}

} // namespace

int64_t parseIso8601UtcMillis(const std::string& text) {
    if (text.size() < 20) return -1;
    int year = parseDigits(text, 0, 4);
    if (year < 1970 || year > 9999) return -1;
    if (text[4] != '-' || text[7] != '-') return -1;
    if (text[10] != 'T' && text[10] != 't') return -1;
    if (text[13] != ':' || text[16] != ':') return -1;
    int month = parseDigits(text, 5, 2);
    int day = parseDigits(text, 8, 2);
    int hour = parseDigits(text, 11, 2);
    int minute = parseDigits(text, 14, 2);
    int second = parseDigits(text, 17, 2);
    if (month < 1 || month > 12 || day < 1 || day > daysInMonth(year, month)) return -1;
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return -1;
    size_t index = 19;
    int millis = 0;
    if (index < text.size() && text[index] == '.') {
        ++index;
        size_t start = index;
        while (index < text.size() && text[index] >= '0' && text[index] <= '9') ++index;
        size_t digits = index - start;
        if (digits == 0 || digits > 9) return -1;
        std::string fraction = text.substr(start, digits);
        if (fraction.size() < 3) fraction.append(3 - fraction.size(), '0');
        millis = (fraction[0] - '0') * 100 + (fraction[1] - '0') * 10 + (fraction[2] - '0');
    }
    if (index >= text.size()) return -1;
    int64_t offsetMillis = 0;
    char zone = text[index];
    if (zone == 'Z' || zone == 'z') {
        ++index;
        if (index != text.size()) return -1;
    } else if (zone == '+' || zone == '-') {
        if (index + 6 != text.size() || text[index + 3] != ':') return -1;
        int offsetHour = parseDigits(text, index + 1, 2);
        int offsetMinute = parseDigits(text, index + 4, 2);
        if (offsetHour < 0 || offsetHour > 23 || offsetMinute < 0 || offsetMinute > 59) return -1;
        offsetMillis = static_cast<int64_t>(offsetHour) * 3600000LL +
                       static_cast<int64_t>(offsetMinute) * 60000LL;
        if (zone == '-') offsetMillis = -offsetMillis;
    } else {
        return -1;
    }
    int64_t days = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    int64_t localMillis = days * kMillisPerDay +
        static_cast<int64_t>(hour) * 3600000LL +
        static_cast<int64_t>(minute) * 60000LL +
        static_cast<int64_t>(second) * 1000LL +
        millis;
    int64_t epochMillis = localMillis - offsetMillis;
    if (epochMillis < 0 || epochMillis > kMaxEpochMs) return -1;
    return epochMillis;
}

std::string formatIso8601UtcMillis(int64_t epochMs) {
    if (epochMs < 0 || epochMs > kMaxEpochMs) return "";
    int64_t days = epochMs / kMillisPerDay;
    int64_t remainder = epochMs % kMillisPerDay;
    int year = 0;
    unsigned month = 0;
    unsigned day = 0;
    civilFromDays(days, year, month, day);
    unsigned hour = static_cast<unsigned>(remainder / 3600000LL);
    remainder %= 3600000LL;
    unsigned minute = static_cast<unsigned>(remainder / 60000LL);
    remainder %= 60000LL;
    unsigned second = static_cast<unsigned>(remainder / 1000LL);
    unsigned millis = static_cast<unsigned>(remainder % 1000LL);
    auto pad = [](std::string& out, int value, int width) {
        char digits[16];
        int count = 0;
        if (value == 0) digits[count++] = '0';
        else while (value > 0) { digits[count++] = static_cast<char>('0' + value % 10); value /= 10; }
        for (int i = count; i < width; ++i) out += '0';
        while (count > 0) out += digits[--count];
    };
    std::string out;
    out.reserve(24);
    pad(out, year, 4);
    out += '-';
    pad(out, static_cast<int>(month), 2);
    out += '-';
    pad(out, static_cast<int>(day), 2);
    out += 'T';
    pad(out, static_cast<int>(hour), 2);
    out += ':';
    pad(out, static_cast<int>(minute), 2);
    out += ':';
    pad(out, static_cast<int>(second), 2);
    out += '.';
    pad(out, static_cast<int>(millis), 3);
    out += 'Z';
    return out;
}

} // namespace stdlib
} // namespace nevaarize
