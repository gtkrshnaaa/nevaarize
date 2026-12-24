#include "lsp_protocol.hpp"

#include "grammar.hpp"
#include "ascii_ctype.hpp"
#include "numeric_text.hpp"

#include <cctype>
#include <cstdint>
#include <string>

namespace nevaarize {
namespace lsp {
namespace {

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

bool parseNumberAt(const std::string& text, size_t start, int64_t& value) {
    if (start >= text.size() || !nevaarize::ascii::isDigit(static_cast<unsigned char>(text[start]))) {
        return false;
    }
    int64_t result = 0;
    size_t index = start;
    while (index < text.size() &&
           nevaarize::ascii::isDigit(static_cast<unsigned char>(text[index]))) {
        int digit = text[index] - '0';
        if (result > 100000000LL) return false;
        result = result * 10 + digit;
        ++index;
    }
    value = result;
    return true;
}

int severityNumber(DiagLevel level) {
    switch (level) {
        case DiagLevel::ERROR: return 1;
        case DiagLevel::WARNING: return 2;
        case DiagLevel::PERF: return 4;
    }
    return 1;
}

} // namespace

std::string buildPublishDiagnostics(const std::string& uri, const std::string& source) {
    GrammarChecker checker;
    AnalysisResult analysis = checker.analyzeSource(source, localPathFromUri(uri));
    std::string diagnostics = "[";
    for (size_t index = 0; index < analysis.diagnostics.size(); ++index) {
        const Diagnostic& diagnostic = analysis.diagnostics[index];
        if (index > 0) diagnostics += ",";
        std::string message = stripAnsi(diagnostic.message);
        int64_t line = diagnostic.line > 0 ? static_cast<int64_t>(diagnostic.line) - 1 : 0;
        int64_t column = diagnostic.column > 0 ? static_cast<int64_t>(diagnostic.column) - 1 : 0;
        if (diagnostic.line <= 0) {
            size_t linePos = message.find("[Line ");
            size_t colPos = message.find(", Col ");
            size_t closePos = message.find("]: ");
            if (linePos != std::string::npos && colPos != std::string::npos &&
                closePos != std::string::npos && linePos < colPos && colPos < closePos) {
                int64_t parsedLine = 0;
                int64_t parsedColumn = 0;
                if (parseNumberAt(message, linePos + 6, parsedLine) &&
                    parseNumberAt(message, colPos + 6, parsedColumn)) {
                    if (parsedLine > 0) line = parsedLine - 1;
                    if (parsedColumn > 0) column = parsedColumn - 1;
                    message = message.substr(closePos + 3);
                }
            }
        }
        size_t newline = message.find_first_of("\r\n");
        if (newline != std::string::npos) message.resize(newline);
        message = trimWhitespace(message);
        if (message.empty()) message = "Nevaarize diagnostic";
        if (line < 0) line = 0;
        if (column < 0) column = 0;
        std::string range =
            "{\"start\":{\"line\":" + nevaarize::formatDecimal(line) +
            ",\"character\":" + nevaarize::formatDecimal(column) +
            "},\"end\":{\"line\":" + nevaarize::formatDecimal(line) +
            ",\"character\":" + nevaarize::formatDecimal(column + 1) + "}}";
        diagnostics += "{\"range\":" + range +
            ",\"severity\":" + nevaarize::formatDecimal(severityNumber(diagnostic.level)) +
            ",\"code\":" + jsonQuote(diagnostic.ruleId) +
            ",\"source\":\"nevaarize\",\"message\":" + jsonQuote(message) + "}";
    }
    diagnostics += "]";
    return "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":" +
        jsonQuote(uri) + ",\"diagnostics\":" + diagnostics + "}}";
}

} // namespace lsp
} // namespace nevaarize
