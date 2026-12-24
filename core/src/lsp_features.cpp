#include "lsp_protocol.hpp"

#include "grammar.hpp"
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace nevaarize {
namespace lsp {
namespace {

bool isWordChar(char ch) {
    unsigned char value = static_cast<unsigned char>(ch);
    return nevaarize::ascii::isAlnum(value) || ch == '_';
}

std::string lowerAscii(const std::string& value) {
    std::string lowered = value;
    for (char& ch : lowered) {
        ch = static_cast<char>(nevaarize::ascii::toLower(static_cast<unsigned char>(ch)));
    }
    return lowered;
}

bool getLine(const std::string& source, int64_t targetLine, std::string& line) {
    if (targetLine < 0) return false;
    int64_t currentLine = 0;
    size_t start = 0;
    for (size_t index = 0; index <= source.size(); ++index) {
        if (index != source.size() && source[index] != '\n') continue;
        if (currentLine == targetLine) {
            size_t end = index;
            if (end > start && source[end - 1] == '\r') --end;
            line = source.substr(start, end - start);
            return true;
        }
        ++currentLine;
        start = index + 1;
    }
    return false;
}

std::vector<std::string> splitWords(const std::string& line) {
    std::vector<std::string> words;
    size_t index = 0;
    while (index < line.size()) {
        while (index < line.size() &&
               nevaarize::ascii::isSpace(static_cast<unsigned char>(line[index]))) {
            ++index;
        }
        if (index >= line.size()) break;
        size_t start = index;
        while (index < line.size() &&
               !nevaarize::ascii::isSpace(static_cast<unsigned char>(line[index]))) {
            ++index;
        }
        words.push_back(line.substr(start, index - start));
    }
    return words;
}

std::string findImportModule(const std::string& source, const std::string& alias) {
    size_t start = 0;
    while (start <= source.size()) {
        size_t end = source.find('\n', start);
        if (end == std::string::npos) end = source.size();
        std::string line = source.substr(start, end - start);
        std::vector<std::string> words = splitWords(line);
        if (words.size() >= 5 && words[0] == "import" && words[1] == "stdlib" &&
            words[3] == "as" && words[4] == alias) {
            return words[2];
        }
        if (end == source.size()) break;
        start = end + 1;
    }
    return "";
}

const char* keywordDetail(const std::string& word) {
    static constexpr const char* kKeywords[][2] = {
        {"function", "declares a function."},
        {"async", "declares an asynchronous function or task operation."},
        {"await", "awaits an async task result."},
        {"return", "returns a value from a function."},
        {"if", "starts a conditional branch."},
        {"elif", "adds another conditional branch."},
        {"else", "handles the remaining conditional branch."},
        {"for", "iterates over an iterable value."},
        {"in", "separates a loop variable from its iterable."},
        {"while", "repeats while a condition is truthy."},
        {"break", "exits the nearest loop."},
        {"continue", "skips to the next loop iteration."},
        {"struct", "declares a user-defined structure."},
        {"import", "imports a local module or standard library module."},
        {"as", "assigns an import alias."},
        {"stdlib", "marks a standard library import."},
        {"try", "starts exception handling."},
        {"catch", "handles a thrown exception."},
        {"finally", "runs cleanup after try/catch."},
        {"throw", "throws an exception value."},
        {"and", "logical conjunction operator."},
        {"or", "logical disjunction operator."},
        {"not", "logical negation operator."},
        {"true", "boolean true literal."},
        {"false", "boolean false literal."},
    };
    for (const auto& entry : kKeywords) {
        if (word == entry[0]) return entry[1];
    }
    return nullptr;
}

bool isBuiltin(const std::string& word) {
    static constexpr const char* kBuiltins[] = {
        "print", "write", "len", "type", "int", "float", "str", "Range"
    };
    for (const char* builtin : kBuiltins) {
        if (word == builtin) return true;
    }
    return false;
}

struct CompletionItem {
    std::string label;
    std::string detail;
    int kind;
};

} // namespace

std::string buildHoverResult(const std::string& source, int64_t lineIndex, int64_t character) {
    std::string line;
    if (!getLine(source, lineIndex, line)) return "null";
    size_t position = character <= 0 ? 0 : static_cast<size_t>(character);
    if (position > line.size()) position = line.size();
    if (!(position < line.size() && isWordChar(line[position])) &&
        position > 0 && isWordChar(line[position - 1])) {
        --position;
    }
    if (position >= line.size() || !isWordChar(line[position])) return "null";
    size_t start = position;
    while (start > 0 && isWordChar(line[start - 1])) --start;
    size_t end = position;
    while (end < line.size() && isWordChar(line[end])) ++end;
    std::string word = line.substr(start, end - start);
    std::string detail;
    if (const char* keyword = keywordDetail(word)) {
        detail = "Nevaarize keyword `" + word + "`: " + keyword;
    } else if (isBuiltin(word)) {
        detail = "Nevaarize built-in function `" + word + "`.";
    } else if (isKnownStdlibModuleName(word)) {
        detail = "Nevaarize standard library module `" + word +
            "`. Run `nevaarize docs module " + word + "` for the canonical reference.";
    } else {
        detail = "Nevaarize identifier `" + word + "`.";
    }
    return "{\"contents\":{\"kind\":\"markdown\",\"value\":" + jsonQuote(detail) +
        "},\"range\":{\"start\":{\"line\":" + nevaarize::formatDecimal(lineIndex > 0 ? lineIndex : 0) +
        ",\"character\":" + nevaarize::formatDecimal(start) +
        "},\"end\":{\"line\":" + nevaarize::formatDecimal(lineIndex > 0 ? lineIndex : 0) +
        ",\"character\":" + nevaarize::formatDecimal(end) + "}}}";
}

std::string buildCompletionResult(const std::string& source, int64_t lineIndex, int64_t character) {
    std::string line;
    if (!getLine(source, lineIndex, line)) {
        return "{\"isIncomplete\":false,\"items\":[]}";
    }
    size_t cursor = character <= 0 ? 0 : static_cast<size_t>(character);
    if (cursor > line.size()) cursor = line.size();
    size_t start = cursor;
    while (start > 0 && isWordChar(line[start - 1])) --start;
    std::string prefix = line.substr(start, cursor - start);
    std::vector<CompletionItem> items;

    if (start > 0 && line[start - 1] == '.') {
        size_t aliasEnd = start - 1;
        size_t aliasStart = aliasEnd;
        while (aliasStart > 0 && isWordChar(line[aliasStart - 1])) --aliasStart;
        std::string alias = line.substr(aliasStart, aliasEnd - aliasStart);
        std::string module = alias == "simd" ? "simd" : findImportModule(source, alias);
        if (!module.empty() && isKnownStdlibModuleName(module)) {
            GrammarChecker checker;
            std::string loweredPrefix = lowerAscii(prefix);
            for (const std::string& method : checker.stdlibMethodNames(module)) {
                if (!loweredPrefix.empty() &&
                    method.compare(0, loweredPrefix.size(), loweredPrefix) != 0) {
                    continue;
                }
                items.push_back({method, "stdlib." + module + " method", 2});
            }
        }
    } else {
        static constexpr const char* kKeywordNames[] = {
            "function", "async", "await", "return", "if", "elif", "else", "for",
            "in", "while", "break", "continue", "struct", "import", "as",
            "stdlib", "try", "catch", "finally", "throw", "and", "or", "not",
            "true", "false"
        };
        for (const char* keyword : kKeywordNames) {
            std::string label(keyword);
            if (label.compare(0, prefix.size(), prefix) == 0) {
                items.push_back({label, "keyword", 14});
            }
        }
        static constexpr const char* kBuiltinNames[] = {
            "print", "write", "len", "type", "int", "float", "str", "Range"
        };
        for (const char* builtin : kBuiltinNames) {
            std::string label(builtin);
            if (label.compare(0, prefix.size(), prefix) == 0) {
                items.push_back({label, "built-in function", 3});
            }
        }
        GrammarChecker checker;
        for (const std::string& module : checker.stdlibModuleNames()) {
            if (module.compare(0, prefix.size(), prefix) == 0) {
                items.push_back({module, "standard library module", 9});
            }
        }
    }

    std::sort(items.begin(), items.end(),
              [](const CompletionItem& left, const CompletionItem& right) {
                  if (left.label != right.label) return left.label < right.label;
                  return left.kind < right.kind;
              });
    std::string json = "{\"isIncomplete\":false,\"items\":[";
    for (size_t index = 0; index < items.size(); ++index) {
        if (index > 0) json += ",";
        json += "{\"label\":" + jsonQuote(items[index].label) +
            ",\"kind\":" + nevaarize::formatDecimal(items[index].kind) +
            ",\"detail\":" + jsonQuote(items[index].detail) + "}";
    }
    json += "]}";
    return json;
}

} // namespace lsp
} // namespace nevaarize
