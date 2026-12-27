/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * string.cpp - Nevaarize Standard Library
 *
 * Provides string manipulation functions for the Nevaarize interpreter fallback.
 */

#include "string.hpp"
#include "ascii_ctype.hpp"
#include <algorithm>
#include <cctype>

namespace nevaarize {
namespace stdlib {

// Helper to convert a string to uppercase.
static std::string strToUpper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return nevaarize::ascii::toUpper(c); });
    return s;
}

// Helper to convert a string to lowercase.
static std::string strToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return nevaarize::ascii::toLower(c); });
    return s;
}

// Left trim helper.
static inline void ltrim(std::string &s) {
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [](unsigned char ch) {
        return !nevaarize::ascii::isSpace(ch);
    }));
}

// Right trim helper.
static inline void rtrim(std::string &s) {
    s.erase(std::find_if(s.rbegin(), s.rend(), [](unsigned char ch) {
        return !nevaarize::ascii::isSpace(ch);
    }).base(), s.end());
}

// Helper trim
static inline std::string strTrim(std::string s) {
    rtrim(s);
    ltrim(s);
    return s;
}

// Fallbacks native C++ functions
static Value stringToUpper([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.empty() || !args[0].isString() || !args[0].stringVal) return Value::nil();
    return Value::fromString(strToUpper(*args[0].stringVal));
}

static Value stringToLower([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.empty() || !args[0].isString() || !args[0].stringVal) return Value::nil();
    return Value::fromString(strToLower(*args[0].stringVal));
}

static Value stringTrim([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.empty() || !args[0].isString() || !args[0].stringVal) return Value::nil();
    return Value::fromString(strTrim(*args[0].stringVal));
}

static Value stringSplit([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 2 || !args[0].isString() || !args[1].isString() || !args[0].stringVal || !args[1].stringVal) {
        std::vector<Value> empty;
        return Value::fromArray(empty);
    }

    const std::string& text = *args[0].stringVal;
    const std::string& delim = *args[1].stringVal;
    std::vector<Value> arr;

    if (delim.empty()) {
        for (char c : text) arr.push_back(Value::fromString(std::string(1, c)));
        return Value::fromArray(std::move(arr));
    }
    size_t scan = 0;
    size_t segmentStart = 0;
    while (scan + delim.size() <= text.size()) {
        if (text.compare(scan, delim.size(), delim) == 0) {
            arr.push_back(Value::fromString(text.substr(segmentStart, scan - segmentStart)));
            scan += delim.size();
            segmentStart = scan;
        } else {
            ++scan;
        }
    }
    arr.push_back(Value::fromString(text.substr(segmentStart)));
    return Value::fromArray(std::move(arr));
}

static Value stringReplace([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 3 || !args[0].isString() || !args[1].isString() || !args[2].isString() ||
        !args[0].stringVal || !args[1].stringVal || !args[2].stringVal) {
        return args.empty() ? Value::nil() : args[0];
    }

    const std::string& text = *args[0].stringVal;
    const std::string& from = *args[1].stringVal;
    const std::string& to = *args[2].stringVal;

    if (from.empty()) return Value::fromString(text);
    std::string out;
    out.reserve(text.size());
    size_t scan = 0;
    size_t segmentStart = 0;
    while (scan + from.size() <= text.size()) {
        if (text.compare(scan, from.size(), from) == 0) {
            out.append(text, segmentStart, scan - segmentStart);
            out.append(to);
            scan += from.size();
            segmentStart = scan;
        } else {
            ++scan;
        }
    }
    out.append(text, segmentStart, std::string::npos);
    return Value::fromString(std::move(out));
}

static Value stringSplitJoin([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 3 || !args[0].isString() || !args[1].isString() || !args[2].isString() ||
        !args[0].stringVal || !args[1].stringVal || !args[2].stringVal) {
        return Value::fromString("");
    }
    const std::string& text = *args[0].stringVal;
    const std::string& split = *args[1].stringVal;
    const std::string& join = *args[2].stringVal;
    std::string out;
    if (split.empty()) {
        for (size_t i = 0; i < text.size(); ++i) {
            if (i > 0) out += join;
            out.push_back(text[i]);
        }
        return Value::fromString(std::move(out));
    }
    size_t scan = 0;
    size_t segmentStart = 0;
    while (scan + split.size() <= text.size()) {
        if (text.compare(scan, split.size(), split) == 0) {
            out.append(text, segmentStart, scan - segmentStart);
            out += join;
            scan += split.size();
            segmentStart = scan;
        } else {
            ++scan;
        }
    }
    out.append(text, segmentStart, std::string::npos);
    return Value::fromString(std::move(out));
}

static Value stringSubstring([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 3 || !args[0].isString() || !args[0].stringVal || !args[1].isInt() || !args[2].isInt()) {
        return Value::fromString("");
    }

    std::string text = *args[0].stringVal;
    int64_t start = args[1].intVal;
    int64_t length = args[2].intVal;

    if (start < 0) start = 0;
    if (start >= (int64_t)text.length()) return Value::fromString("");
    if (length < 0) length = 0;

    return Value::fromString(text.substr(start, length));
}

static Value stringContains([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 2 || !args[0].isString() || !args[1].isString() || !args[0].stringVal || !args[1].stringVal) {
        return Value::fromInt(0);
    }
        
    std::string text = *args[0].stringVal;
    std::string sub = *args[1].stringVal;
    int64_t res = (text.find(sub) != std::string::npos) ? 1 : 0;
    return Value::fromInt(res);
}

static Value stringIndexOf([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 2 || !args[0].isString() || !args[1].isString() || !args[0].stringVal || !args[1].stringVal) {
        return Value::fromInt(-1);
    }
        
    std::string text = *args[0].stringVal;
    std::string sub = *args[1].stringVal;
    size_t pos = text.find(sub);
    return Value::fromInt(static_cast<int64_t>((pos == std::string::npos) ? -1 : pos));
}

static Value stringStartsWith([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 2 || !args[0].isString() || !args[1].isString() || !args[0].stringVal || !args[1].stringVal) {
        return Value::fromInt(0);
    }
        
    std::string text = *args[0].stringVal;
    std::string prefix = *args[1].stringVal;
    
    if (prefix.length() > text.length()) return Value::fromInt(0);
    int64_t res = std::equal(prefix.begin(), prefix.end(), text.begin()) ? 1 : 0;
    return Value::fromInt(res);
}

static Value stringEndsWith([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 2 || !args[0].isString() || !args[1].isString() || !args[0].stringVal || !args[1].stringVal) {
        return Value::fromInt(0);
    }
        
    std::string text = *args[0].stringVal;
    std::string suffix = *args[1].stringVal;
    
    if (suffix.length() > text.length()) return Value::fromInt(0);
    int64_t res = std::equal(suffix.rbegin(), suffix.rend(), text.rbegin()) ? 1 : 0;
    return Value::fromInt(res);
}

static Value stringLength([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.empty() || !args[0].isString() || !args[0].stringVal) return Value::fromInt(0);
    std::string text = *args[0].stringVal;
    return Value::fromInt(text.length());
}

static Value stringCharAt([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 2 || !args[0].isString() || !args[0].stringVal || !args[1].isInt()) {
        return Value::fromString("");
    }
    std::string text = *args[0].stringVal;
    int64_t index = args[1].intVal;
    if (index < 0 || index >= (int64_t)text.length()) return Value::fromString("");
    return Value::fromString(text.substr(index, 1));
}

static Value stringCharCodeAt([[maybe_unused]] Evaluator& eval, const std::vector<Value>& args) {
    if (args.size() < 2 || !args[0].isString() || !args[0].stringVal || !args[1].isInt()) {
        return Value::fromInt(-1);
    }
    std::string text = *args[0].stringVal;
    int64_t index = args[1].intVal;
    if (index < 0 || index >= (int64_t)text.length()) return Value::fromInt(-1);
    return Value::fromInt(static_cast<int64_t>(static_cast<unsigned char>(text[index])));
}

std::string formatString(const std::string& pattern, const std::vector<std::string>& args) {
    std::string out;
    out.reserve(pattern.size() + args.size() * 8);
    size_t seq = 0;
    for (size_t i = 0; i < pattern.size(); ++i) {
        char c = pattern[i];
        if (c == '{') {
            if (i + 1 < pattern.size() && pattern[i + 1] == '{') {
                out.push_back('{');
                ++i;
                continue;
            }
            size_t close = pattern.find('}', i + 1);
            if (close == std::string::npos) {
                out.push_back(c);
                continue;
            }
            std::string key = pattern.substr(i + 1, close - (i + 1));
            if (key.empty()) {
                if (seq < args.size()) out.append(args[seq++]);
                else out.append("{}");
                i = close;
                continue;
            }
            bool allDigits = true;
            for (char ch : key) {
                if (ch < '0' || ch > '9') { allDigits = false; break; }
            }
            if (allDigits) {
                size_t idx = 0;
                bool overflow = false;
                for (char ch : key) {
                    size_t d = static_cast<size_t>(ch - '0');
                    if (idx > (SIZE_MAX - d) / 10) { overflow = true; break; }
                    idx = idx * 10 + d;
                }
                if (!overflow && idx < args.size()) out.append(args[idx]);
                else out.append(pattern, i, close - i + 1);
                i = close;
                continue;
            }
            out.append(pattern, i, close - i + 1);
            i = close;
            continue;
        }
        if (c == '}' && i + 1 < pattern.size() && pattern[i + 1] == '}') {
            out.push_back('}');
            ++i;
            continue;
        }
        out.push_back(c);
    }
    return out;
}

std::string renderTemplateString(const std::string& text,
                                 const std::unordered_map<std::string, std::string>& values) {
    std::string out;
    out.reserve(text.size() + 32);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{' && i + 1 < text.size() && text[i + 1] == '{') {
            size_t close = text.find("}}", i + 2);
            if (close != std::string::npos) {
                std::string key = strTrim(text.substr(i + 2, close - (i + 2)));
                auto it = values.find(key);
                if (it != values.end()) out.append(it->second);
                else out.append(text, i, close - i + 2);
                i = close + 1;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

std::unordered_map<std::string, NativeFunction> getStringLibrary() {
    std::unordered_map<std::string, NativeFunction> lib;
    
    lib["toUpperCase"] = stringToUpper;
    lib["toLowerCase"] = stringToLower;
    lib["trim"] = stringTrim;
    lib["split"] = stringSplit;
    lib["replace"] = stringReplace;
    lib["substring"] = stringSubstring;
    lib["Substring"] = stringSubstring;
    lib["contains"] = stringContains;
    lib["indexOf"] = stringIndexOf;
    lib["startsWith"] = stringStartsWith;
    lib["endsWith"] = stringEndsWith;
    lib["length"] = stringLength;
    lib["Length"] = stringLength;
    lib["charAt"] = stringCharAt;
    lib["CharAt"] = stringCharAt;
    lib["charCodeAt"] = stringCharCodeAt;
    lib["CharCodeAt"] = stringCharCodeAt;
    lib["splitJoin"] = stringSplitJoin;
    lib["SplitJoin"] = stringSplitJoin;
    
    return lib;
}

} // namespace stdlib
} // namespace nevaarize
