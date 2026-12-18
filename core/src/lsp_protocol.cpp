#include "lsp_protocol.hpp"

#include <string>
#include <string_view>

namespace nevaarize {
namespace lsp {

std::string jsonQuote(std::string_view value) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (unsigned char ch : value) {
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
                    out.push_back(kHex[(ch >> 4) & 0x0F]);
                    out.push_back(kHex[ch & 0x0F]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string stripAnsi(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    size_t index = 0;
    while (index < value.size()) {
        unsigned char ch = static_cast<unsigned char>(value[index]);
        if (ch == 0x1B && index + 1 < value.size() && value[index + 1] == '[') {
            index += 2;
            while (index < value.size()) {
                unsigned char cursor = static_cast<unsigned char>(value[index]);
                if (cursor >= 0x40 && cursor <= 0x7E) {
                    ++index;
                    break;
                }
                ++index;
            }
            continue;
        }
        out.push_back(static_cast<char>(ch));
        ++index;
    }
    return out;
}

std::string trimWhitespace(std::string value) {
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end) {
        char ch = value[begin];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') break;
        ++begin;
    }
    while (end > begin) {
        char ch = value[end - 1];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') break;
        --end;
    }
    return value.substr(begin, end - begin);
}

} // namespace lsp
} // namespace nevaarize
