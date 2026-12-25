#include "lazySource.hpp"
#include <cstdint>
#include <cctype>
#include "ascii_ctype.hpp"
#include <unordered_set>
#include <immintrin.h>

namespace nevaarize {

namespace {

bool isIdentStart(char ch) {
    unsigned char c = static_cast<unsigned char>(ch);
    return nevaarize::ascii::isAlpha(c) != 0 || ch == '_';
}

bool isIdentChar(char ch) {
    unsigned char c = static_cast<unsigned char>(ch);
    return nevaarize::ascii::isAlnum(c) != 0 || ch == '_';
}

bool isSpace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

size_t skipString(const std::string& src, size_t pos, char quote) {
    const size_t n = src.size();
    ++pos;
    while (pos < n) {
        char ch = src[pos++];
        if (ch == '\\') {
            if (pos < n) ++pos;
            continue;
        }
        if (ch == quote) return pos;
    }
    return n;
}

size_t skipComment(const std::string& src, size_t pos) {
    const size_t n = src.size();
    if (pos + 1 >= n || src[pos] != '/') return pos;
    if (src[pos + 1] == '/') {
        pos += 2;
        while (pos < n && src[pos] != '\n') ++pos;
        return pos;
    }
    if (src[pos + 1] == '*') {
        pos += 2;
        while (pos + 1 < n && !(src[pos] == '*' && src[pos + 1] == '/')) ++pos;
        return (pos + 1 < n) ? pos + 2 : n;
    }
    return pos;
}

bool parseParamList(const std::string& src, size_t begin, size_t end,
                    std::vector<std::string>& params) {
    size_t pos = begin;
    while (pos < end) {
        while (pos < end) {
            if (isSpace(src[pos])) { ++pos; continue; }
            if (pos + 1 < end && src[pos] == '/' && (src[pos + 1] == '/' || src[pos + 1] == '*')) {
                pos = skipComment(src, pos);
                continue;
            }
            break;
        }
        if (pos >= end) break;
        if (!isIdentStart(src[pos])) return false;
        size_t start = pos++;
        while (pos < end && isIdentChar(src[pos])) ++pos;
        params.push_back(src.substr(start, pos - start));
        while (pos < end) {
            if (isSpace(src[pos])) { ++pos; continue; }
            if (pos + 1 < end && src[pos] == '/' && (src[pos + 1] == '/' || src[pos + 1] == '*')) {
                pos = skipComment(src, pos);
                continue;
            }
            break;
        }
        if (pos >= end) break;
        if (src[pos] != ',') return false;
        ++pos;
        size_t afterComma = pos;
        while (afterComma < end && isSpace(src[afterComma])) ++afterComma;
        if (afterComma >= end) return false;
    }
    return true;
}

std::string compactSource(const std::string& source, const std::vector<std::pair<size_t, size_t>>& spans) {
    std::string out;
    out.reserve(source.size() / 8 + 256);
    const char* base = source.data();
    const size_t n = source.size();
    auto appendNewlines = [&](size_t begin, size_t end) {
        if (end > n) end = n;
        size_t i = begin;
#if defined(__x86_64__) || defined(__i386__)
        while (i + 16 <= end) {
            __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(base + i));
            __m128i mask = _mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8('\n')),
                                         _mm_cmpeq_epi8(v, _mm_set1_epi8('\r')));
            unsigned m = static_cast<unsigned>(_mm_movemask_epi8(mask));
            while (m) {
                unsigned bit = static_cast<unsigned>(__builtin_ctz(m));
                out.push_back(base[i + bit]);
                m &= m - 1;
            }
            i += 16;
        }
#endif
        for (; i < end; ++i) {
            char c = base[i];
            if (c == '\n' || c == '\r') out.push_back(c);
        }
    };
    size_t cursor = 0;
    for (const auto& span : spans) {
        if (span.first > cursor) out.append(source, cursor, span.first - cursor);
        appendNewlines(span.first, span.second);
        cursor = span.second;
    }
    if (cursor < n) out.append(source, cursor, n - cursor);
    return out;
}

#if defined(__x86_64__) || defined(__i386__)
inline int specialBodyMask(const char* p) {
    __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
    __m128i m = _mm_or_si128(
        _mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8('{')), _mm_cmpeq_epi8(v, _mm_set1_epi8('}'))),
        _mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8('"')),
            _mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8('\'')), _mm_cmpeq_epi8(v, _mm_set1_epi8('/')))));
    return _mm_movemask_epi8(m);
}
#endif

size_t skipBalancedBody(const std::string& source, size_t p) {
    const size_t n = source.size();
    int depth = 0;
    while (p < n) {
#if defined(__x86_64__) || defined(__i386__)
        if (p + 16 <= n) {
            int mask = specialBodyMask(source.data() + p);
            if (mask == 0) { p += 16; continue; }
            p += static_cast<size_t>(__builtin_ctz(static_cast<unsigned>(mask)));
        }
#endif
        char c = source[p];
        if (c == '{') { ++depth; ++p; continue; }
        if (c == '}') { --depth; ++p; if (depth == 0) return p; continue; }
        if (c == '"' || c == '\'') { p = skipString(source, p, c); continue; }
        if (c == '/') {
            size_t next = skipComment(source, p);
            if (next != p) { p = next; continue; }
        }
        ++p;
    }
    return n;
}

} // namespace

LazySourceScanResult scanLazySource(const std::string& source) {
    LazySourceScanResult result;
    result.topLevelSource = source;
    const size_t n = source.size();
    std::unordered_set<std::string> seenNames;
    seenNames.reserve(32);
    result.functions.reserve(32);
    std::vector<std::pair<size_t, size_t>> removedSpans;
    removedSpans.reserve(32);
    size_t lineCursor = 0;
    int32_t currentLine = 1;
    auto lineAt = [&](size_t target) {
        while (lineCursor < target && lineCursor < n) {
            if (source[lineCursor] == '\n') ++currentLine;
            ++lineCursor;
        }
        return currentLine;
    };
    size_t pos = 0;
    int braceDepth = 0;
    while (pos < n) {
        char ch = source[pos];
        if (ch == '/' && pos + 1 < n && (source[pos + 1] == '/' || source[pos + 1] == '*')) {
            pos = skipComment(source, pos);
            continue;
        }
        if (ch == '"' || ch == '\'') {
            pos = skipString(source, pos, ch);
            continue;
        }
        if (ch == '{') { ++braceDepth; ++pos; continue; }
        if (ch == '}') { --braceDepth; ++pos; continue; }
        if (braceDepth != 0 || !isIdentStart(ch)) { ++pos; continue; }
        if (pos > 0 && isIdentChar(source[pos - 1])) { ++pos; continue; }
        size_t identEnd = pos + 1;
        while (identEnd < n && isIdentChar(source[identEnd])) ++identEnd;
        size_t identLen = identEnd - pos;
        bool isAsync = false;
        size_t declStart = pos;
        size_t cursor = identEnd;
        auto tokenIs = [&](size_t at, size_t len, const char* lit) {
            size_t litLen = std::char_traits<char>::length(lit);
            return len == litLen && source.compare(at, len, lit) == 0;
        };
        if (tokenIs(pos, identLen, "async")) {
            size_t next = cursor;
            while (next < n && isSpace(source[next])) ++next;
            if (next + 8 <= n && source.compare(next, 8, "function") == 0 &&
                (next + 8 == n || !isIdentChar(source[next + 8]))) {
                isAsync = true;
                pos = next;
                identEnd = next + 8;
                cursor = identEnd;
            } else {
                pos = identEnd;
                continue;
            }
        } else if (!tokenIs(pos, identLen, "function")) {
            pos = identEnd;
            continue;
        }
        size_t p = cursor;
        while (p < n && isSpace(source[p])) ++p;
        if (p >= n || !isIdentStart(source[p])) { return result; }
        size_t nameStart = p++;
        while (p < n && isIdentChar(source[p])) ++p;
        std::string fnName = source.substr(nameStart, p - nameStart);
        if (!seenNames.insert(fnName).second) { return result; }
        while (p < n && isSpace(source[p])) ++p;
        if (p >= n || source[p] != '(') { return result; }
        size_t paramsStart = p + 1;
        int parenDepth = 1;
        ++p;
        while (p < n && parenDepth > 0) {
            if (source[p] == '/' && p + 1 < n && (source[p + 1] == '/' || source[p + 1] == '*')) {
                p = skipComment(source, p);
                continue;
            }
            if (source[p] == '"' || source[p] == '\'') {
                p = skipString(source, p, source[p]);
                continue;
            }
            if (source[p] == '(') ++parenDepth;
            else if (source[p] == ')') --parenDepth;
            if (parenDepth == 0) break;
            ++p;
        }
        if (p >= n || parenDepth != 0) { return result; }
        size_t paramsEnd = p;
        ++p;
        std::vector<std::string> params;
        if (!parseParamList(source, paramsStart, paramsEnd, params)) { return result; }
        while (p < n) {
            if (isSpace(source[p])) { ++p; continue; }
            if (source[p] == '/' && p + 1 < n && (source[p + 1] == '/' || source[p + 1] == '*')) {
                p = skipComment(source, p);
                continue;
            }
            break;
        }
        if (p >= n || source[p] != '{') { return result; }
        p = skipBalancedBody(source, p);
        if (p == n) { return result; }
        LazyFunctionSpec spec;
        spec.name = fnName;
        spec.paramNames = std::move(params);
        spec.isAsync = isAsync;
        spec.startLine = lineAt(declStart);
        spec.source = source.substr(declStart, p - declStart);
        result.functions.push_back(std::move(spec));
        removedSpans.push_back({declStart, p});
        result.hasFunctions = true;
        pos = p;
    }
    if (braceDepth != 0) return result;
    if (!removedSpans.empty()) {
        result.topLevelSource = compactSource(source, removedSpans);
    }
    result.ok = true;
    return result;
}

} // namespace nevaarize
