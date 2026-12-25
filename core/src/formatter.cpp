#include "formatter.hpp"
#include "console.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "stdio_io.hpp"

#include <algorithm>
#include <cctype>
#include <sys/stat.h>
#include <vector>

namespace nevaarize {
namespace formatter {

namespace {

bool tokenizeSource(const std::string& source, std::vector<Token>& tokens, std::string& error) {
    Lexer lexer(source);
    tokens = lexer.tokenize();
    if (!lexer.errors().empty()) {
        error = lexer.errors().front();
        return false;
    }
    Parser parser(tokens, source);
    parser.parse();
    if (parser.hasErrors()) {
        error = parser.errors().front();
        return false;
    }
    return true;
}

bool sameTokens(const std::vector<Token>& left, const std::vector<Token>& right) {
    if (left.size() != right.size()) return false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (left[i].type != right[i].type || left[i].lexeme != right[i].lexeme) return false;
    }
    return true;
}

struct LineDelta {
    int opens = 0;
    int closes = 0;
    int leadingClosers = 0;
};

LineDelta scanLine(const std::string& line) {
    LineDelta delta;
    size_t index = 0;
    while (index < line.size()) {
        char ch = line[index];
        if (ch == '}' && delta.opens == 0 && delta.closes == 0 && delta.leadingClosers == 0) {
            ++delta.leadingClosers;
        }
        if (ch != '}') {
            if (delta.leadingClosers > 0) {
                // Leading closer counting stops at the first non-closer.
                delta.leadingClosers += 1000000;
            }
        }
        if (ch == '/' && index + 1 < line.size() && line[index + 1] == '/') break;
        if (ch == '"' || ch == '\'') {
            char quote = ch;
            ++index;
            while (index < line.size()) {
                char inner = line[index++];
                if (inner == '\\' && index < line.size()) {
                    ++index;
                    continue;
                }
                if (inner == quote) break;
            }
            continue;
        }
        if (ch == '{') ++delta.opens;
        else if (ch == '}') ++delta.closes;
        ++index;
    }
    if (delta.leadingClosers >= 1000000) delta.leadingClosers -= 1000000;
    return delta;
}

std::string trimLine(const std::string& line) {
    size_t begin = 0;
    size_t end = line.size();
    while (begin < end && (line[begin] == ' ' || line[begin] == '\t')) ++begin;
    while (end > begin && (line[end - 1] == ' ' || line[end - 1] == '\t' || line[end - 1] == '\r')) --end;
    return line.substr(begin, end - begin);
}

} // namespace

bool formatSource(const std::string& input, std::string& output, std::string& error) {
    std::vector<Token> inputTokens;
    std::string parseError;
    if (!tokenizeSource(input, inputTokens, parseError)) {
        error = "cannot format invalid source: " + parseError;
        return false;
    }

    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= input.size()) {
        size_t end = input.find('\n', start);
        std::string line = input.substr(start, end == std::string::npos ? std::string::npos : end - start);
        lines.push_back(trimLine(line));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    while (!lines.empty() && lines.front().empty()) lines.erase(lines.begin());
    while (!lines.empty() && lines.back().empty()) lines.pop_back();

    std::string canonical;
    int depth = 0;
    bool previousBlank = false;
    for (const std::string& content : lines) {
        if (content.empty()) {
            if (!previousBlank && !canonical.empty()) canonical += "\n";
            previousBlank = true;
            continue;
        }
        previousBlank = false;
        LineDelta delta = scanLine(content);
        int indentDepth = std::max(0, depth - delta.leadingClosers);
        canonical.append(static_cast<size_t>(indentDepth) * 4, ' ');
        canonical += content;
        canonical += "\n";
        depth = std::max(0, depth + delta.opens - delta.closes);
    }

    std::vector<Token> outputTokens;
    if (!tokenizeSource(canonical, outputTokens, parseError) ||
        !sameTokens(inputTokens, outputTokens)) {
        error = "formatter parse-equivalence check failed";
        return false;
    }
    output = std::move(canonical);
    return true;
}

int runCli(const std::vector<std::string>& args, const char* program) {
    bool checkOnly = false;
    std::vector<std::string> files;
    for (const std::string& arg : args) {
        if (arg == "--check" || arg == "-c") {
            checkOnly = true;
        } else if (arg == "-h" || arg == "--help") {
            nevaarize::console::out << "Usage: " << program << " fmt [--check] <file.nva> [...]"
                                    << nevaarize::console::endl;
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            nevaarize::console::err << "fmt: unknown option: " << arg << nevaarize::console::endl;
            return 2;
        } else {
            files.push_back(arg);
        }
    }
    if (files.empty()) {
        nevaarize::console::err << "Usage: " << program << " fmt [--check] <file.nva> [...]"
                                << nevaarize::console::endl;
        return 2;
    }
    int status = 0;
    for (const std::string& path : files) {
        std::string source;
        if (!nevaarize::stdio_io::readFile(path, source)) {
            nevaarize::console::err << "fmt: cannot read file: " << path << nevaarize::console::endl;
            status = 1;
            continue;
        }
        std::string formatted;
        std::string error;
        if (!formatSource(source, formatted, error)) {
            nevaarize::console::err << "fmt: " << path << ": " << error << nevaarize::console::endl;
            status = 1;
            continue;
        }
        if (formatted == source) continue;
        if (checkOnly) {
            nevaarize::console::out << "would reformat: " << path << nevaarize::console::endl;
            status = 1;
            continue;
        }
        struct stat st {};
        unsigned int mode = 0600;
        if (::stat(path.c_str(), &st) == 0) mode = static_cast<unsigned int>(st.st_mode & 0777);
        if (!nevaarize::stdio_io::writeFileAtomic(path, formatted, mode)) {
            nevaarize::console::err << "fmt: write failed: " << path << nevaarize::console::endl;
            status = 1;
        }
    }
    return status;
}

} // namespace formatter
} // namespace nevaarize
