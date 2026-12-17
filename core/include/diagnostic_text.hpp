/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * diagnostic_text.hpp - Terminal-safe formatting helpers for diagnostics.
 */

#ifndef NEVAARIZE_DIAGNOSTIC_TEXT_HPP
#define NEVAARIZE_DIAGNOSTIC_TEXT_HPP

#include <cstddef>
#include <string>
#include <string_view>

namespace nevaarize::diagnostic_text {

inline std::string describeByte(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    if (u >= 0x20 && u < 0x7f) {
        return std::string("'") + static_cast<char>(c) + "'";
    }
    static const char hex[] = "0123456789ABCDEF";
    std::string out = "byte 0x";
    out.push_back(hex[(u >> 4) & 0xF]);
    out.push_back(hex[u & 0xF]);
    return out;
}

inline std::string sanitize(std::string_view text) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        unsigned char u = static_cast<unsigned char>(ch);
        if (u == '\t' || (u >= 0x20 && u < 0x7f)) {
            out.push_back(ch);
        } else {
            out += "\\x";
            out.push_back(hex[(u >> 4) & 0xF]);
            out.push_back(hex[u & 0xF]);
        }
    }
    return out;
}

inline std::string pointerPrefix(std::string_view line, size_t rawColumnOffset) {
    std::string out;
    size_t limit = rawColumnOffset < line.size() ? rawColumnOffset : line.size();
    out.reserve(limit);
    for (size_t i = 0; i < limit; ++i) {
        unsigned char u = static_cast<unsigned char>(line[i]);
        if (u == '\t') {
            out.push_back('\t');
        } else if (u >= 0x20 && u < 0x7f) {
            out.push_back(' ');
        } else {
            out += "    ";
        }
    }
    return out;
}

} // namespace nevaarize::diagnostic_text

#endif // NEVAARIZE_DIAGNOSTIC_TEXT_HPP
