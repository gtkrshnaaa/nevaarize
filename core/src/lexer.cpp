/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Lexer.cpp - Nevaarize Token Scanner Implementation
 *
 * Full implementation with underscore validation and fast keyword lookup.
 */

#include "lexer.hpp"
#include "numeric_text.hpp"
#include "diagnostic_text.hpp"
#include "stdio_io.hpp"
#include <charconv>
#include <array>
#include <algorithm>

namespace nevaarize {

namespace {

static bool isAllowedStringEscape(char c) {
    return c == 'n' || c == 't' || c == 'r' || c == '\\' || c == '"' || c == '\'' || c == '0' || c == 'x';
}

static bool isHexChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static std::string describeEscapeForError(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    if (u >= 0x20 && u < 0x7f) {
        return std::string("'\\") + static_cast<char>(c) + "'";
    }
    return std::string("byte 0x5C followed by ") + nevaarize::diagnostic_text::describeByte(c);
}

} // anonymous namespace

Lexer::Lexer(std::string_view src)
    : source(src)
    , start(0)
    , current(0)
    , line(1)
    , column(1)
    , startColumn(1) {}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;
    tokens.reserve(source.size() / 4);
    
    while (true) {
        Token tok = nextToken();
        tokens.push_back(tok);
        if (tok.type == TokenType::ENDOFFILE) break;
    }
    
    return tokens;
}

bool Lexer::hasMore() const {
    return current < source.size();
}

char Lexer::peek() const {
    if (isAtEnd()) return '\0';
    return source[current];
}

char Lexer::peekNext() const {
    if (current + 1 >= source.size()) return '\0';
    return source[current + 1];
}

char Lexer::advance() {
    char c = source[current++];
    if (c == '\n') {
        line++;
        column = 1;
    } else {
        column++;
    }
    return c;
}

bool Lexer::isAtEnd() const {
    return current >= source.size();
}

bool Lexer::match(char expected) {
    if (isAtEnd() || source[current] != expected) return false;
    advance();
    return true;
}

bool Lexer::isDigit(char c) {
    return c >= '0' && c <= '9';
}

bool Lexer::isAlpha(char c) {
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

bool Lexer::isAlphaNumeric(char c) {
    return isAlpha(c) || isDigit(c);
}

Token Lexer::makeToken(TokenType type) const {
    std::string_view lexeme = source.substr(start, current - start);
    return Token(type, lexeme, line, startColumn);
}

std::string Lexer::formatError(const std::string& message, int32_t errLine, int32_t errCol, size_t offset) const {
    std::string out = "\033[1;31merror\033[0m [Line " + nevaarize::formatDecimal(errLine) +
                      ", Col " + nevaarize::formatDecimal(errCol) + "]: " + message + "\n";
    
    // Find the start of the line
    size_t lineStart = offset;
    while (lineStart > 0 && source[lineStart - 1] != '\n') {
        lineStart--;
    }
    
    // Find the end of the line
    size_t lineEnd = offset;
    while (lineEnd < source.size() && source[lineEnd] != '\n') {
        lineEnd++;
    }
    
    std::string_view errorLineView = source.substr(lineStart, lineEnd - lineStart);
    std::string displayLine = nevaarize::diagnostic_text::sanitize(errorLineView);

    // Format visual pointer
    out += "  \033[34m|\033[0m\n";
    out += "  \033[34m|\033[0m ";
    out.append(displayLine);
    out += "\n";
    out += "  \033[34m|\033[0m ";
    size_t rawPrefix = errCol > 1 ? static_cast<size_t>(errCol - 1) : 0;
    out.append(nevaarize::diagnostic_text::pointerPrefix(errorLineView, rawPrefix));
    out += "\033[1;31m^\033[0m\n";

    return out;
}

Token Lexer::errorToken(const std::string& message) {
    size_t clampedOffset = std::min(current, source.size());
    errorMessages.push_back(formatError(message, line, column, clampedOffset));

    size_t tokStart = std::min(start, source.size());
    size_t tokLen = (clampedOffset > tokStart) ? (clampedOffset - tokStart) : 0;
    return Token::makeError(source.substr(tokStart, tokLen), line, startColumn);
}

void Lexer::skipWhitespace() {
    while (!isAtEnd()) {
        char c = peek();
        switch (c) {
            case ' ':
            case '\t':
            case '\r':
                advance();
                break;
            case '/':
                if (peekNext() == '/') {
                    skipLineComment();
                } else {
                    return;
                }
                break;
            default:
                return;
        }
    }
}

void Lexer::skipLineComment() {
    while (!isAtEnd() && peek() != '\n') {
        advance();
    }
}

Token Lexer::scanTripleString(bool isRaw, char quote, bool isFString) {
    bool invalidString = false;
    bool reportedEscape = false;
    int braceDepth = 0;
    while (!isAtEnd()) {
        char ch = peek();
        if (isFString) {
            if (ch == '{') {
                if (peekNext() == '{') { advance(); advance(); continue; }
                ++braceDepth;
                advance();
                continue;
            }
            if (ch == '}') {
                if (braceDepth == 0 && peekNext() == '}') { advance(); advance(); continue; }
                if (braceDepth > 0) --braceDepth;
                advance();
                continue;
            }
        }
        if (!isRaw && braceDepth == 0 && ch == '\\') {
            int32_t escLine = line;
            int32_t escColumn = column;
            size_t escOffset = current;
            advance();
            if (isAtEnd()) {
                return errorToken("Unterminated multiline string: trailing escape at end of file");
            }
            char escaped = peek();
            if (!isAllowedStringEscape(escaped)) {
                if (!reportedEscape) {
                    errorMessages.push_back(formatError(
                        "Invalid escape sequence " + describeEscapeForError(escaped) + " in multiline string literal",
                        escLine, escColumn, escOffset));
                    reportedEscape = true;
                }
                invalidString = true;
            } else if (escaped == 'x') {
                advance(); // consume 'x'
                if (isAtEnd() || !isHexChar(peek()) || current + 1 >= source.size() || !isHexChar(peekNext())) {
                    if (!reportedEscape) {
                        errorMessages.push_back(formatError(
                            "Invalid hex escape sequence '\\xNN': expected two hexadecimal digits",
                            escLine, escColumn, escOffset));
                        reportedEscape = true;
                    }
                    invalidString = true;
                    continue;
                }
                advance();
                advance();
                continue;
            }
            advance();
            continue;
        }
        if (braceDepth == 0 && ch == quote && peekNext() == quote && current + 2 < source.size() && source[current + 2] == quote) {
            advance();
            advance();
            advance();
            if (invalidString) {
                return Token::makeError(source.substr(start, current - start), line, startColumn);
            }
            return makeToken(isFString ? TokenType::FSTRING : TokenType::STRING);
        }
        advance();
    }
    return errorToken("Unterminated multiline string: reached end of file");
}

Token Lexer::scanString(char quote, bool isRaw, bool isFString) {
    if (peek() == quote && peekNext() == quote) {
        advance();
        advance();
        return scanTripleString(isRaw, quote, isFString);
    }
    bool invalidString = false;
    bool reportedEscape = false;
    bool reportedControl = false;
    int braceDepth = 0;
    while (!isAtEnd() && (braceDepth > 0 || peek() != quote)) {
        char ch = peek();
        if (ch == '\n' || ch == '\r') {
            return errorToken("Unterminated string: newline in string literal");
        }
        if (isFString) {
            if (ch == '{') {
                if (peekNext() == '{') { advance(); advance(); continue; }
                ++braceDepth;
                advance();
                continue;
            }
            if (ch == '}') {
                if (braceDepth == 0 && peekNext() == '}') { advance(); advance(); continue; }
                if (braceDepth > 0) --braceDepth;
                advance();
                continue;
            }
        }
        unsigned char raw = static_cast<unsigned char>(ch);
        if ((raw < 0x20 && ch != '\t') || raw == 0x7f) {
            if (!reportedControl) {
                errorMessages.push_back(formatError(
                    "Invalid control character in string literal",
                    line, column, current));
                reportedControl = true;
            }
            invalidString = true;
            advance();
            continue;
        }
        if (!isRaw && braceDepth == 0 && ch == '\\') {
            int32_t escLine = line;
            int32_t escColumn = column;
            size_t escOffset = current;
            advance();
            if (isAtEnd()) {
                return errorToken("Unterminated string: trailing escape at end of file");
            }
            char escaped = peek();
            if (escaped == '\n' || escaped == '\r') {
                return errorToken("Unterminated string: newline after escape");
            }
            if (!isAllowedStringEscape(escaped)) {
                if (!reportedEscape) {
                    errorMessages.push_back(formatError(
                        "Invalid escape sequence " + describeEscapeForError(escaped) + " in string literal",
                        escLine, escColumn, escOffset));
                    reportedEscape = true;
                }
                invalidString = true;
            } else if (escaped == 'x') {
                advance(); // consume 'x'
                if (isAtEnd() || !isHexChar(peek()) || current + 1 >= source.size() || !isHexChar(peekNext())) {
                    if (!reportedEscape) {
                        errorMessages.push_back(formatError(
                            "Invalid hex escape sequence '\\xNN': expected two hexadecimal digits",
                            escLine, escColumn, escOffset));
                        reportedEscape = true;
                    }
                    invalidString = true;
                    continue;
                }
                advance();
                advance();
                continue;
            }
            advance();
            continue;
        }
        advance();
    }

    if (isAtEnd()) {
        return errorToken("Unterminated string: reached end of file");
    }

    advance();
    if (invalidString) {
        return Token::makeError(source.substr(start, current - start), line, startColumn);
    }
    return makeToken(isFString ? TokenType::FSTRING : TokenType::STRING);
}

Token Lexer::scanNumber() {
    if (source[start] == '0' && (peek() == 'x' || peek() == 'X')) {
        advance(); // consume 'x' / 'X'
        size_t hexStart = current;
        while ((peek() >= '0' && peek() <= '9') ||
               (peek() >= 'a' && peek() <= 'f') ||
               (peek() >= 'A' && peek() <= 'F')) {
            advance();
        }
        if (current == hexStart) {
            return errorToken("Invalid hexadecimal literal: expected at least one hex digit");
        }
        if (isAlpha(peek()) || peek() == '_') {
            while (isAlphaNumeric(peek()) || peek() == '_') advance();
            return errorToken("Invalid numeric literal: unexpected suffix");
        }
        std::string_view hexDigits = source.substr(hexStart, current - hexStart);
        uint64_t uval = 0;
        auto res = std::from_chars(hexDigits.data(), hexDigits.data() + hexDigits.size(), uval, 16);
        if (res.ec != std::errc()) {
            return errorToken("Invalid hexadecimal literal: value out of range");
        }
        return Token::makeInt(source.substr(start, current - start), static_cast<int64_t>(uval), line, startColumn);
    }

    while (isDigit(peek())) advance();

    bool isFloat = false;
    if (peek() == '.') {
        if (!isDigit(peekNext())) {
            advance();
            return errorToken("Invalid floating point number: expected digit after '.'");
        }
        isFloat = true;
        advance();
        while (isDigit(peek())) advance();
    }

    if (peek() == 'e' || peek() == 'E') {
        size_t look = 1;
        if (current + look < source.size() && (source[current + look] == '+' || source[current + look] == '-')) {
            look++;
        }
        if (current + look >= source.size() || !isDigit(source[current + look])) {
            advance();
            if (peek() == '+' || peek() == '-') advance();
            return errorToken("Invalid floating point number: malformed exponent");
        }
        isFloat = true;
        advance();
        if (peek() == '+' || peek() == '-') advance();
        while (isDigit(peek())) advance();
    }

    if (isAlpha(peek()) || peek() == '_') {
        while (isAlphaNumeric(peek()) || peek() == '_') advance();
        return errorToken("Invalid numeric literal: unexpected suffix");
    }

    std::string_view lexeme = source.substr(start, current - start);

    if (isFloat) {
        double value = 0.0;
        auto status = nevaarize::stdio_io::parseDecimalDouble(lexeme, value);
        if (status != nevaarize::stdio_io::DoubleParseStatus::Ok) {
            return errorToken("Invalid floating point number");
        }
        return Token::makeFloat(lexeme, value, line, startColumn);
    } else {
        int64_t value = 0;
        auto result = std::from_chars(lexeme.data(), lexeme.data() + lexeme.size(), value);
        if (result.ec != std::errc()) {
            return errorToken("Invalid integer number");
        }
        return Token::makeInt(lexeme, value, line, startColumn);
    }
}

TokenType Lexer::checkKeyword(std::string_view lexeme) {
    switch (lexeme.size()) {
        case 2:
            if (lexeme == "if") return TokenType::IF;
            if (lexeme == "in") return TokenType::IN;
            if (lexeme == "as") return TokenType::AS;
            if (lexeme == "or") return TokenType::OR;
            return TokenType::IDENTIFIER;
        case 3:
            if (lexeme == "for") return TokenType::FOR;
            if (lexeme == "and") return TokenType::AND;
            if (lexeme == "try") return TokenType::TRY;
            return TokenType::IDENTIFIER;
        case 4:
            if (lexeme == "elif") return TokenType::ELIF;
            if (lexeme == "else") return TokenType::ELSE;
            if (lexeme == "true") return TokenType::TRUE;
            return TokenType::IDENTIFIER;
        case 5:
            if (lexeme == "async") return TokenType::ASYNC;
            if (lexeme == "await") return TokenType::AWAIT;
            if (lexeme == "while") return TokenType::WHILE;
            if (lexeme == "break") return TokenType::BREAK;
            if (lexeme == "false") return TokenType::FALSE;
            if (lexeme == "catch") return TokenType::CATCH;
            if (lexeme == "throw") return TokenType::THROW;
            return TokenType::IDENTIFIER;
        case 6:
            if (lexeme == "return") return TokenType::RETURN;
            if (lexeme == "struct") return TokenType::STRUCT;
            if (lexeme == "import") return TokenType::IMPORT;
            if (lexeme == "stdlib") return TokenType::STDLIB;
            return TokenType::IDENTIFIER;
        case 7:
            if (lexeme == "finally") return TokenType::FINALLY;
            return TokenType::IDENTIFIER;
        case 8:
            if (lexeme == "function") return TokenType::FUNC;
            if (lexeme == "continue") return TokenType::CONTINUE;
            return TokenType::IDENTIFIER;
        default:
            return TokenType::IDENTIFIER;
    }
}

Token Lexer::scanIdentifier() {
    bool sawUnderscore = false;
    while (isAlphaNumeric(peek()) || peek() == '_') {
        if (peek() == '_') sawUnderscore = true;
        advance();
    }

    std::string_view lexeme = source.substr(start, current - start);
    if (sawUnderscore) {
        errorMessages.push_back(formatError(
            "Underscore '_' is not allowed in identifiers (No-Underscore Policy)",
            line, startColumn, start));
        return Token::makeError(lexeme, line, startColumn);
    }
    TokenType type = checkKeyword(lexeme);
    return makeToken(type);
}

Token Lexer::nextToken() {
    skipWhitespace();

    start = current;
    startColumn = column;

    if (isAtEnd()) {
        return makeToken(TokenType::ENDOFFILE);
    }

    char c = advance();

    if (c == '\n') {
        return makeToken(TokenType::NEWLINE);
    }

    if (isDigit(c)) {
        return scanNumber();
    }

    if (c == 'r' && (peek() == '"' || peek() == '\'')) {
        char q = advance();
        return scanString(q, true, false);
    }

    if (c == 'f' && (peek() == '"' || peek() == '\'')) {
        char q = advance();
        return scanString(q, false, true);
    }

    if (isAlpha(c)) {
        return scanIdentifier();
    }

    if (c == '"' || c == '\'') {
        return scanString(c, false, false);
    }

    switch (c) {
        case '(': return makeToken(TokenType::LPAREN);
        case ')': return makeToken(TokenType::RPAREN);
        case '{': return makeToken(TokenType::LBRACE);
        case '}': return makeToken(TokenType::RBRACE);
        case '[': return makeToken(TokenType::LBRACKET);
        case ']': return makeToken(TokenType::RBRACKET);
        case ',': return makeToken(TokenType::COMMA);
        case '.':
            if (peek() == '.' && peekNext() == '.') {
                advance();
                advance();
                return makeToken(TokenType::DOTDOTDOT);
            }
            return makeToken(TokenType::DOT);
        case ':': return makeToken(TokenType::COLON);
        case ';': return makeToken(TokenType::SEMICOLON);
        case '?': return makeToken(TokenType::QUESTION);
        case '+': return makeToken(match('=') ? TokenType::PLUSEQUAL : TokenType::PLUS);
        case '-': return makeToken(match('=') ? TokenType::MINUSEQUAL : TokenType::MINUS);
        case '*': return makeToken(match('=') ? TokenType::STAREQUAL : TokenType::STAR);
        case '/': return makeToken(match('=') ? TokenType::SLASHEQUAL : TokenType::SLASH);
        case '%': return makeToken(match('=') ? TokenType::PERCENTEQUAL : TokenType::PERCENT);

        case '=':
            if (match('=')) return makeToken(TokenType::EQUALEQUAL);
            if (match('>')) return makeToken(TokenType::FATARROW);
            return makeToken(TokenType::EQUAL);
        case '!':
            return makeToken(match('=') ? TokenType::BANGEQUAL : TokenType::BANG);
        case '<':
            if (match('<')) return makeToken(TokenType::LSHIFT);
            return makeToken(match('=') ? TokenType::LESSEQUAL : TokenType::LESS);
        case '>':
            if (match('>')) return makeToken(TokenType::RSHIFT);
            return makeToken(match('=') ? TokenType::GREATEREQUAL : TokenType::GREATER);
        case '&':
            if (match('&')) return makeToken(TokenType::AND);
            return makeToken(TokenType::AMPERSAND);
        case '|':
            if (match('|')) return makeToken(TokenType::OR);
            return makeToken(TokenType::PIPE);
        case '^': return makeToken(TokenType::CARET);
        case '~': return makeToken(TokenType::TILDE);

        case '_': {
            while (isAlphaNumeric(peek()) || peek() == '_') advance();
            errorMessages.push_back(formatError(
                "Underscore '_' is not allowed as identifier start (No-Underscore Policy)",
                line, startColumn, start));
            return Token::makeError(source.substr(start, current - start), line, startColumn);
        }

        default:
            return errorToken("Unexpected character: " + nevaarize::diagnostic_text::describeByte(c));
    }
}

} // namespace nevaarize
