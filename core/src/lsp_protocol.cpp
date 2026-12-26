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

int hexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::string localPathFromUri(const std::string& uri) {
    if (uri.rfind("file://", 0) != 0) return "<lsp>";
    std::string rest = uri.substr(7);
    if (rest.compare(0, 9, "localhost") == 0 &&
        (rest.size() == 9 || rest[9] == '/')) {
        rest = rest.substr(9);
    }
    if (rest.empty() || rest[0] != '/') return "<lsp>";
    size_t end = rest.find_first_of("?#");
    if (end != std::string::npos) rest.resize(end);
    std::string decoded;
    decoded.reserve(rest.size());
    size_t index = 0;
    while (index < rest.size()) {
        char ch = rest[index];
        if (ch == '%' && index + 2 < rest.size()) {
            int high = hexDigit(rest[index + 1]);
            int low = hexDigit(rest[index + 2]);
            if (high >= 0 && low >= 0) {
                char byte = static_cast<char>((high << 4) | low);
                if (byte == '\0') return "<lsp>";
                decoded.push_back(byte);
                index += 3;
                continue;
            }
        }
        if (ch == '\0') return "<lsp>";
        decoded.push_back(ch);
        ++index;
    }
    return decoded.empty() ? "<lsp>" : decoded;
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
