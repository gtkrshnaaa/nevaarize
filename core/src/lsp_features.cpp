#include "lsp_protocol.hpp"

#include "grammar.hpp"
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"
#include "formatter.hpp"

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
        static constexpr const char* kTypedNames[] = {
            "bool", "string", "any", "array", "map", "task"
        };
        for (const char* typeName : kTypedNames) {
            std::string label(typeName);
            if (label.compare(0, prefix.size(), prefix) == 0) {
                items.push_back({label, "contextual type (G005)", 25});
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

namespace {

bool extractWordAt(const std::string& source, int64_t lineIndex, int64_t character,
                   std::string& word, int64_t& startColumn, int64_t& endColumn) {
    std::string line;
    if (!getLine(source, lineIndex, line)) return false;
    size_t position = character <= 0 ? 0 : static_cast<size_t>(character);
    if (position > line.size()) position = line.size();
    if (position >= line.size() || !isWordChar(line[position])) {
        if (position == 0 || !isWordChar(line[position - 1])) return false;
        --position;
    }
    if (position >= line.size() || !isWordChar(line[position])) return false;
    size_t start = position;
    while (start > 0 && isWordChar(line[start - 1])) --start;
    size_t end = position;
    while (end < line.size() && isWordChar(line[end])) ++end;
    word = line.substr(start, end - start);
    startColumn = static_cast<int64_t>(start);
    endColumn = static_cast<int64_t>(end);
    return true;
}

std::string rangeJson(int64_t line, int64_t startColumn, int64_t endColumn) {
    return "{\"start\":{\"line\":" + nevaarize::formatDecimal(line) +
        ",\"character\":" + nevaarize::formatDecimal(startColumn) +
        "},\"end\":{\"line\":" + nevaarize::formatDecimal(line) +
        ",\"character\":" + nevaarize::formatDecimal(endColumn) + "}}";
}

std::string locationJson(const std::string& uri, int64_t line, int64_t startColumn, int64_t endColumn) {
    return "{\"uri\":" + jsonQuote(uri) + ",\"range\":" + rangeJson(line, startColumn, endColumn) + "}";
}

std::vector<std::string> splitSourceLines(const std::string& source) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= source.size()) {
        size_t end = source.find('\n', start);
        lines.push_back(source.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return lines;
}

std::string declarationName(const std::string& line, std::string& kind) {
    std::string trimmed = trimWhitespace(line);
    size_t pos = 0;
    if (trimmed.rfind("async ", 0) == 0) pos = 6;
    if (trimmed.compare(pos, 9, "function ") == 0) {
        kind = "function";
        size_t nameStart = pos + 9;
        while (nameStart < trimmed.size() && trimmed[nameStart] == ' ') ++nameStart;
        size_t nameEnd = nameStart;
        while (nameEnd < trimmed.size() && isWordChar(trimmed[nameEnd])) ++nameEnd;
        return trimmed.substr(nameStart, nameEnd - nameStart);
    }
    if (trimmed.compare(pos, 7, "struct ") == 0) {
        kind = "struct";
        size_t nameStart = pos + 7;
        while (nameStart < trimmed.size() && trimmed[nameStart] == ' ') ++nameStart;
        size_t nameEnd = nameStart;
        while (nameEnd < trimmed.size() && isWordChar(trimmed[nameEnd])) ++nameEnd;
        return trimmed.substr(nameStart, nameEnd - nameStart);
    }
    return "";
}

bool isIdentifier(const std::string& value) {
    if (value.empty()) return false;
    if (!(value[0] == '_' || (value[0] >= 'A' && value[0] <= 'Z') ||
          (value[0] >= 'a' && value[0] <= 'z'))) return false;
    for (char ch : value) {
        if (!isWordChar(ch)) return false;
    }
    return true;
}

} // namespace

std::string applyDocumentChange(const std::string& source, int64_t startLine, int64_t startChar,
                                int64_t endLine, int64_t endChar, const std::string& text) {
    auto offsetFor = [&](int64_t line, int64_t character) -> size_t {
        if (line < 0) line = 0;
        if (character < 0) character = 0;
        size_t offset = 0;
        int64_t currentLine = 0;
        while (currentLine < line && offset < source.size()) {
            if (source[offset] == '\n') ++currentLine;
            ++offset;
        }
        size_t column = 0;
        while (column < static_cast<size_t>(character) && offset < source.size() &&
               source[offset] != '\n') {
            ++offset;
            ++column;
        }
        return offset;
    };
    size_t start = offsetFor(startLine, startChar);
    size_t end = offsetFor(endLine, endChar);
    if (end < start) end = start;
    std::string result = source;
    result.replace(start, end - start, text);
    return result;
}

std::string buildDefinitionResult(const std::string& source, const std::string& uri,
                                  int64_t line, int64_t character) {
    std::string word;
    int64_t startColumn = 0, endColumn = 0;
    if (!extractWordAt(source, line, character, word, startColumn, endColumn)) return "[]";
    auto lines = splitSourceLines(source);
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string kind;
        std::string name = declarationName(lines[i], kind);
        if (!name.empty() && name == word) {
            size_t pos = lines[i].find(name);
            return "[" + locationJson(uri, static_cast<int64_t>(i),
                                      static_cast<int64_t>(pos), static_cast<int64_t>(pos + name.size())) + "]";
        }
        std::string trimmed = trimWhitespace(lines[i]);
        if (trimmed.rfind(word + " =", 0) == 0) {
            size_t pos = lines[i].find(word);
            return "[" + locationJson(uri, static_cast<int64_t>(i),
                                      static_cast<int64_t>(pos), static_cast<int64_t>(pos + word.size())) + "]";
        }
    }
    return "[]";
}

std::string buildReferencesResult(const std::string& source, const std::string& uri,
                                  int64_t line, int64_t character) {
    std::string word;
    int64_t startColumn = 0, endColumn = 0;
    if (!extractWordAt(source, line, character, word, startColumn, endColumn)) return "[]";
    auto lines = splitSourceLines(source);
    std::string result = "[";
    size_t count = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& text = lines[i];
        size_t pos = 0;
        while (pos < text.size()) {
            if (!isWordChar(text[pos])) { ++pos; continue; }
            size_t end = pos;
            while (end < text.size() && isWordChar(text[end])) ++end;
            if (end - pos == word.size() && text.compare(pos, word.size(), word) == 0) {
                if (count > 0) result += ",";
                result += locationJson(uri, static_cast<int64_t>(i),
                                       static_cast<int64_t>(pos), static_cast<int64_t>(end));
                ++count;
                if (count >= 256) break;
            }
            pos = end;
        }
        if (count >= 256) break;
    }
    result += "]";
    return result;
}

std::string buildRenameResult(const std::string& source, const std::string& uri,
                              int64_t line, int64_t character, const std::string& newName) {
    if (!isIdentifier(newName)) return "null";
    std::string word;
    int64_t startColumn = 0, endColumn = 0;
    if (!extractWordAt(source, line, character, word, startColumn, endColumn)) return "null";
    auto lines = splitSourceLines(source);
    std::string edits = "[";
    size_t count = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& text = lines[i];
        size_t pos = 0;
        while (pos < text.size()) {
            if (!isWordChar(text[pos])) { ++pos; continue; }
            size_t end = pos;
            while (end < text.size() && isWordChar(text[end])) ++end;
            if (end - pos == word.size() && text.compare(pos, word.size(), word) == 0) {
                if (count > 0) edits += ",";
                edits += "{\"range\":" + rangeJson(static_cast<int64_t>(i),
                                                   static_cast<int64_t>(pos),
                                                   static_cast<int64_t>(end)) +
                    ",\"newText\":" + jsonQuote(newName) + "}";
                ++count;
                if (count >= 256) break;
            }
            pos = end;
        }
        if (count >= 256) break;
    }
    edits += "]";
    return "{\"changes\":{" + jsonQuote(uri) + ":" + edits + "}}";
}

std::string buildDocumentSymbolsResult(const std::string& source) {
    auto lines = splitSourceLines(source);
    std::string result = "[";
    size_t count = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string kind;
        std::string name = declarationName(lines[i], kind);
        if (name.empty()) continue;
        if (count > 0) result += ",";
        size_t pos = lines[i].find(name);
        result += "{\"name\":" + jsonQuote(name) +
            ",\"kind\":" + (kind == "function" ? "12" : "23") +
            ",\"range\":" + rangeJson(static_cast<int64_t>(i), static_cast<int64_t>(pos),
                                      static_cast<int64_t>(pos + name.size())) +
            ",\"selectionRange\":" + rangeJson(static_cast<int64_t>(i), static_cast<int64_t>(pos),
                                               static_cast<int64_t>(pos + name.size())) + "}";
        ++count;
    }
    result += "]";
    return result;
}

std::string buildWorkspaceSymbolsResult(
    const std::unordered_map<std::string, std::string>& documents, const std::string& query) {
    std::string loweredQuery = lowerAscii(query);
    std::string result = "[";
    size_t count = 0;
    for (const auto& [uri, source] : documents) {
        auto lines = splitSourceLines(source);
        for (size_t i = 0; i < lines.size(); ++i) {
            std::string kind;
            std::string name = declarationName(lines[i], kind);
            if (name.empty()) continue;
            if (!loweredQuery.empty() && lowerAscii(name).find(loweredQuery) == std::string::npos) continue;
            if (count > 0) result += ",";
            size_t pos = lines[i].find(name);
            result += "{\"name\":" + jsonQuote(name) +
                ",\"kind\":" + (kind == "function" ? "12" : "23") +
                ",\"location\":" + locationJson(uri, static_cast<int64_t>(i),
                                                static_cast<int64_t>(pos),
                                                static_cast<int64_t>(pos + name.size())) + "}";
            ++count;
            if (count >= 256) break;
        }
        if (count >= 256) break;
    }
    result += "]";
    return result;
}

std::string buildSignatureHelpResult(const std::string& source, int64_t line, int64_t character) {
    std::string currentLine;
    if (!getLine(source, line, currentLine)) return "{\"signatures\":[]}";
    size_t cursor = character <= 0 ? 0 : static_cast<size_t>(character);
    if (cursor > currentLine.size()) cursor = currentLine.size();
    size_t open = currentLine.rfind('(', cursor);
    if (open == std::string::npos) return "{\"signatures\":[]}";
    size_t nameEnd = open;
    while (nameEnd > 0 && currentLine[nameEnd - 1] == ' ') --nameEnd;
    size_t nameStart = nameEnd;
    while (nameStart > 0 && isWordChar(currentLine[nameStart - 1])) --nameStart;
    std::string functionName = currentLine.substr(nameStart, nameEnd - nameStart);
    if (functionName.empty()) return "{\"signatures\":[]}";
    auto lines = splitSourceLines(source);
    for (const std::string& text : lines) {
        std::string kind;
        std::string name = declarationName(text, kind);
        if (kind != "function" || name != functionName) continue;
        size_t paramsOpen = text.find('(');
        size_t paramsClose = text.find(')', paramsOpen == std::string::npos ? 0 : paramsOpen);
        if (paramsOpen == std::string::npos || paramsClose == std::string::npos) break;
        std::string paramsText = trimWhitespace(text.substr(paramsOpen + 1, paramsClose - paramsOpen - 1));
        std::string label = "function " + name + "(" + paramsText + ")";
        std::string json = "{\"signatures\":[{\"label\":" + jsonQuote(label) + ",\"parameters\":[";
        size_t pos = 0;
        bool first = true;
        while (pos <= paramsText.size()) {
            size_t comma = paramsText.find(',', pos);
            std::string param = trimWhitespace(paramsText.substr(
                pos, comma == std::string::npos ? std::string::npos : comma - pos));
            if (!param.empty()) {
                if (!first) json += ",";
                json += "{\"label\":" + jsonQuote(param) + "}";
                first = false;
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        json += "]}],\"activeSignature\":0,\"activeParameter\":0}";
        return json;
    }
    return "{\"signatures\":[]}";
}

std::string buildSemanticTokensResult(const std::string& source) {
    auto lines = splitSourceLines(source);
    std::string data = "[";
    bool first = true;
    int64_t previousLine = 0;
    int64_t previousStart = 0;
    static const char* keywords[] = {
        "function", "async", "await", "return", "if", "elif", "else", "for", "in",
        "while", "break", "continue", "struct", "import", "as", "stdlib", "try",
        "catch", "finally", "throw", "and", "or", "not", "true", "false"
    };
    for (size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
        const std::string& text = lines[lineIndex];
        size_t pos = 0;
        while (pos < text.size()) {
            char ch = text[pos];
            if (ch == '/' && pos + 1 < text.size() && text[pos + 1] == '/') break;
            if (ch == '"' || ch == '\'') {
                char quote = ch;
                ++pos;
                while (pos < text.size()) {
                    if (text[pos] == '\\' && pos + 1 < text.size()) { pos += 2; continue; }
                    if (text[pos++] == quote) break;
                }
                continue;
            }
            if (!isWordChar(ch) || (ch >= '0' && ch <= '9')) { ++pos; continue; }
            size_t end = pos;
            while (end < text.size() && isWordChar(text[end])) ++end;
            std::string word = text.substr(pos, end - pos);
            int tokenType = -1;
            for (const char* keyword : keywords) {
                if (word == keyword) { tokenType = 0; break; }
            }
            if (tokenType < 0) {
                if (word == "function" || isBuiltin(word)) tokenType = 1;
                else tokenType = 3;
            }
            if (!first) data += ",";
            int64_t deltaLine = static_cast<int64_t>(lineIndex) - previousLine;
            int64_t deltaStart = deltaLine == 0 ? static_cast<int64_t>(pos) - previousStart
                                                : static_cast<int64_t>(pos);
            data += nevaarize::formatDecimal(deltaLine) + "," + nevaarize::formatDecimal(deltaStart) +
                "," + nevaarize::formatDecimal(static_cast<int64_t>(end - pos)) + "," +
                nevaarize::formatDecimal(tokenType) + ",0";
            first = false;
            previousLine = static_cast<int64_t>(lineIndex);
            previousStart = static_cast<int64_t>(pos);
            pos = end;
        }
    }
    data += "]";
    return "{\"data\":" + data + "}";
}

std::string buildCodeActionsResult(const std::string& source, const std::string& uri,
                                   int64_t line, int64_t character) {
    (void)line;
    (void)character;
    std::string actions;
    auto appendAction = [&](const std::string& action) {
        if (!actions.empty()) actions += ",";
        actions += action;
    };
    auto lines = splitSourceLines(source);
    for (size_t i = 0; i < lines.size(); ++i) {
        size_t pos = lines[i].find("functiontion");
        if (pos == std::string::npos) continue;
        std::string edit = "{\"changes\":{" + jsonQuote(uri) + ":[{\"range\":" +
            rangeJson(static_cast<int64_t>(i), static_cast<int64_t>(pos),
                      static_cast<int64_t>(pos + 12)) +
            ",\"newText\":\"function\"}]}}";
        appendAction("{\"title\":\"Replace 'functiontion' with 'function'\",\"kind\":\"quickfix\","
                     "\"diagnostics\":[],\"edit\":" + edit + "}");
        break;
    }
    std::string formatted, formatError;
    if (formatter::formatSource(source, formatted, formatError) && formatted != source) {
        std::string endLine = "0";
        std::string endChar = "0";
        int64_t currentLine = 0;
        size_t lastStart = 0;
        for (size_t i = 0; i < source.size(); ++i) {
            if (source[i] == '\n') {
                ++currentLine;
                lastStart = i + 1;
            }
        }
        endLine = nevaarize::formatDecimal(currentLine);
        endChar = nevaarize::formatDecimal(static_cast<int64_t>(source.size() - lastStart));
        std::string edit = "{\"changes\":{" + jsonQuote(uri) + ":[{\"range\":" +
            rangeJson(0, 0, 0) + ",\"newText\":" + jsonQuote(formatted) + "}]}}";
        edit = "{\"changes\":{" + jsonQuote(uri) + ":[{\"range\":{\"start\":{\"line\":0,"
            "\"character\":0},\"end\":{\"line\":" + endLine + ",\"character\":" + endChar +
            "}},\"newText\":" + jsonQuote(formatted) + "}]}}";
        appendAction("{\"title\":\"Format document\",\"kind\":\"source.format\","
                     "\"diagnostics\":[],\"edit\":" + edit + "}");
    }
    return "[" + actions + "]";
}

namespace {

std::string normalizePath(const std::string& path) {
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t slash = path.find('/', pos);
        std::string part = path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (part.empty() || part == ".") {
        } else if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else {
            parts.push_back(part);
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    std::string out = "/";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += "/";
        out += parts[i];
    }
    return out;
}

std::string parentDirectory(const std::string& path) {
    size_t slash = path.rfind('/');
    return slash == std::string::npos || slash == 0 ? "/" : path.substr(0, slash);
}

std::vector<std::string> sortedDocumentUris(
    const std::unordered_map<std::string, std::string>& documents) {
    std::vector<std::string> uris;
    uris.reserve(documents.size());
    for (const auto& entry : documents) uris.push_back(entry.first);
    std::sort(uris.begin(), uris.end());
    return uris;
}

} // namespace

std::string buildWorkspaceDefinitionResult(
    const std::unordered_map<std::string, std::string>& documents,
    const std::string& uri, int64_t line, int64_t character) {
    auto current = documents.find(uri);
    if (current == documents.end()) return "[]";
    std::string word;
    int64_t startColumn = 0, endColumn = 0;
    if (!extractWordAt(current->second, line, character, word, startColumn, endColumn)) return "[]";
    for (const std::string& candidateUri : sortedDocumentUris(documents)) {
        const std::string& text = documents.at(candidateUri);
        auto lines = splitSourceLines(text);
        for (size_t i = 0; i < lines.size(); ++i) {
            std::string kind;
            std::string name = declarationName(lines[i], kind);
            if (!name.empty() && name == word) {
                size_t pos = lines[i].find(name);
                return "[" + locationJson(candidateUri, static_cast<int64_t>(i),
                                          static_cast<int64_t>(pos),
                                          static_cast<int64_t>(pos + name.size())) + "]";
            }
            std::string trimmed = trimWhitespace(lines[i]);
            if (trimmed.rfind(word + " =", 0) == 0) {
                size_t pos = lines[i].find(word);
                return "[" + locationJson(candidateUri, static_cast<int64_t>(i),
                                          static_cast<int64_t>(pos),
                                          static_cast<int64_t>(pos + word.size())) + "]";
            }
        }
    }
    return "[]";
}

std::string buildWorkspaceReferencesResult(
    const std::unordered_map<std::string, std::string>& documents,
    const std::string& uri, int64_t line, int64_t character) {
    auto current = documents.find(uri);
    if (current == documents.end()) return "[]";
    std::string word;
    int64_t startColumn = 0, endColumn = 0;
    if (!extractWordAt(current->second, line, character, word, startColumn, endColumn)) return "[]";
    std::string result = "[";
    size_t count = 0;
    for (const std::string& candidateUri : sortedDocumentUris(documents)) {
        auto lines = splitSourceLines(documents.at(candidateUri));
        for (size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
            const std::string& text = lines[lineIndex];
            size_t pos = 0;
            while (pos < text.size()) {
                if (!isWordChar(text[pos])) { ++pos; continue; }
                size_t end = pos;
                while (end < text.size() && isWordChar(text[end])) ++end;
                if (end - pos == word.size() && text.compare(pos, word.size(), word) == 0) {
                    if (count >= 256) break;
                    if (count > 0) result += ",";
                    result += locationJson(candidateUri, static_cast<int64_t>(lineIndex),
                                           static_cast<int64_t>(pos), static_cast<int64_t>(end));
                    ++count;
                }
                pos = end;
            }
            if (count >= 256) break;
        }
        if (count >= 256) break;
    }
    result += "]";
    return result;
}

std::string buildWorkspaceRenameResult(
    const std::unordered_map<std::string, std::string>& documents,
    const std::string& uri, int64_t line, int64_t character, const std::string& newName) {
    if (!isIdentifier(newName)) return "null";
    auto current = documents.find(uri);
    if (current == documents.end()) return "null";
    std::string word;
    int64_t startColumn = 0, endColumn = 0;
    if (!extractWordAt(current->second, line, character, word, startColumn, endColumn)) return "null";
    std::string changes;
    size_t total = 0;
    for (const std::string& candidateUri : sortedDocumentUris(documents)) {
        auto lines = splitSourceLines(documents.at(candidateUri));
        std::string edits;
        size_t editCount = 0;
        for (size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
            const std::string& text = lines[lineIndex];
            size_t pos = 0;
            while (pos < text.size()) {
                if (!isWordChar(text[pos])) { ++pos; continue; }
                size_t end = pos;
                while (end < text.size() && isWordChar(text[end])) ++end;
                if (end - pos == word.size() && text.compare(pos, word.size(), word) == 0) {
                    if (total >= 256) break;
                    if (editCount > 0) edits += ",";
                    edits += "{\"range\":" + rangeJson(static_cast<int64_t>(lineIndex),
                                                       static_cast<int64_t>(pos),
                                                       static_cast<int64_t>(end)) +
                        ",\"newText\":" + jsonQuote(newName) + "}";
                    ++editCount;
                    ++total;
                }
                pos = end;
            }
            if (total >= 256) break;
        }
        if (editCount > 0) {
            if (!changes.empty()) changes += ",";
            changes += jsonQuote(candidateUri) + ":[" + edits + "]";
        }
        if (total >= 256) break;
    }
    if (total == 0) return "null";
    return "{\"changes\":{" + changes + "}}";
}

std::string buildDocumentLinksResult(const std::string& source, const std::string& uri) {
    std::string documentPath = localPathFromUri(uri);
    if (documentPath == "<lsp>") return "[]";
    std::string baseDir = parentDirectory(documentPath);
    auto lines = splitSourceLines(source);
    std::string result = "[";
    size_t count = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string trimmed = trimWhitespace(lines[i]);
        if (trimmed.rfind("import \"", 0) != 0) continue;
        size_t firstQuote = lines[i].find('"');
        if (firstQuote == std::string::npos) continue;
        size_t secondQuote = lines[i].find('"', firstQuote + 1);
        if (secondQuote == std::string::npos || secondQuote - firstQuote <= 1 ||
            secondQuote - firstQuote > 512) continue;
        std::string target = lines[i].substr(firstQuote + 1, secondQuote - firstQuote - 1);
        if (target.find('\0') != std::string::npos) continue;
        std::string joined = target.rfind('/', 0) == 0 ? target : baseDir + "/" + target;
        std::string normalized = normalizePath(joined);
        if (baseDir != "/" && normalized.compare(0, baseDir.size(), baseDir) != 0) continue;
        if (count >= 64) break;
        if (count > 0) result += ",";
        result += "{\"range\":" + rangeJson(static_cast<int64_t>(i),
                                            static_cast<int64_t>(firstQuote),
                                            static_cast<int64_t>(secondQuote + 1)) +
            ",\"target\":" + jsonQuote("file://" + normalized) + "}";
        ++count;
    }
    result += "]";
    return result;
}


} // namespace lsp
} // namespace nevaarize
