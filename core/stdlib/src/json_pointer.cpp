#include "json.hpp"

#include <cstddef>
#include <string>

namespace nevaarize {
namespace stdlib {
namespace {

bool parseArrayIndex(const std::string& token, size_t& index) {
    if (token.empty()) return false;
    if (token.size() > 1 && token[0] == '0') return false;
    size_t value = 0;
    for (char ch : token) {
        if (ch < '0' || ch > '9') return false;
        size_t digit = static_cast<size_t>(ch - '0');
        if (value > (static_cast<size_t>(-1) - digit) / 10) return false;
        value = value * 10 + digit;
    }
    index = value;
    return true;
}

Value resolveToken(const Value& current, const std::string& token, size_t offset) {
    if (current.isMap() && current.mapVal) {
        auto it = current.mapVal->entries.find(Value::fromString(token));
        if (it == current.mapVal->entries.end()) {
            setJSONError(offset, "JSON pointer target not found");
            return Value::nil();
        }
        return it->second;
    }
    if (current.isArray() && current.arrayVal) {
        if (token == "-") {
            setJSONError(offset, "JSON pointer '-' does not reference an existing array element");
            return Value::nil();
        }
        size_t index = 0;
        if (!parseArrayIndex(token, index)) {
            setJSONError(offset, "invalid JSON pointer array index");
            return Value::nil();
        }
        if (index >= current.arrayVal->size()) {
            setJSONError(offset, "JSON pointer array index is out of range");
            return Value::nil();
        }
        return (*current.arrayVal)[index];
    }
    setJSONError(offset, "JSON pointer cannot descend into a scalar value");
    return Value::nil();
}

} // namespace

Value jsonPointerGet(const Value& document, const std::string& pointer) {
    clearJSONError();
    if (pointer.empty()) return document;
    if (pointer[0] != '/') {
        setJSONError(0, "JSON pointer must be empty or start with '/'");
        return Value::nil();
    }

    Value current = document;
    size_t pos = 0;
    while (true) {
        ++pos; // Skip the separator before this token.
        size_t tokenStart = pos;
        std::string token;
        token.reserve(32);
        while (pos < pointer.size() && pointer[pos] != '/') {
            if (pointer[pos] == '~') {
                if (pos + 1 >= pointer.size()) {
                    setJSONError(pos, "invalid '~' escape in JSON pointer");
                    return Value::nil();
                }
                char escaped = pointer[pos + 1];
                if (escaped == '0') token.push_back('~');
                else if (escaped == '1') token.push_back('/');
                else {
                    setJSONError(pos, "invalid '~' escape in JSON pointer");
                    return Value::nil();
                }
                pos += 2;
            } else {
                token.push_back(pointer[pos]);
                ++pos;
            }
        }
        current = resolveToken(current, token, tokenStart);
        if (!lastJSONError().empty()) return Value::nil();
        if (pos == pointer.size()) return current;
    }
}

} // namespace stdlib
} // namespace nevaarize
