/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * time_format.hpp - Compact C-locale strftime-compatible formatter.
 */

#ifndef NEVAARIZE_TIME_FORMAT_HPP
#define NEVAARIZE_TIME_FORMAT_HPP

#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>

namespace nevaarize::time_format {

inline void appendPadded(std::string& out, int64_t value, int width, char pad = '0') {
    bool negative = value < 0;
    uint64_t magnitude = negative ? static_cast<uint64_t>(-(value + 1)) + 1 :
                                    static_cast<uint64_t>(value);
    char digits[32];
    int count = 0;
    do {
        digits[count++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0);
    int total = count + (negative ? 1 : 0);
    if (negative) out.push_back('-');
    while (total < width) {
        out.push_back(pad);
        ++total;
    }
    while (count > 0) out.push_back(digits[--count]);
}

inline bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

inline int dayOfWeek(int year, int month, int day) {
    static constexpr int table[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) --year;
    int result = (year + year / 4 - year / 100 + year / 400 + table[month - 1] + day) % 7;
    return result < 0 ? result + 7 : result;
}

inline int isoWeeksInYear(int year) {
    int jan1 = dayOfWeek(year, 1, 1);
    return (jan1 == 4 || (jan1 == 3 && isLeapYear(year))) ? 53 : 52;
}

inline void appendIsoWeek(const std::tm& tmValue, int& isoYear, int& isoWeek) {
    int year = tmValue.tm_year + 1900;
    int mondayIndex = (tmValue.tm_wday + 6) % 7;
    int week = (tmValue.tm_yday - mondayIndex + 10) / 7;
    isoYear = year;
    if (week < 1) {
        isoYear = year - 1;
        week = isoWeeksInYear(isoYear);
    } else if (week > isoWeeksInYear(year)) {
        isoYear = year + 1;
        week = 1;
    }
    isoWeek = week;
}

inline std::string formatTm(const std::tm& tmValue, const char* format) {
    static constexpr const char* kShortDays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static constexpr const char* kLongDays[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
    };
    static constexpr const char* kShortMonths[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    static constexpr const char* kLongMonths[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    if (!format) return "";
    std::string out;
    int year = tmValue.tm_year + 1900;
    int wday = tmValue.tm_wday >= 0 && tmValue.tm_wday <= 6 ? tmValue.tm_wday : 0;
    int month = tmValue.tm_mon >= 0 && tmValue.tm_mon <= 11 ? tmValue.tm_mon : 0;
    int hour12 = tmValue.tm_hour % 12;
    if (hour12 == 0) hour12 = 12;
    int isoYear = year;
    int isoWeek = 1;
    appendIsoWeek(tmValue, isoYear, isoWeek);
    for (size_t i = 0; format[i] != '\0'; ++i) {
        char ch = format[i];
        if (ch != '%') {
            out.push_back(ch);
            continue;
        }
        ++i;
        if (format[i] == '\0') {
            out.push_back('%');
            break;
        }
        if (format[i] == 'E' || format[i] == 'O') {
            ++i;
            if (format[i] == '\0') {
                out.push_back('%');
                out.push_back(format[i - 1]);
                break;
            }
        }
        char spec = format[i];
        switch (spec) {
            case '%': out.push_back('%'); break;
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'a': out += kShortDays[wday]; break;
            case 'A': out += kLongDays[wday]; break;
            case 'b':
            case 'h': out += kShortMonths[month]; break;
            case 'B': out += kLongMonths[month]; break;
            case 'c':
                out += kShortDays[wday]; out.push_back(' ');
                out += kShortMonths[month]; out.push_back(' ');
                appendPadded(out, tmValue.tm_mday, 2, ' '); out.push_back(' ');
                appendPadded(out, tmValue.tm_hour, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_min, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_sec, 2); out.push_back(' ');
                appendPadded(out, year, 4); break;
            case 'C': appendPadded(out, year / 100, 2); break;
            case 'd': appendPadded(out, tmValue.tm_mday, 2); break;
            case 'D':
                appendPadded(out, month + 1, 2); out.push_back('/');
                appendPadded(out, tmValue.tm_mday, 2); out.push_back('/');
                appendPadded(out, (year % 100 + 100) % 100, 2); break;
            case 'e': appendPadded(out, tmValue.tm_mday, 2, ' '); break;
            case 'F':
                appendPadded(out, year, 4); out.push_back('-');
                appendPadded(out, month + 1, 2); out.push_back('-');
                appendPadded(out, tmValue.tm_mday, 2); break;
            case 'g': appendPadded(out, (isoYear % 100 + 100) % 100, 2); break;
            case 'G': appendPadded(out, isoYear, 4); break;
            case 'H': appendPadded(out, tmValue.tm_hour, 2); break;
            case 'I': appendPadded(out, hour12, 2); break;
            case 'j': appendPadded(out, tmValue.tm_yday + 1, 3); break;
            case 'k': appendPadded(out, tmValue.tm_hour, 2, ' '); break;
            case 'l': appendPadded(out, hour12, 2, ' '); break;
            case 'm': appendPadded(out, month + 1, 2); break;
            case 'M': appendPadded(out, tmValue.tm_min, 2); break;
            case 'p': out += tmValue.tm_hour < 12 ? "AM" : "PM"; break;
            case 'P': out += tmValue.tm_hour < 12 ? "am" : "pm"; break;
            case 'r':
                appendPadded(out, hour12, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_min, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_sec, 2); out.push_back(' ');
                out += tmValue.tm_hour < 12 ? "AM" : "PM"; break;
            case 'R':
                appendPadded(out, tmValue.tm_hour, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_min, 2); break;
            case 's': {
                std::tm copy = tmValue;
                std::time_t epoch = std::mktime(&copy);
                appendPadded(out, static_cast<int64_t>(epoch), 1); break;
            }
            case 'S': appendPadded(out, tmValue.tm_sec, 2); break;
            case 'T':
                appendPadded(out, tmValue.tm_hour, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_min, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_sec, 2); break;
            case 'u': appendPadded(out, wday == 0 ? 7 : wday, 1); break;
            case 'U': appendPadded(out, (tmValue.tm_yday + 7 - wday) / 7, 2); break;
            case 'V': appendPadded(out, isoWeek, 2); break;
            case 'w': appendPadded(out, wday, 1); break;
            case 'W': appendPadded(out, (tmValue.tm_yday + 7 - ((wday + 6) % 7)) / 7, 2); break;
            case 'x':
                appendPadded(out, month + 1, 2); out.push_back('/');
                appendPadded(out, tmValue.tm_mday, 2); out.push_back('/');
                appendPadded(out, (year % 100 + 100) % 100, 2); break;
            case 'X':
                appendPadded(out, tmValue.tm_hour, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_min, 2); out.push_back(':');
                appendPadded(out, tmValue.tm_sec, 2); break;
            case 'y': appendPadded(out, (year % 100 + 100) % 100, 2); break;
            case 'Y': appendPadded(out, year, 4); break;
            case 'z': {
#if defined(__GLIBC__) || defined(__USE_MISC)
                long offset = tmValue.tm_gmtoff;
                out.push_back(offset < 0 ? '-' : '+');
                long magnitude = offset < 0 ? -offset : offset;
                appendPadded(out, magnitude / 3600, 2);
                appendPadded(out, (magnitude % 3600) / 60, 2);
#else
                out += "+0000";
#endif
                break;
            }
            case 'Z': {
#if defined(__GLIBC__) || defined(__USE_MISC)
                if (tmValue.tm_zone && *tmValue.tm_zone) out += tmValue.tm_zone;
                else out += "UTC";
#else
                out += "UTC";
#endif
                break;
            }
            default:
                out.push_back('%');
                out.push_back(spec);
                break;
        }
    }
    return out;
}

} // namespace nevaarize::time_format

#endif // NEVAARIZE_TIME_FORMAT_HPP
