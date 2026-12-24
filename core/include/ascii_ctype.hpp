#ifndef NEVAARIZE_ASCII_CTYPE_HPP
#define NEVAARIZE_ASCII_CTYPE_HPP

namespace nevaarize::ascii {

constexpr bool isUpper(unsigned char c) { return c >= 'A' && c <= 'Z'; }
constexpr bool isLower(unsigned char c) { return c >= 'a' && c <= 'z'; }
constexpr bool isAlpha(unsigned char c) { return isUpper(c) || isLower(c); }
constexpr bool isDigit(unsigned char c) { return c >= '0' && c <= '9'; }
constexpr bool isAlnum(unsigned char c) { return isAlpha(c) || isDigit(c); }
constexpr bool isXDigit(unsigned char c) {
    return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
constexpr bool isSpace(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}
constexpr bool isPrint(unsigned char c) { return c >= 0x20 && c <= 0x7E; }
constexpr bool isPunct(unsigned char c) {
    return isPrint(c) && c != ' ' && !isAlnum(c);
}
constexpr char toLower(unsigned char c) {
    return static_cast<char>(isUpper(c) ? c - 'A' + 'a' : c);
}
constexpr char toUpper(unsigned char c) {
    return static_cast<char>(isLower(c) ? c - 'a' + 'A' : c);
}

} // namespace nevaarize::ascii

#endif
