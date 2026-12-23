/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * JSON.cpp - Nevaarize JSON Standard Library Implementation
 */

#include "json.hpp"
#include "numeric_text.hpp"
#include "harness.hpp"
#include "runtime_policy.hpp"
#include "stdio_io.hpp"
#include "path_util.hpp"
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

namespace json_internal {

thread_local std::string lastError;

inline size_t maxJSONBytes() { return nevaarize::maxJsonBytesLimit(); }
inline size_t maxJSONDepth() { return nevaarize::maxJsonDepthLimit(); }

void setError(size_t pos, const std::string& message) {
    lastError = "JSON error at byte " + nevaarize::formatDecimal(pos) + ": " + message;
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
    explicit JSONParser(std::string_view source)
        : source(source), pos(0), failed(false), depth(0), depthLimit(0) {}

    Value parse() {
        lastError.clear();
        size_t byteLimit = maxJSONBytes();
        if (byteLimit != 0 && source.size() > byteLimit) {
            setError(0, "payload exceeds maximum size");
            return Value::nil();
        }
        depthLimit = maxJSONDepth();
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
    size_t depthLimit;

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
        if (pos + lit.size() <= source.size() &&
            std::memcmp(source.data() + pos, lit.data(), lit.size()) == 0) {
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
        if (depthLimit != 0 && static_cast<size_t>(++depth) > depthLimit) {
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
        if (depthLimit != 0 && static_cast<size_t>(++depth) > depthLimit) {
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
        ++pos; // opening quote
        std::string result;
        const char* raw = source.data();
        size_t chunkStart = pos;
        while (pos < source.size()) {
            unsigned char c = static_cast<unsigned char>(raw[pos]);
            if (c == '"') {
                if (pos > chunkStart) result.append(raw + chunkStart, pos - chunkStart);
                ++pos;
                return Value::fromString(std::move(result));
            }
            if (c < 0x20) {
                fail("unescaped control character in string");
                return Value::nil();
            }
            if (c == '\\') {
                if (pos > chunkStart) result.append(raw + chunkStart, pos - chunkStart);
                ++pos;
                if (pos >= source.size()) {
                    fail("unterminated escape sequence");
                    return Value::nil();
                }
                char esc = raw[pos++];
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
                            if (pos + 1 >= source.size() || raw[pos] != '\\' || raw[pos + 1] != 'u') {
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
                chunkStart = pos;
                continue;
            }
            if (c < 0x80) {
                ++pos;
                continue;
            }
            size_t seqStart = pos;
            size_t seqLen = 0;
            if (c >= 0xC2 && c <= 0xDF) {
                if (pos + 1 < source.size() &&
                    (static_cast<unsigned char>(raw[pos + 1]) & 0xC0) == 0x80) {
                    seqLen = 2;
                }
            } else if (c >= 0xE0 && c <= 0xEF) {
                if (pos + 2 < source.size()) {
                    unsigned char c1 = static_cast<unsigned char>(raw[pos + 1]);
                    unsigned char c2 = static_cast<unsigned char>(raw[pos + 2]);
                    if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 &&
                        !(c == 0xE0 && c1 < 0xA0) && !(c == 0xED && c1 >= 0xA0)) {
                        seqLen = 3;
                    }
                }
            } else if (c >= 0xF0 && c <= 0xF4) {
                if (pos + 3 < source.size()) {
                    unsigned char c1 = static_cast<unsigned char>(raw[pos + 1]);
                    unsigned char c2 = static_cast<unsigned char>(raw[pos + 2]);
                    unsigned char c3 = static_cast<unsigned char>(raw[pos + 3]);
                    if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 &&
                        (c3 & 0xC0) == 0x80 &&
                        !(c == 0xF0 && c1 < 0x90) && !(c == 0xF4 && c1 >= 0x90)) {
                        seqLen = 4;
                    }
                }
            }
            if (seqLen == 0) {
                pos = seqStart;
                fail("invalid UTF-8 input");
                return Value::nil();
            }
            pos += seqLen;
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
        const char* begin = source.data() + start;
        const char* end = source.data() + pos;
        if (isFloat) {
            double value = 0.0;
            auto status = nevaarize::stdio_io::parseDecimalDouble(
                std::string_view(begin, static_cast<size_t>(end - begin)), value);
            if (status == nevaarize::stdio_io::DoubleParseStatus::OutOfRange) {
                fail("number out of range");
                return Value::nil();
            }
            if (status != nevaarize::stdio_io::DoubleParseStatus::Ok || !std::isfinite(value)) {
                fail("invalid floating point number");
                return Value::nil();
            }
            return Value::fromFloat(value);
        }
        int64_t value = 0;
        auto result = std::from_chars(begin, end, value);
        if (result.ec == std::errc::result_out_of_range) {
            fail("number out of range");
            return Value::nil();
        }
        if (result.ec != std::errc() || result.ptr != end) {
            fail("invalid integer number");
            return Value::nil();
        }
        return Value::fromInt(value);
    }
};

} // namespace json_internal

Value parseJSONFile(const std::string& filePath, const std::string& sourceDir) {
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) {
        json_internal::setError(0, "filesystem read capability denied");
        return Value::nil();
    }
    std::string resolvedPath;
    if (nevaarize::path_util::isAbsolute(filePath)) {
        resolvedPath = filePath;
    } else if (!sourceDir.empty()) {
        resolvedPath = nevaarize::path_util::joinPath(sourceDir, filePath);
    } else {
        resolvedPath = nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), filePath);
    }
    resolvedPath = nevaarize::path_util::weaklyCanonical(resolvedPath);

    if (!nevaarize::path_util::exists(resolvedPath)) {
        json_internal::setError(0, "file not found: " + resolvedPath);
        return Value::nil();
    }

    std::string content;
    if (!nevaarize::stdio_io::readFile(resolvedPath, content)) {
        json_internal::setError(0, "cannot open file: " + resolvedPath);
        return Value::nil();
    }
    return parseJSONString(content);
}

Value parseJSONString(const std::string& jsonContent) {
    json_internal::JSONParser parser{std::string_view(jsonContent)};
    return parser.parse();
}

std::string lastJSONError() {
    return json_internal::lastError;
}

void clearJSONError() {
    json_internal::lastError.clear();
}

void setJSONError(size_t pos, const std::string& message) {
    json_internal::setError(pos, message);
}

namespace json_internal {

static Value makeTokenMap(const std::string& type, size_t start, size_t end, size_t next,
                          const Value& value, const std::string& error = "") {
    auto mapInst = std::make_shared<MapInstance>();
    mapInst->entries[Value::fromString("type")] = Value::fromString(type);
    mapInst->entries[Value::fromString("start")] = Value::fromInt(static_cast<int64_t>(start));
    mapInst->entries[Value::fromString("end")] = Value::fromInt(static_cast<int64_t>(end));
    mapInst->entries[Value::fromString("next")] = Value::fromInt(static_cast<int64_t>(next));
    mapInst->entries[Value::fromString("value")] = value;
    if (!error.empty()) {
        mapInst->entries[Value::fromString("error")] = Value::fromString(error);
    }
    return Value::fromMap(mapInst);
}

static int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool decodeStringToken(const std::string& source, size_t quotePos, bool atEOF,
                              size_t& endPos, size_t& nextPos, std::string& decoded,
                              std::string& error, bool& incomplete) {
    size_t i = quotePos + 1;
    incomplete = false;
    decoded.clear();
    while (i < source.size()) {
        unsigned char c = static_cast<unsigned char>(source[i]);
        if (c == '"') {
            endPos = i + 1;
            nextPos = endPos;
            return true;
        }
        if (c < 0x20) {
            error = "unescaped control character in string";
            endPos = i;
            nextPos = i;
            return false;
        }
        if (c != '\\') {
            decoded.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        if (i + 1 >= source.size()) {
            if (!atEOF) {
                incomplete = true;
                endPos = source.size();
                nextPos = quotePos;
                return false;
            }
            error = "unterminated escape sequence";
            endPos = i;
            nextPos = i;
            return false;
        }
        char esc = source[i + 1];
        i += 2;
        switch (esc) {
            case '"': decoded.push_back('"'); break;
            case '\\': decoded.push_back('\\'); break;
            case '/': decoded.push_back('/'); break;
            case 'b': decoded.push_back('\b'); break;
            case 'f': decoded.push_back('\f'); break;
            case 'n': decoded.push_back('\n'); break;
            case 'r': decoded.push_back('\r'); break;
            case 't': decoded.push_back('\t'); break;
            case 'u': {
                if (i + 4 > source.size()) {
                    if (!atEOF) {
                        incomplete = true;
                        endPos = source.size();
                        nextPos = quotePos;
                        return false;
                    }
                    error = "invalid unicode escape";
                    endPos = i;
                    nextPos = i;
                    return false;
                }
                uint32_t code = 0;
                for (int h = 0; h < 4; ++h) {
                    int hv = hexDigit(source[i + h]);
                    if (hv < 0) {
                        error = "invalid unicode escape";
                        endPos = i;
                        nextPos = i;
                        return false;
                    }
                    code = (code << 4) | static_cast<uint32_t>(hv);
                }
                i += 4;
                if (code >= 0xD800 && code <= 0xDBFF) {
                    if (i + 6 > source.size()) {
                        if (!atEOF) {
                            incomplete = true;
                            endPos = source.size();
                            nextPos = quotePos;
                            return false;
                        }
                        error = "missing low surrogate";
                        endPos = i;
                        nextPos = i;
                        return false;
                    }
                    if (source[i] != '\\' || source[i + 1] != 'u') {
                        error = "missing low surrogate";
                        endPos = i;
                        nextPos = i;
                        return false;
                    }
                    uint32_t low = 0;
                    for (int h = 0; h < 4; ++h) {
                        int hv = hexDigit(source[i + 2 + h]);
                        if (hv < 0) {
                            error = "invalid low surrogate";
                            endPos = i;
                            nextPos = i;
                            return false;
                        }
                        low = (low << 4) | static_cast<uint32_t>(hv);
                    }
                    i += 6;
                    if (low < 0xDC00 || low > 0xDFFF) {
                        error = "invalid low surrogate";
                        endPos = i;
                        nextPos = i;
                        return false;
                    }
                    uint32_t cp = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    appendUtf8(decoded, cp);
                } else if (code >= 0xDC00 && code <= 0xDFFF) {
                    error = "unexpected low surrogate";
                    endPos = i;
                    nextPos = i;
                    return false;
                } else {
                    appendUtf8(decoded, code);
                }
                break;
            }
            default:
                error = "invalid escape character";
                endPos = i;
                nextPos = i;
                return false;
        }
    }
    if (!atEOF) {
        incomplete = true;
        endPos = source.size();
        nextPos = quotePos;
        return false;
    }
    error = "unterminated string";
    endPos = source.size();
    nextPos = source.size();
    return false;
}

static Value scanTokenInternal(const std::string& source, size_t offset, bool atEOF) {
    size_t pos = offset;
    while (pos < source.size()) {
        char c = source[pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++pos;
        } else {
            break;
        }
    }
    if (pos >= source.size()) {
        return makeTokenMap("eof", offset, pos, pos, Value::nil());
    }
    size_t start = pos;
    char c = source[pos];
    if (c == '{' || c == '}' || c == '[' || c == ']' || c == ':' || c == ',') {
        std::string type(1, c);
        return makeTokenMap(type, start, start + 1, start + 1, Value::nil());
    }
    if (c == '"') {
        size_t endPos = start;
        size_t nextPos = start;
        std::string decoded;
        std::string error;
        bool incomplete = false;
        if (!decodeStringToken(source, start, atEOF, endPos, nextPos, decoded, error, incomplete)) {
            if (incomplete) {
                return makeTokenMap("incomplete", start, source.size(), nextPos, Value::nil());
            }
            return makeTokenMap("invalid", start, endPos, nextPos, Value::nil(), error);
        }
        return makeTokenMap("string", start, endPos, nextPos, Value::fromString(std::move(decoded)));
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        size_t i = pos;
        bool isFloat = false;
        if (source[i] == '-') ++i;
        if (i >= source.size()) {
            return makeTokenMap("incomplete", start, i, start, Value::nil());
        }
        if (source[i] == '0') {
            ++i;
            if (i < source.size() && source[i] >= '0' && source[i] <= '9') {
                return makeTokenMap("invalid", start, i, i, Value::nil(), "leading zero in number");
            }
        } else if (source[i] >= '1' && source[i] <= '9') {
            while (i < source.size() && source[i] >= '0' && source[i] <= '9') ++i;
        } else {
            return makeTokenMap("invalid", start, i, i, Value::nil(), "invalid number");
        }
        if (i < source.size() && source[i] == '.') {
            isFloat = true;
            ++i;
            if (i >= source.size()) {
                if (!atEOF) return makeTokenMap("incomplete", start, i, start, Value::nil());
                return makeTokenMap("invalid", start, i, i, Value::nil(), "expected digits after decimal point");
            }
            if (source[i] < '0' || source[i] > '9') {
                return makeTokenMap("invalid", start, i, i, Value::nil(), "expected digits after decimal point");
            }
            while (i < source.size() && source[i] >= '0' && source[i] <= '9') ++i;
        }
        if (i < source.size() && (source[i] == 'e' || source[i] == 'E')) {
            isFloat = true;
            ++i;
            if (i < source.size() && (source[i] == '+' || source[i] == '-')) ++i;
            if (i >= source.size()) {
                if (!atEOF) return makeTokenMap("incomplete", start, i, start, Value::nil());
                return makeTokenMap("invalid", start, i, i, Value::nil(), "expected digits in exponent");
            }
            if (source[i] < '0' || source[i] > '9') {
                return makeTokenMap("invalid", start, i, i, Value::nil(), "expected digits in exponent");
            }
            while (i < source.size() && source[i] >= '0' && source[i] <= '9') ++i;
        }
        if (i >= source.size() && !atEOF) {
            return makeTokenMap("incomplete", start, i, start, Value::nil());
        }
        std::string number = source.substr(start, i - start);
        if (isFloat) {
            double value = 0.0;
            bool outOfRange = false;
            if (!nevaarize::parseDoubleDecimal(number, value, outOfRange)) {
                return makeTokenMap("invalid", start, i, i, Value::nil(),
                                    outOfRange ? "number out of range" : "invalid floating point number");
            }
            if (!std::isfinite(value)) {
                return makeTokenMap("invalid", start, i, i, Value::nil(), "invalid floating point number");
            }
            return makeTokenMap("number", start, i, i, Value::fromFloat(value));
        }
        int64_t value = 0;
        if (!nevaarize::parseSignedDecimal(number, value)) {
            return makeTokenMap("invalid", start, i, i, Value::nil(), "number out of range");
        }
        return makeTokenMap("number", start, i, i, Value::fromInt(value));
    }
    std::string lit;
    if (c == 't') lit = "true";
    else if (c == 'f') lit = "false";
    else if (c == 'n') lit = "null";
    if (!lit.empty()) {
        size_t remaining = source.size() - start;
        size_t compareLen = remaining < lit.size() ? remaining : lit.size();
        if (source.compare(start, compareLen, lit, 0, compareLen) != 0) {
            return makeTokenMap("invalid", start, start + compareLen, start + compareLen, Value::nil(), "invalid literal");
        }
        if (remaining < lit.size()) {
            if (!atEOF) return makeTokenMap("incomplete", start, source.size(), start, Value::nil());
            return makeTokenMap("invalid", start, source.size(), source.size(), Value::nil(), "invalid literal");
        }
        Value value = Value::nil();
        if (c == 't') value = Value::fromBool(true);
        else if (c == 'f') value = Value::fromBool(false);
        return makeTokenMap(lit, start, start + lit.size(), start + lit.size(), value);
    }
    return makeTokenMap("invalid", start, start + 1, start + 1, Value::nil(), "unexpected character");
}

} // namespace json_internal

Value scanJSONToken(const std::string& source, size_t offset) {
    return json_internal::scanTokenInternal(source, offset, false);
}

namespace {

struct StreamState {
    std::string buffer;
    size_t scanOffset = 0;
    size_t tokenCount = 0;
    bool started = false;
    int depth = 0;
    bool complete = false;
    bool failed = false;
    std::string error;
};

Value mapGetField(const Value& mapValue, const char* field) {
    if (!mapValue.isMap() || !mapValue.mapVal) return Value::nil();
    auto it = mapValue.mapVal->entries.find(Value::fromString(field));
    if (it == mapValue.mapVal->entries.end()) return Value::nil();
    return it->second;
}

bool onlyWhitespace(const std::string& text, size_t from) {
    for (size_t i = from; i < text.size(); ++i) {
        char c = text[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return false;
    }
    return true;
}

class StreamRegistry {
public:
    static StreamRegistry& instance() {
        static StreamRegistry registry;
        return registry;
    }

    int64_t create() {
        std::lock_guard<std::mutex> lock(mutex);
        size_t handleLimit = nevaarize::maxHandleLimit();
        if (handleLimit != 0 && streams.size() >= handleLimit) return -1;
        int64_t handle = nextHandle++;
        streams.emplace(handle, StreamState{});
        return handle;
    }

    int64_t release(int64_t handle) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = streams.find(handle);
        if (it == streams.end()) return 0;
        streams.erase(it);
        return 1;
    }

    int64_t reset(int64_t handle) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = streams.find(handle);
        if (it == streams.end()) return -1;
        it->second = StreamState{};
        return 1;
    }

    int64_t feed(int64_t handle, const std::string& chunk) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = streams.find(handle);
        if (it == streams.end()) return -1;
        StreamState& state = it->second;
        if (state.failed) return -1;
        if (state.complete) {
            for (char c : chunk) {
                if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                    state.failed = true;
                    state.error = "unexpected trailing data";
                    return -1;
                }
            }
            return 1;
        }
        size_t byteLimit = json_internal::maxJSONBytes();
        if (chunk.size() > std::numeric_limits<size_t>::max() - state.buffer.size() ||
            (byteLimit != 0 && state.buffer.size() + chunk.size() > byteLimit)) {
            state.failed = true;
            state.error = "payload exceeds maximum size";
            return -1;
        }
        try {
            state.buffer.append(chunk);
        } catch (...) {
            state.failed = true;
            state.error = "out of memory while buffering JSON chunk";
            return -1;
        }
        while (!state.complete && !state.failed) {
            Value token = json_internal::scanTokenInternal(state.buffer, state.scanOffset, false);
            Value typeValue = mapGetField(token, "type");
            Value nextValue = mapGetField(token, "next");
            if (!typeValue.isString() || !typeValue.stringVal || !nextValue.isInt()) {
                state.failed = true;
                state.error = "scanner failure";
                return -1;
            }
            const std::string& type = *typeValue.stringVal;
            int64_t nextOffset = nextValue.intVal;
            if (type == "incomplete") break;
            if (type == "invalid") {
                Value errValue = mapGetField(token, "error");
                state.failed = true;
                state.error = (errValue.isString() && errValue.stringVal && !errValue.stringVal->empty())
                    ? *errValue.stringVal
                    : "invalid token";
                if (errValue.isString() && errValue.stringVal && !errValue.stringVal->empty()) {
                    state.error = "JSON error at byte " + nevaarize::formatDecimal(nextValue.intVal) + ": " + *errValue.stringVal;
                }
                return -1;
            }
            if (type == "eof") {
                state.scanOffset = static_cast<size_t>(nextOffset);
                break;
            }
            if (nextOffset <= static_cast<int64_t>(state.scanOffset)) {
                state.failed = true;
                state.error = "scanner did not advance";
                return -1;
            }
            state.scanOffset = static_cast<size_t>(nextOffset);
            state.tokenCount++;
            if (!state.started) {
                state.started = true;
                if (type == "{" || type == "[") {
                    state.depth = 1;
                } else {
                    state.complete = true;
                }
            } else if (type == "{" || type == "[") {
                state.depth++;
            } else if (type == "}" || type == "]") {
                state.depth--;
                if (state.depth <= 0) {
                    state.depth = 0;
                    state.complete = true;
                }
            }
            if (state.complete) {
                if (!onlyWhitespace(state.buffer, state.scanOffset)) {
                    state.failed = true;
                    state.error = "unexpected trailing data";
                    return -1;
                }
                state.scanOffset = state.buffer.size();
                break;
            }
        }
        if (state.failed) return -1;
        return state.complete ? 1 : 0;
    }

    int64_t finish(int64_t handle) {
        return feed(handle, " ");
    }

    int64_t status(int64_t handle) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = streams.find(handle);
        if (it == streams.end()) return -1;
        if (it->second.failed) return -1;
        return it->second.complete ? 1 : 0;
    }

    int64_t tokenCount(int64_t handle) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = streams.find(handle);
        if (it == streams.end()) return -1;
        return static_cast<int64_t>(it->second.tokenCount);
    }

    std::string error(int64_t handle) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = streams.find(handle);
        if (it == streams.end()) return "invalid stream handle";
        return it->second.error;
    }

    Value value(int64_t handle) {
        std::string payload;
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = streams.find(handle);
            if (it == streams.end() || !it->second.complete) return Value::nil();
            payload = it->second.buffer;
            ready = true;
        }
        if (!ready) return Value::nil();
        return parseJSONString(payload);
    }

private:
    StreamRegistry() = default;
    std::mutex mutex;
    std::unordered_map<int64_t, StreamState> streams;
    int64_t nextHandle = 1;
};

} // namespace

int64_t jsonStreamCreate() {
    return StreamRegistry::instance().create();
}

int64_t jsonStreamFree(int64_t handle) {
    return StreamRegistry::instance().release(handle);
}

int64_t jsonStreamReset(int64_t handle) {
    return StreamRegistry::instance().reset(handle);
}

int64_t jsonStreamFeed(int64_t handle, const std::string& chunk) {
    return StreamRegistry::instance().feed(handle, chunk);
}

int64_t jsonStreamFinish(int64_t handle) {
    return StreamRegistry::instance().finish(handle);
}

int64_t jsonStreamStatus(int64_t handle) {
    return StreamRegistry::instance().status(handle);
}

int64_t jsonStreamTokenCount(int64_t handle) {
    return StreamRegistry::instance().tokenCount(handle);
}

std::string jsonStreamError(int64_t handle) {
    return StreamRegistry::instance().error(handle);
}

Value jsonStreamValue(int64_t handle) {
    return StreamRegistry::instance().value(handle);
}

Value tokenizeJSON(const std::string& source) {
    std::vector<Value> tokens;
    size_t offset = 0;
    while (offset <= source.size()) {
        Value token = json_internal::scanTokenInternal(source, offset, true);
        if (token.isMap() && token.mapVal) {
            auto it = token.mapVal->entries.find(Value::fromString("type"));
            if (it != token.mapVal->entries.end() && it->second.isString() && it->second.stringVal) {
                const std::string& type = *it->second.stringVal;
                if (type == "eof") break;
                tokens.push_back(token);
                if (type == "invalid") break;
            } else {
                tokens.push_back(token);
            }
            auto nextIt = token.mapVal->entries.find(Value::fromString("next"));
            if (nextIt != token.mapVal->entries.end() && nextIt->second.isInt()) {
                if (nextIt->second.intVal <= static_cast<int64_t>(offset)) break;
                offset = static_cast<size_t>(nextIt->second.intVal);
                continue;
            }
        } else {
            tokens.push_back(token);
        }
        break;
    }
    return Value::fromArray(std::move(tokens));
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
