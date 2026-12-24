/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * local_time.hpp - Compact TZif-based local time conversion without libc timezone state.
 */

#ifndef NEVAARIZE_LOCAL_TIME_HPP
#define NEVAARIZE_LOCAL_TIME_HPP

#include "stdio_io.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace nevaarize::local_time {

inline int64_t floorDiv(int64_t value, int64_t divisor) {
    int64_t quotient = value / divisor;
    int64_t remainder = value % divisor;
    if (remainder != 0 && ((remainder < 0) != (divisor < 0))) --quotient;
    return quotient;
}

inline bool isLeapYear(int64_t year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

inline int64_t daysFromCivil(int64_t year, unsigned month, unsigned day) {
    int64_t y = year - (month <= 2 ? 1 : 0);
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = static_cast<unsigned>(y - era * 400);
    unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

inline void civilFromDays(int64_t days, int64_t& year, unsigned& month, unsigned& day) {
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = static_cast<unsigned>(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = static_cast<int64_t>(yoe) + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    year = y + (m <= 2 ? 1 : 0);
    month = m;
    day = d;
}

struct Zone {
    std::vector<int64_t> transitions;
    std::vector<uint8_t> typeIndices;
    std::vector<int32_t> offsets;
    std::vector<uint8_t> dst;
    std::vector<std::string> abbreviations;
    bool valid = false;
};

inline uint32_t readU32(const std::string& data, size_t pos) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(data[pos])) << 24) |
           (static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 1])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 2])) << 8) |
           static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 3]));
}

inline int32_t readI32(const std::string& data, size_t pos) {
    return static_cast<int32_t>(readU32(data, pos));
}

inline uint64_t readU64(const std::string& data, size_t pos) {
    return (static_cast<uint64_t>(readU32(data, pos)) << 32) |
           static_cast<uint64_t>(readU32(data, pos + 4));
}

inline std::string resolveZonePath() {
    const char* tz = std::getenv("TZ");
    if (!tz) return "/etc/localtime";
    if (*tz == '\0') return "";
    const char* name = tz;
    if (*name == ':') ++name;
    if (*name == '/') return std::string(name);
    std::string zone(name);
    if (zone == "UTC" || zone == "GMT" || zone == "Etc/UTC" || zone == "Etc/GMT") {
        return std::string("/usr/share/zoneinfo/") + zone;
    }
    if (zone == "UTC0" || zone == "GMT0" || zone == "UCT0") return "";
    if (zone.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/_+-.") != std::string::npos) {
        return "";
    }
    if (zone.find_first_of("0123456789") != std::string::npos &&
        zone.find('/') == std::string::npos) {
        return "";
    }
    return std::string("/usr/share/zoneinfo/") + zone;
}

inline bool parseTzifBlock(const std::string& data, size_t headerOffset, bool wide,
                           Zone& zone) {
    if (headerOffset + 44 > data.size()) return false;
    if (data.compare(headerOffset, 4, "TZif") != 0) return false;
    size_t p = headerOffset + 20;
    uint32_t ttisgmtcnt = readU32(data, p);
    uint32_t ttisstdcnt = readU32(data, p + 4);
    uint32_t leapcnt = readU32(data, p + 8);
    uint32_t timecnt = readU32(data, p + 12);
    uint32_t typecnt = readU32(data, p + 16);
    uint32_t charcnt = readU32(data, p + 20);
    if (typecnt == 0 || typecnt > 1024 || timecnt > 100000 || charcnt > (1u << 20)) return false;
    size_t timeSize = wide ? 8 : 4;
    size_t leapSize = wide ? 12 : 8;
    size_t pos = headerOffset + 44;
    size_t needed = pos + static_cast<size_t>(timecnt) * (timeSize + 1) +
                    static_cast<size_t>(typecnt) * 6 + charcnt +
                    static_cast<size_t>(leapcnt) * leapSize + ttisstdcnt + ttisgmtcnt;
    if (needed > data.size()) return false;
    zone.transitions.clear();
    zone.typeIndices.clear();
    zone.offsets.clear();
    zone.dst.clear();
    zone.abbreviations.clear();
    zone.transitions.reserve(timecnt);
    zone.typeIndices.reserve(timecnt);
    for (uint32_t i = 0; i < timecnt; ++i) {
        int64_t value = wide ? static_cast<int64_t>(readU64(data, pos))
                             : static_cast<int64_t>(readI32(data, pos));
        zone.transitions.push_back(value);
        pos += timeSize;
    }
    for (uint32_t i = 0; i < timecnt; ++i) {
        uint8_t idx = static_cast<uint8_t>(data[pos++]);
        if (idx >= typecnt) return false;
        zone.typeIndices.push_back(idx);
    }
    struct RawInfo { int32_t offset; uint8_t dst; uint8_t abbrIndex; };
    std::vector<RawInfo> infos;
    infos.reserve(typecnt);
    for (uint32_t i = 0; i < typecnt; ++i) {
        RawInfo info{};
        info.offset = readI32(data, pos);
        info.dst = static_cast<uint8_t>(data[pos + 4]);
        info.abbrIndex = static_cast<uint8_t>(data[pos + 5]);
        pos += 6;
        infos.push_back(info);
    }
    size_t abbrStart = pos;
    for (uint32_t i = 0; i < typecnt; ++i) {
        zone.offsets.push_back(infos[i].offset);
        zone.dst.push_back(infos[i].dst);
        size_t at = abbrStart + infos[i].abbrIndex;
        std::string abbr;
        if (at < abbrStart + charcnt) {
            while (at < abbrStart + charcnt && data[at] != '\0') abbr.push_back(data[at++]);
        }
        zone.abbreviations.push_back(std::move(abbr));
    }
    zone.valid = true;
    return true;
}

inline Zone loadZone() {
    Zone zone;
    std::string path = resolveZonePath();
    if (path.empty()) {
        zone.offsets.push_back(0);
        zone.dst.push_back(0);
        zone.abbreviations.push_back("UTC");
        zone.valid = true;
        return zone;
    }
    std::string data;
    if (!nevaarize::stdio_io::readFile(path, data) || data.size() < 44) {
        zone.offsets.push_back(0);
        zone.dst.push_back(0);
        zone.abbreviations.push_back("UTC");
        zone.valid = true;
        return zone;
    }
    if (data.compare(0, 4, "TZif") != 0) {
        zone.offsets.push_back(0);
        zone.dst.push_back(0);
        zone.abbreviations.push_back("UTC");
        zone.valid = true;
        return zone;
    }
    char version = data[4];
    if (version >= '2') {
        if (data.size() < 88) return zone;
        uint32_t ttisgmtcnt = readU32(data, 20);
        uint32_t ttisstdcnt = readU32(data, 24);
        uint32_t leapcnt = readU32(data, 28);
        uint32_t timecnt = readU32(data, 32);
        uint32_t typecnt = readU32(data, 36);
        uint32_t charcnt = readU32(data, 40);
        size_t firstBlock = static_cast<size_t>(timecnt) * 5 +
                            static_cast<size_t>(typecnt) * 6 + charcnt +
                            static_cast<size_t>(leapcnt) * 8 + ttisstdcnt + ttisgmtcnt;
        size_t secondHeader = 44 + firstBlock;
        if (secondHeader + 44 <= data.size() &&
            parseTzifBlock(data, secondHeader, true, zone)) {
            return zone;
        }
    }
    parseTzifBlock(data, 0, false, zone);
    return zone;
}

inline const Zone& zone() {
    static const Zone cached = loadZone();
    return cached;
}

inline int32_t offsetAt(int64_t epoch, std::string_view* abbreviation = nullptr,
                        bool* isDst = nullptr) {
    const Zone& z = zone();
    if (!z.valid || z.offsets.empty()) {
        if (abbreviation) *abbreviation = "UTC";
        if (isDst) *isDst = false;
        return 0;
    }
    size_t typeIndex = 0;
    if (!z.transitions.empty()) {
        auto it = std::upper_bound(z.transitions.begin(), z.transitions.end(), epoch);
        if (it == z.transitions.begin()) {
            typeIndex = 0;
        } else {
            size_t pos = static_cast<size_t>(it - z.transitions.begin() - 1);
            if (pos < z.typeIndices.size()) typeIndex = z.typeIndices[pos];
        }
    } else {
        for (size_t i = 0; i < z.dst.size(); ++i) {
            if (!z.dst[i]) { typeIndex = i; break; }
        }
    }
    if (typeIndex >= z.offsets.size()) typeIndex = 0;
    if (abbreviation) {
        if (typeIndex < z.abbreviations.size()) *abbreviation = z.abbreviations[typeIndex];
        else *abbreviation = "UTC";
    }
    if (isDst) *isDst = typeIndex < z.dst.size() && z.dst[typeIndex] != 0;
    return z.offsets[typeIndex];
}

inline int32_t offsetForEpoch(int64_t epoch) {
    return offsetAt(epoch);
}

inline std::tm toLocalTm(int64_t epoch) {
    std::string_view abbreviation;
    bool isDst = false;
    int32_t offset = offsetAt(epoch, &abbreviation, &isDst);
    int64_t localSeconds = epoch + offset;
    int64_t days = floorDiv(localSeconds, 86400);
    int64_t secondOfDay = localSeconds - days * 86400;
    int64_t year = 1970;
    unsigned month = 1;
    unsigned day = 1;
    civilFromDays(days, year, month, day);
    std::tm result{};
    result.tm_year = static_cast<int>(year - 1900);
    result.tm_mon = static_cast<int>(month - 1);
    result.tm_mday = static_cast<int>(day);
    result.tm_hour = static_cast<int>(secondOfDay / 3600);
    result.tm_min = static_cast<int>((secondOfDay % 3600) / 60);
    result.tm_sec = static_cast<int>(secondOfDay % 60);
    int weekday = static_cast<int>((days + 4) % 7);
    if (weekday < 0) weekday += 7;
    result.tm_wday = weekday;
    result.tm_yday = static_cast<int>(days - daysFromCivil(year, 1, 1));
    result.tm_isdst = isDst ? 1 : 0;
#if defined(__GLIBC__) || defined(__USE_MISC)
    result.tm_gmtoff = offset;
    result.tm_zone = abbreviation.empty() ? "UTC" : abbreviation.data();
#endif
    return result;
}

inline int64_t epochFromLocalTm(const std::tm& tmValue) {
    int64_t year = static_cast<int64_t>(tmValue.tm_year) + 1900;
    unsigned month = static_cast<unsigned>(tmValue.tm_mon + 1);
    unsigned day = static_cast<unsigned>(tmValue.tm_mday);
    int64_t days = daysFromCivil(year, month, day);
    int64_t seconds = days * 86400 +
                      static_cast<int64_t>(tmValue.tm_hour) * 3600 +
                      static_cast<int64_t>(tmValue.tm_min) * 60 +
                      static_cast<int64_t>(tmValue.tm_sec);
#if defined(__GLIBC__) || defined(__USE_MISC)
    seconds -= static_cast<int64_t>(tmValue.tm_gmtoff);
#endif
    return seconds;
}

} // namespace nevaarize::local_time

#endif
