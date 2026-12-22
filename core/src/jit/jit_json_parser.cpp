#include "jit_internal.hpp"
#include "json.hpp"
#include "runtime_policy.hpp"
#include "stdio_io.hpp"

#include <charconv>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace {

thread_local std::vector<JITValueResult> directJsonArrayScratch;

class DirectJSONParser {
public:
    DirectJSONParser(const char* data, size_t length)
        : source(data), size(length), pos(0), failed(false), depth(0), depthLimit(0) {}

    JITValueResult parse() {
        directJsonArrayScratch.clear();
        nevaarize::stdlib::clearJSONError();
        size_t byteLimit = nevaarize::maxJsonBytesLimit();
        if (byteLimit != 0 && size > byteLimit) {
            failAt(0, "payload exceeds maximum size");
            return failedResult();
        }
        depthLimit = nevaarize::maxJsonDepthLimit();
        skipWhitespace();
        JITValueResult result = parseValue();
        if (failed) return failedResult();
        skipWhitespace();
        if (pos != size) {
            failAt(pos, "unexpected trailing data");
            return failedResult();
        }
        return result;
    }

private:
    const char* source;
    size_t size;
    size_t pos;
    bool failed;
    int depth;
    size_t depthLimit;

    static JITValueResult failedResult() {
        return {nullptr, 3};
    }

    void failAt(size_t offset, const char* message) {
        if (!failed) nevaarize::stdlib::setJSONError(offset, message);
        failed = true;
    }

    void fail(const char* message) {
        failAt(pos, message);
    }

    bool eof() const { return pos >= size; }

    char peek() const { return pos < size ? source[pos] : '\0'; }

    char consume() { return pos < size ? source[pos++] : '\0'; }

    void skipWhitespace() {
        while (pos < size) {
            char c = source[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos;
            } else {
                break;
            }
        }
    }

    bool matchLiteral(const char* literal, size_t length) {
        if (pos + length <= size && std::memcmp(source + pos, literal, length) == 0) {
            pos += length;
            return true;
        }
        return false;
    }

    JITValueResult parseValue() {
        if (failed) return failedResult();
        skipWhitespace();
        if (eof()) {
            fail("unexpected end of input");
            return failedResult();
        }
        char c = peek();
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return parseString();
        if (c == 't') {
            if (matchLiteral("true", 4)) return {reinterpret_cast<void*>(static_cast<intptr_t>(1)), 2};
            fail("invalid literal");
            return failedResult();
        }
        if (c == 'f') {
            if (matchLiteral("false", 5)) return {nullptr, 2};
            fail("invalid literal");
            return failedResult();
        }
        if (c == 'n') {
            if (matchLiteral("null", 4)) return {nullptr, 3};
            fail("invalid literal");
            return failedResult();
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("unexpected character");
        return failedResult();
    }

    JITValueResult parseObject() {
        if (depthLimit != 0 && static_cast<size_t>(++depth) > depthLimit) {
            --depth;
            fail("maximum nesting depth exceeded");
            return failedResult();
        }
        consume(); // {
        void* map = jit_alloc_map(4);
        skipWhitespace();
        if (peek() == '}') {
            consume();
            --depth;
            return {map, 6};
        }
        while (true) {
            skipWhitespace();
            if (peek() != '"') {
                fail("expected object key string");
                --depth;
                return failedResult();
            }
            JITValueResult key = parseString();
            if (failed) {
                --depth;
                return failedResult();
            }
            skipWhitespace();
            if (consume() != ':') {
                fail("expected ':' after object key");
                --depth;
                return failedResult();
            }
            JITValueResult value = parseValue();
            if (failed) {
                --depth;
                return failedResult();
            }
            map = jit_map_set_typed(map,
                                    reinterpret_cast<int64_t>(key.ptr),
                                    reinterpret_cast<int64_t>(value.ptr),
                                    4, value.type);
            skipWhitespace();
            char next = peek();
            if (next == '}') {
                consume();
                --depth;
                return {map, 6};
            }
            if (next != ',') {
                fail("expected ',' or '}' in object");
                --depth;
                return failedResult();
            }
            consume();
        }
    }

    JITValueResult parseArray() {
        if (depthLimit != 0 && static_cast<size_t>(++depth) > depthLimit) {
            --depth;
            fail("maximum nesting depth exceeded");
            return failedResult();
        }
        consume(); // [
        const size_t base = directJsonArrayScratch.size();
        skipWhitespace();
        if (peek() == ']') {
            consume();
            --depth;
            return {jit_alloc_typed_array(0, 0), 5};
        }
        while (true) {
            JITValueResult value = parseValue();
            if (failed) {
                directJsonArrayScratch.resize(base);
                --depth;
                return failedResult();
            }
            directJsonArrayScratch.push_back(value);
            skipWhitespace();
            char next = peek();
            if (next == ']') {
                consume();
                --depth;
                const size_t count = directJsonArrayScratch.size() - base;
                const JITValueResult* values = directJsonArrayScratch.data() + base;
                uint32_t elemType = 0;
                if (count != 0) {
                    elemType = static_cast<uint32_t>(values[0].type);
                    for (size_t i = 1; i < count; ++i) {
                        if (values[i].type != values[0].type) {
                            elemType = 255u;
                            break;
                        }
                    }
                }
                void* arrPtr = jit_alloc_typed_array(static_cast<int64_t>(count), elemType);
                JITArray* arr = jit_array_from_data(arrPtr);
                for (size_t i = 0; i < count; ++i) {
                    arr->data[i] = reinterpret_cast<int64_t>(values[i].ptr);
                }
                if (elemType == 255u) {
                    uint8_t* tags = jit_array_type_tags(arr);
                    for (size_t i = 0; i < count; ++i) {
                        tags[i] = static_cast<uint8_t>(values[i].type);
                    }
                }
                directJsonArrayScratch.resize(base);
                return {arrPtr, 5};
            }
            if (next != ',') {
                directJsonArrayScratch.resize(base);
                fail("expected ',' or ']' in array");
                --depth;
                return failedResult();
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
        if (pos + 4 > size) return false;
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

    static void appendUtf8(std::string& out, uint32_t cp) {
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

    JITValueResult parseString() {
        ++pos; // opening quote
        void* allocated = nullptr;
        bool allocationFailed = false;
        bool terminated = false;
        {
        std::string result;
        size_t chunkStart = pos;
        while (pos < size) {
            unsigned char c = static_cast<unsigned char>(source[pos]);
            if (c == '"') {
                if (pos > chunkStart) result.append(source + chunkStart, pos - chunkStart);
                ++pos;
                allocated = jit_try_alloc_string_copy(result.empty() ? "" : result.data(), result.size());
                allocationFailed = (allocated == nullptr);
                terminated = true;
                break;
            }
            if (c < 0x20) {
                fail("unescaped control character in string");
                return failedResult();
            }
            if (c == '\\') {
                if (pos > chunkStart) result.append(source + chunkStart, pos - chunkStart);
                ++pos;
                if (pos >= size) {
                    fail("unterminated escape sequence");
                    return failedResult();
                }
                char esc = source[pos++];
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
                            return failedResult();
                        }
                        if (code >= 0xD800 && code <= 0xDBFF) {
                            if (pos + 1 >= size || source[pos] != '\\' || source[pos + 1] != 'u') {
                                fail("missing low surrogate");
                                return failedResult();
                            }
                            pos += 2;
                            uint32_t low = 0;
                            if (!parseHex4(low) || low < 0xDC00 || low > 0xDFFF) {
                                fail("invalid low surrogate");
                                return failedResult();
                            }
                            uint32_t cp = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                            appendUtf8(result, cp);
                        } else if (code >= 0xDC00 && code <= 0xDFFF) {
                            fail("unexpected low surrogate");
                            return failedResult();
                        } else {
                            appendUtf8(result, code);
                        }
                        break;
                    }
                    default:
                        fail("invalid escape character");
                        return failedResult();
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
                if (pos + 1 < size &&
                    (static_cast<unsigned char>(source[pos + 1]) & 0xC0) == 0x80) {
                    seqLen = 2;
                }
            } else if (c >= 0xE0 && c <= 0xEF) {
                if (pos + 2 < size) {
                    unsigned char c1 = static_cast<unsigned char>(source[pos + 1]);
                    unsigned char c2 = static_cast<unsigned char>(source[pos + 2]);
                    if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 &&
                        !(c == 0xE0 && c1 < 0xA0) && !(c == 0xED && c1 >= 0xA0)) {
                        seqLen = 3;
                    }
                }
            } else if (c >= 0xF0 && c <= 0xF4) {
                if (pos + 3 < size) {
                    unsigned char c1 = static_cast<unsigned char>(source[pos + 1]);
                    unsigned char c2 = static_cast<unsigned char>(source[pos + 2]);
                    unsigned char c3 = static_cast<unsigned char>(source[pos + 3]);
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
                return failedResult();
            }
            pos += seqLen;
        }
        } // end string buffer scope
        if (allocationFailed) {
            jit_raise_runtime_error("Out of memory while allocating JSON string");
        }
        if (!terminated) {
            fail("unterminated string");
            return failedResult();
        }
        return {allocated, 4};
    }

    JITValueResult parseNumber() {
        size_t start = pos;
        if (peek() == '-') consume();
        if (eof()) {
            fail("invalid number");
            return failedResult();
        }
        if (peek() == '0') {
            consume();
            if (!eof() && peek() >= '0' && peek() <= '9') {
                fail("leading zero in number");
                return failedResult();
            }
        } else if (peek() >= '1' && peek() <= '9') {
            while (!eof() && peek() >= '0' && peek() <= '9') consume();
        } else {
            fail("invalid number");
            return failedResult();
        }
        bool isFloat = false;
        if (!eof() && peek() == '.') {
            isFloat = true;
            consume();
            if (eof() || peek() < '0' || peek() > '9') {
                fail("expected digits after decimal point");
                return failedResult();
            }
            while (!eof() && peek() >= '0' && peek() <= '9') consume();
        }
        if (!eof() && (peek() == 'e' || peek() == 'E')) {
            isFloat = true;
            consume();
            if (!eof() && (peek() == '+' || peek() == '-')) consume();
            if (eof() || peek() < '0' || peek() > '9') {
                fail("expected digits in exponent");
                return failedResult();
            }
            while (!eof() && peek() >= '0' && peek() <= '9') consume();
        }
        const char* begin = source + start;
        const char* end = source + pos;
        if (isFloat) {
            double value = 0.0;
            auto status = nevaarize::stdio_io::parseDecimalDouble(
                std::string_view(begin, static_cast<size_t>(end - begin)), value);
            if (status == nevaarize::stdio_io::DoubleParseStatus::OutOfRange) {
                fail("number out of range");
                return failedResult();
            }
            if (status != nevaarize::stdio_io::DoubleParseStatus::Ok || !std::isfinite(value)) {
                fail("invalid floating point number");
                return failedResult();
            }
            int64_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            return {reinterpret_cast<void*>(static_cast<intptr_t>(bits)), 1};
        }
        int64_t value = 0;
        auto result = std::from_chars(begin, end, value);
        if (result.ec == std::errc::result_out_of_range) {
            fail("number out of range");
            return failedResult();
        }
        if (result.ec != std::errc() || result.ptr != end) {
            fail("invalid integer number");
            return failedResult();
        }
        return {reinterpret_cast<void*>(static_cast<intptr_t>(value)), 0};
    }
};

} // namespace

JITValueResult jitJsonParseStringDirect(const char* data, size_t length) {
    DirectJSONParser parser(data ? data : "", length);
    return parser.parse();
}
