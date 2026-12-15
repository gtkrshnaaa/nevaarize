/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * JSON.cpp - Nevaarize JSON Standard Library Implementation
 */

#include "json.hpp"
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string_view>

namespace fs = std::filesystem;

namespace nevaarize {
namespace stdlib {

namespace json_internal {

thread_local std::string lastError;

constexpr size_t kMaxJSONBytes = 64ull * 1024ull * 1024ull;
constexpr int kMaxJSONDepth = 512;

void setError(size_t pos, const std::string& message) {
    lastError = "JSON error at byte " + std::to_string(pos) + ": " + message;
}

bool isValidUtf8(const unsigned char* data, size_t len) {
    size_t i = 0;
    while (i < len) {
        unsigned char c = data[i];
        if (c <= 0x7F) {
            i += 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= len || (data[i + 1] & 0xC0) != 0x80) return false;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= len) return false;
            unsigned char c1 = data[i + 1];
            unsigned char c2 = data[i + 2];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 >= 0xA0) return false;
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= len) return false;
            unsigned char c1 = data[i + 1];
            unsigned char c2 = data[i + 2];
            unsigned char c3 = data[i + 3];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 >= 0x90) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JSONParser {
public:
    explicit JSONParser(std::string_view source) : source(source), pos(0), failed(false), depth(0) {}

    Value parse() {
        lastError.clear();
        if (source.size() > kMaxJSONBytes) {
            setError(0, "payload exceeds maximum size");
            return Value::nil();
        }
        if (!isValidUtf8(reinterpret_cast<const unsigned char*>(source.data()), source.size())) {
            setError(0, "invalid UTF-8 input");
            return Value::nil();
        }
        skipWhitespace();
        Value result = parseValue();
        if (failed) return Value::nil();
        skipWhitespace();
        if (pos != source.size()) {
            setError(pos, "unexpected trailing data");
            return Value::nil();
        }
        return result;
    }

private:
    std::string_view source;
    size_t pos;
    bool failed;
    int depth;

    void fail(const std::string& message) {
        if (!failed) setError(pos, message);
        failed = true;
    }

    bool eof() const { return pos >= source.size(); }
    char peek() const { return pos < source.size() ? source[pos] : '\0'; }
    char consume() { return pos < source.size() ? source[pos++] : '\0'; }

    void skipWhitespace() {
        while (pos < source.size()) {
            char c = source[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos;
            } else {
                break;
            }
        }
    }

    bool matchLiteral(std::string_view lit) {
        if (source.substr(pos, lit.size()) == lit) {
            pos += lit.size();
            return true;
        }
        return false;
    }

    Value parseValue() {
        if (failed) return Value::nil();
        skipWhitespace();
        if (eof()) {
            fail("unexpected end of input");
            return Value::nil();
        }
        char c = peek();
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return parseString();
        if (c == 't') {
            if (matchLiteral("true")) return Value::fromBool(true);
            fail("invalid literal");
            return Value::nil();
        }
        if (c == 'f') {
            if (matchLiteral("false")) return Value::fromBool(false);
            fail("invalid literal");
            return Value::nil();
        }
        if (c == 'n') {
            if (matchLiteral("null")) return Value::nil();
            fail("invalid literal");
            return Value::nil();
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("unexpected character");
        return Value::nil();
    }

    Value parseObject() {
        if (++depth > kMaxJSONDepth) {
            --depth;
            fail("maximum nesting depth exceeded");
            return Value::nil();
        }
        consume(); // {
        auto mapInst = std::make_shared<MapInstance>();
        skipWhitespace();
        if (peek() == '}') {
            consume();
            --depth;
            return Value::fromMap(mapInst);
        }
        while (true) {
            skipWhitespace();
            if (peek() != '"') {
                fail("expected object key string");
                --depth;
                return Value::nil();
            }
            Value key = parseString();
            if (failed) {
                --depth;
                return Value::nil();
            }
            skipWhitespace();
            if (consume() != ':') {
                fail("expected ':' after object key");
                --depth;
                return Value::nil();
            }
            Value value = parseValue();
            if (failed) {
                --depth;
                return Value::nil();
            }
            mapInst->entries[key] = value;
            skipWhitespace();
            char next = peek();
            if (next == '}') {
                consume();
                --depth;
                return Value::fromMap(mapInst);
            }
            if (next != ',') {
                fail("expected ',' or '}' in object");
                --depth;
                return Value::nil();
            }
            consume();
        }
    }

    Value parseArray() {
        if (++depth > kMaxJSONDepth) {
            --depth;
            fail("maximum nesting depth exceeded");
            return Value::nil();
        }
        consume(); // [
        std::vector<Value> array;
        skipWhitespace();
        if (peek() == ']') {
            consume();
            --depth;
            return Value::fromArray(std::move(array));
        }
        while (true) {
            Value value = parseValue();
            if (failed) {
                --depth;
                return Value::nil();
            }
            array.push_back(std::move(value));
            skipWhitespace();
            char next = peek();
            if (next == ']') {
                consume();
                --depth;
                return Value::fromArray(std::move(array));
            }
            if (next != ',') {
                fail("expected ',' or ']' in array");
                --depth;
                return Value::nil();
            }
            consume();
        }
    }

    int hexValue(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    }

    bool parseHex4(uint32_t& out) {
        if (pos + 4 > source.size()) return false;
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            int hv = hexValue(source[pos + i]);
            if (hv < 0) return false;
            value = (value << 4) | static_cast<uint32_t>(hv);
        }
        pos += 4;
        out = value;
        return true;
    }

    Value parseString() {
        consume(); // opening quote
        std::string result;
        while (!eof()) {
            unsigned char c = static_cast<unsigned char>(consume());
            if (c == '"') {
                return Value::fromString(std::move(result));
            }
            if (c < 0x20) {
                fail("unescaped control character in string");
                return Value::nil();
            }
            if (c != '\\') {
                result.push_back(static_cast<char>(c));
                continue;
            }
            if (eof()) {
                fail("unterminated escape sequence");
                return Value::nil();
            }
            char esc = consume();
            switch (esc) {
                case '"': result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case '/': result.push_back('/'); break;
                case 'b': result.push_back('\b'); break;
                case 'f': result.push_back('\f'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                case 'u': {
                    uint32_t code = 0;
                    if (!parseHex4(code)) {
                        fail("invalid unicode escape");
                        return Value::nil();
                    }
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        if (pos + 1 >= source.size() || source[pos] != '\\' || source[pos + 1] != 'u') {
                            fail("missing low surrogate");
                            return Value::nil();
                        }
                        pos += 2;
                        uint32_t low = 0;
                        if (!parseHex4(low) || low < 0xDC00 || low > 0xDFFF) {
                            fail("invalid low surrogate");
                            return Value::nil();
                        }
                        uint32_t cp = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                        appendUtf8(result, cp);
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        fail("unexpected low surrogate");
                        return Value::nil();
                    } else {
                        appendUtf8(result, code);
                    }
                    break;
                }
                default:
                    fail("invalid escape character");
                    return Value::nil();
            }
        }
        fail("unterminated string");
        return Value::nil();
    }

    Value parseNumber() {
        size_t start = pos;
        if (peek() == '-') consume();
        if (eof()) {
            fail("invalid number");
            return Value::nil();
        }
        if (peek() == '0') {
            consume();
            if (!eof() && peek() >= '0' && peek() <= '9') {
                fail("leading zero in number");
                return Value::nil();
            }
        } else if (peek() >= '1' && peek() <= '9') {
            while (!eof() && peek() >= '0' && peek() <= '9') consume();
        } else {
            fail("invalid number");
            return Value::nil();
        }
        bool isFloat = false;
        if (!eof() && peek() == '.') {
            isFloat = true;
            consume();
            if (eof() || peek() < '0' || peek() > '9') {
                fail("expected digits after decimal point");
                return Value::nil();
            }
            while (!eof() && peek() >= '0' && peek() <= '9') consume();
        }
        if (!eof() && (peek() == 'e' || peek() == 'E')) {
            isFloat = true;
            consume();
            if (!eof() && (peek() == '+' || peek() == '-')) consume();
            if (eof() || peek() < '0' || peek() > '9') {
                fail("expected digits in exponent");
                return Value::nil();
            }
            while (!eof() && peek() >= '0' && peek() <= '9') consume();
        }
        std::string number(source.substr(start, pos - start));
        try {
            if (isFloat) {
                size_t consumed = 0;
                double value = std::stod(number, &consumed);
                if (consumed != number.size() || !std::isfinite(value)) {
                    fail("invalid floating point number");
                    return Value::nil();
                }
                return Value::fromFloat(value);
            }
            size_t consumed = 0;
            long long value = std::stoll(number, &consumed, 10);
            if (consumed != number.size()) {
                fail("invalid integer number");
                return Value::nil();
            }
            return Value::fromInt(static_cast<int64_t>(value));
        } catch (const std::out_of_range&) {
            fail("number out of range");
            return Value::nil();
        } catch (const std::invalid_argument&) {
            fail("invalid number");
            return Value::nil();
        }
    }
};

} // namespace json_internal

Value parseJSONFile(const std::string& filePath, const std::string& sourceDir) {
    fs::path resolvedPath;
    if (fs::path(filePath).is_absolute()) {
        resolvedPath = filePath;
    } else if (!sourceDir.empty()) {
        resolvedPath = fs::path(sourceDir) / filePath;
    } else {
        resolvedPath = fs::current_path() / filePath;
    }
    resolvedPath = fs::weakly_canonical(resolvedPath);

    if (!fs::exists(resolvedPath)) {
        json_internal::setError(0, "file not found: " + resolvedPath.string());
        return Value::nil();
    }

    std::ifstream file(resolvedPath, std::ios::binary);
    if (!file.is_open()) {
        json_internal::setError(0, "cannot open file: " + resolvedPath.string());
        return Value::nil();
    }

    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return parseJSONString(content);
}

Value parseJSONString(const std::string& jsonContent) {
    json_internal::JSONParser parser{std::string_view(jsonContent)};
    return parser.parse();
}

std::string lastJSONError() {
    return json_internal::lastError;
}

std::unordered_map<std::string, NativeFunction> getJSONLibrary() {
    std::unordered_map<std::string, NativeFunction> funcs;
    funcs["ParseJSON"] = []([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].isString() || !args[0].stringVal) return Value::nil();
        return parseJSONFile(*args[0].stringVal, "");
    };
    funcs["ParseJSONString"] = []([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].isString() || !args[0].stringVal) {
            json_internal::setError(0, "expected JSON string argument");
            return Value::nil();
        }
        return parseJSONString(*args[0].stringVal);
    };
    funcs["IsValid"] = []([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].isString() || !args[0].stringVal) return Value::fromInt(0);
        Value parsed = parseJSONString(*args[0].stringVal);
        return Value::fromInt(lastJSONError().empty() ? 1 : 0);
    };
    funcs["LastError"] = []([[maybe_unused]] Evaluator& eval, const std::vector<Value>&) -> Value {
        return Value::fromString(lastJSONError());
    };
    return funcs;
}

} // namespace stdlib
} // namespace nevaarize
