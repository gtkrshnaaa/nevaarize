#include "dap_expr.hpp"
#include "evaluator.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace nevaarize::dap {
namespace {

constexpr size_t kMaxExpressionBytes = 1024;
constexpr size_t kMaxTokens = 128;
constexpr int kMaxDepth = 32;

enum class Kind : uint8_t {
    End, Int, Float, String, Identifier,
    Plus, Minus, Star, Slash, Percent,
    Eq, Ne, Lt, Le, Gt, Ge, And, Or, Not,
    LParen, RParen, LBracket, RBracket, Dot, Comma
};

struct ExprToken {
    Kind kind = Kind::End;
    std::string text;
    int64_t intValue = 0;
    double floatValue = 0.0;
};

bool tokenize(const std::string& input, std::vector<ExprToken>& tokens, std::string& error) {
    size_t pos = 0;
    while (pos < input.size()) {
        char ch = input[pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') { ++pos; continue; }
        if (tokens.size() + 1 >= kMaxTokens) {
            error = "Expression token limit exceeded";
            return false;
        }
        if ((ch >= '0' && ch <= '9') || (ch == '.' && pos + 1 < input.size() &&
                                          input[pos + 1] >= '0' && input[pos + 1] <= '9')) {
            size_t start = pos;
            bool isFloat = false;
            while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') ++pos;
            if (pos < input.size() && input[pos] == '.') {
                isFloat = true;
                ++pos;
                while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') ++pos;
            }
            std::string raw = input.substr(start, pos - start);
            ExprToken token;
            token.text = raw;
            errno = 0;
            if (isFloat) {
                char* end = nullptr;
                token.floatValue = std::strtod(raw.c_str(), &end);
                if (errno != 0 || !end || *end != '\0' || !std::isfinite(token.floatValue)) {
                    error = "Invalid floating-point literal";
                    return false;
                }
                token.kind = Kind::Float;
            } else {
                uint64_t value = 0;
                for (char digit : raw) {
                    uint64_t next = value * 10 + static_cast<uint64_t>(digit - '0');
                    if (next < value) {
                        error = "Integer literal overflow";
                        return false;
                    }
                    value = next;
                }
                if (value > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                    error = "Integer literal overflow";
                    return false;
                }
                token.intValue = static_cast<int64_t>(value);
                token.kind = Kind::Int;
            }
            tokens.push_back(std::move(token));
            continue;
        }
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_') {
            size_t start = pos;
            while (pos < input.size()) {
                char c = input[pos];
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '_')) break;
                ++pos;
            }
            ExprToken token;
            token.text = input.substr(start, pos - start);
            token.kind = Kind::Identifier;
            tokens.push_back(std::move(token));
            continue;
        }
        if (ch == '"') {
            ++pos;
            std::string value;
            bool closed = false;
            while (pos < input.size()) {
                char c = input[pos++];
                if (c == '"') { closed = true; break; }
                if (c == '\\') {
                    if (pos >= input.size()) break;
                    char esc = input[pos++];
                    if (esc == 'n') value.push_back('\n');
                    else if (esc == 't') value.push_back('\t');
                    else if (esc == 'r') value.push_back('\r');
                    else if (esc == '\\' || esc == '"') value.push_back(esc);
                    else { error = "Unsupported string escape"; return false; }
                } else {
                    value.push_back(c);
                }
                if (value.size() > 256) {
                    error = "String literal exceeds bound";
                    return false;
                }
            }
            if (!closed) {
                error = "Unterminated string literal";
                return false;
            }
            ExprToken token;
            token.kind = Kind::String;
            token.text = std::move(value);
            tokens.push_back(std::move(token));
            continue;
        }
        auto push = [&](Kind kind, size_t length) {
            ExprToken token;
            token.kind = kind;
            token.text = input.substr(pos, length);
            tokens.push_back(std::move(token));
            pos += length;
        };
        char next = pos + 1 < input.size() ? input[pos + 1] : '\0';
        switch (ch) {
            case '+': push(Kind::Plus, 1); break;
            case '-': push(Kind::Minus, 1); break;
            case '*': push(Kind::Star, 1); break;
            case '/': push(Kind::Slash, 1); break;
            case '%': push(Kind::Percent, 1); break;
            case '(': push(Kind::LParen, 1); break;
            case ')': push(Kind::RParen, 1); break;
            case '[': push(Kind::LBracket, 1); break;
            case ']': push(Kind::RBracket, 1); break;
            case '.': push(Kind::Dot, 1); break;
            case ',': push(Kind::Comma, 1); break;
            case '=':
                if (next == '=') push(Kind::Eq, 2);
                else { error = "Unexpected '='"; return false; }
                break;
            case '!':
                if (next == '=') push(Kind::Ne, 2);
                else push(Kind::Not, 1);
                break;
            case '<':
                if (next == '=') push(Kind::Le, 2);
                else push(Kind::Lt, 1);
                break;
            case '>':
                if (next == '=') push(Kind::Ge, 2);
                else push(Kind::Gt, 1);
                break;
            case '&':
                if (next == '&') push(Kind::And, 2);
                else { error = "Unsupported operator '&'"; return false; }
                break;
            case '|':
                if (next == '|') push(Kind::Or, 2);
                else { error = "Unsupported operator '|'"; return false; }
                break;
            default:
                error = std::string("Unsupported expression character: ") + ch;
                return false;
        }
    }
    ExprToken end;
    end.kind = Kind::End;
    tokens.push_back(std::move(end));
    return true;
}

int64_t asInt(const Value& value) {
    return value.isBool() ? (value.boolVal ? 1 : 0) : value.intVal;
}

bool numericBinary(Kind op, const Value& lhs, const Value& rhs, Value& out, std::string& error) {
    if (!lhs.isNumericLike() || !rhs.isNumericLike()) {
        error = "Numeric operator requires numbers";
        return false;
    }
    bool useFloat = lhs.isFloat() || rhs.isFloat() || op == Kind::Slash;
    if (!useFloat) {
        int64_t a = asInt(lhs);
        int64_t b = asInt(rhs);
        int64_t result = 0;
        if (op == Kind::Plus) {
            if (__builtin_add_overflow(a, b, &result)) { error = "Integer overflow"; return false; }
        } else if (op == Kind::Minus) {
            if (__builtin_sub_overflow(a, b, &result)) { error = "Integer overflow"; return false; }
        } else if (op == Kind::Star) {
            if (__builtin_mul_overflow(a, b, &result)) { error = "Integer overflow"; return false; }
        } else if (op == Kind::Percent) {
            if (b == 0) { error = "Division by zero"; return false; }
            if (a == std::numeric_limits<int64_t>::min() && b == -1) {
                error = "Integer overflow";
                return false;
            }
            result = a % b;
        } else {
            error = "Unsupported numeric operator";
            return false;
        }
        out = Value::fromInt(result);
        return true;
    }
    double a = lhs.asDouble();
    double b = rhs.asDouble();
    double result = 0.0;
    if (op == Kind::Plus) result = a + b;
    else if (op == Kind::Minus) result = a - b;
    else if (op == Kind::Star) result = a * b;
    else if (op == Kind::Slash) {
        if (b == 0.0) { error = "Division by zero"; return false; }
        result = a / b;
    } else if (op == Kind::Percent) {
        if (b == 0.0) { error = "Division by zero"; return false; }
        result = std::fmod(a, b);
    } else {
        error = "Unsupported numeric operator";
        return false;
    }
    if (!std::isfinite(result)) {
        error = "Non-finite numeric result";
        return false;
    }
    out = Value::fromFloat(result);
    return true;
}

bool compareValues(Kind op, const Value& lhs, const Value& rhs, bool& result, std::string& error) {
    if (op == Kind::Eq || op == Kind::Ne) {
        if (lhs.isNumericLike() && rhs.isNumericLike()) {
            bool equal = lhs.asDouble() == rhs.asDouble();
            result = op == Kind::Eq ? equal : !equal;
            return true;
        }
        if (lhs.type != rhs.type) {
            result = op == Kind::Ne;
            return true;
        }
        if (lhs.isString() || lhs.isNil() || lhs.isBool() || lhs.isInt() || lhs.isFloat()) {
            bool equal = lhs == rhs;
            result = op == Kind::Eq ? equal : !equal;
            return true;
        }
        error = "Equality supports scalar values only";
        return false;
    }
    if (lhs.isNumericLike() && rhs.isNumericLike()) {
        double a = lhs.asDouble();
        double b = rhs.asDouble();
        if (op == Kind::Lt) result = a < b;
        else if (op == Kind::Le) result = a <= b;
        else if (op == Kind::Gt) result = a > b;
        else result = a >= b;
        return true;
    }
    if (lhs.isString() && rhs.isString() && lhs.stringVal && rhs.stringVal) {
        int cmp = lhs.stringVal->compare(*rhs.stringVal);
        if (op == Kind::Lt) result = cmp < 0;
        else if (op == Kind::Le) result = cmp <= 0;
        else if (op == Kind::Gt) result = cmp > 0;
        else result = cmp >= 0;
        return true;
    }
    error = "Ordering requires two numbers or two strings";
    return false;
}

class Parser {
public:
    Parser(const std::vector<ExprToken>& tokens,
           const std::unordered_map<std::string, Value>& variables,
           std::string& error)
        : tokens_(tokens), variables_(variables), error_(error) {}

    bool parse(Value& out) {
        out = parseOr(0);
        if (!error_.empty()) return false;
        if (peek().kind != Kind::End) {
            error_ = "Unexpected trailing expression token";
            return false;
        }
        return true;
    }

private:
    const std::vector<ExprToken>& tokens_;
    const std::unordered_map<std::string, Value>& variables_;
    std::string& error_;
    size_t pos_ = 0;

    const ExprToken& peek() const { return tokens_[pos_ < tokens_.size() ? pos_ : tokens_.size() - 1]; }
    const ExprToken& advance() {
        const ExprToken& token = peek();
        if (pos_ + 1 < tokens_.size()) ++pos_;
        return token;
    }
    bool match(Kind kind) {
        if (peek().kind != kind) return false;
        advance();
        return true;
    }
    bool depthOk(int depth) {
        if (depth > kMaxDepth) {
            error_ = "Expression nesting limit exceeded";
            return false;
        }
        return true;
    }

    Value parseOr(int depth) {
        if (!depthOk(depth)) return Value::nil();
        Value lhs = parseAnd(depth + 1);
        while (error_.empty() && (peek().kind == Kind::Or ||
               (peek().kind == Kind::Identifier && peek().text == "or"))) {
            advance();
            Value rhs = parseAnd(depth + 1);
            if (!error_.empty()) break;
            lhs = Value::fromBool(lhs.isTruthy() || rhs.isTruthy());
        }
        return lhs;
    }

    Value parseAnd(int depth) {
        if (!depthOk(depth)) return Value::nil();
        Value lhs = parseEquality(depth + 1);
        while (error_.empty() && (peek().kind == Kind::And ||
               (peek().kind == Kind::Identifier && peek().text == "and"))) {
            advance();
            Value rhs = parseEquality(depth + 1);
            if (!error_.empty()) break;
            lhs = Value::fromBool(lhs.isTruthy() && rhs.isTruthy());
        }
        return lhs;
    }

    Value parseEquality(int depth) {
        Value lhs = parseComparison(depth + 1);
        while (error_.empty() && (peek().kind == Kind::Eq || peek().kind == Kind::Ne)) {
            Kind op = advance().kind;
            Value rhs = parseComparison(depth + 1);
            if (!error_.empty()) break;
            bool result = false;
            if (!compareValues(op, lhs, rhs, result, error_)) break;
            lhs = Value::fromBool(result);
        }
        return lhs;
    }

    Value parseComparison(int depth) {
        Value lhs = parseAdditive(depth + 1);
        while (error_.empty() && (peek().kind == Kind::Lt || peek().kind == Kind::Le ||
               peek().kind == Kind::Gt || peek().kind == Kind::Ge)) {
            Kind op = advance().kind;
            Value rhs = parseAdditive(depth + 1);
            if (!error_.empty()) break;
            bool result = false;
            if (!compareValues(op, lhs, rhs, result, error_)) break;
            lhs = Value::fromBool(result);
        }
        return lhs;
    }

    Value parseAdditive(int depth) {
        Value lhs = parseMultiplicative(depth + 1);
        while (error_.empty() && (peek().kind == Kind::Plus || peek().kind == Kind::Minus)) {
            Kind op = advance().kind;
            Value rhs = parseMultiplicative(depth + 1);
            if (!error_.empty()) break;
            if (op == Kind::Plus && lhs.isString() && rhs.isString()) {
                if (!lhs.stringVal || !rhs.stringVal ||
                    lhs.stringVal->size() + rhs.stringVal->size() > 4096) {
                    error_ = "String result exceeds bound";
                    break;
                }
                lhs = Value::fromString(*lhs.stringVal + *rhs.stringVal);
                continue;
            }
            Value result;
            if (!numericBinary(op, lhs, rhs, result, error_)) break;
            lhs = std::move(result);
        }
        return lhs;
    }

    Value parseMultiplicative(int depth) {
        Value lhs = parseUnary(depth + 1);
        while (error_.empty() && (peek().kind == Kind::Star || peek().kind == Kind::Slash ||
               peek().kind == Kind::Percent)) {
            Kind op = advance().kind;
            Value rhs = parseUnary(depth + 1);
            if (!error_.empty()) break;
            Value result;
            if (!numericBinary(op, lhs, rhs, result, error_)) break;
            lhs = std::move(result);
        }
        return lhs;
    }

    Value parseUnary(int depth) {
        if (!depthOk(depth)) return Value::nil();
        if (match(Kind::Minus)) {
            Value value = parseUnary(depth + 1);
            if (!error_.empty()) return Value::nil();
            if (!value.isNumericLike()) { error_ = "Unary minus requires number"; return Value::nil(); }
            if (value.isInt()) {
                if (value.intVal == std::numeric_limits<int64_t>::min()) {
                    error_ = "Integer overflow";
                    return Value::nil();
                }
                return Value::fromInt(-value.intVal);
            }
            if (value.isBool()) return Value::fromInt(-(value.boolVal ? 1 : 0));
            return Value::fromFloat(-value.floatVal);
        }
        bool unaryNot = match(Kind::Not);
        if (!unaryNot && peek().kind == Kind::Identifier && peek().text == "not") {
            advance();
            unaryNot = true;
        }
        if (unaryNot) {
            Value value = parseUnary(depth + 1);
            if (!error_.empty()) return Value::nil();
            return Value::fromBool(!value.isTruthy());
        }
        return parsePostfix(depth + 1);
    }

    Value parsePostfix(int depth) {
        Value value = parsePrimary(depth + 1);
        while (error_.empty() && (peek().kind == Kind::Dot || peek().kind == Kind::LBracket)) {
            if (match(Kind::Dot)) {
                if (peek().kind != Kind::Identifier) {
                    error_ = "Member name expected after '.'";
                    return Value::nil();
                }
                std::string member = advance().text;
                bool found = false;
                if (value.isMap() && value.mapVal) {
                    auto it = value.mapVal->entries.find(Value::fromString(member));
                    if (it != value.mapVal->entries.end()) { value = it->second; found = true; }
                } else if (value.isStruct() && value.structVal) {
                    auto it = value.structVal->fields.find(member);
                    if (it != value.structVal->fields.end()) { value = it->second; found = true; }
                }
                if (!found) {
                    error_ = "Unknown member: " + member;
                    return Value::nil();
                }
                continue;
            }
            advance();
            Value key = parseOr(depth + 1);
            if (!error_.empty()) return Value::nil();
            if (!match(Kind::RBracket)) {
                error_ = "Missing ']'";
                return Value::nil();
            }
            if (value.isArray() && value.arrayVal && key.isInt()) {
                if (key.intVal < 0 || static_cast<uint64_t>(key.intVal) >= value.arrayVal->size()) {
                    error_ = "Array index out of bounds";
                    return Value::nil();
                }
                value = (*value.arrayVal)[static_cast<size_t>(key.intVal)];
            } else if (value.isMap() && value.mapVal &&
                       (key.isString() || key.isInt() || key.isBool())) {
                auto it = value.mapVal->entries.find(key);
                if (it == value.mapVal->entries.end()) {
                    error_ = "Map key not found";
                    return Value::nil();
                }
                value = it->second;
            } else {
                error_ = "Unsupported index target or key type";
                return Value::nil();
            }
        }
        return value;
    }

    Value parsePrimary(int depth) {
        if (!depthOk(depth)) return Value::nil();
        const ExprToken& token = peek();
        if (token.kind == Kind::Int) { advance(); return Value::fromInt(token.intValue); }
        if (token.kind == Kind::Float) { advance(); return Value::fromFloat(token.floatValue); }
        if (token.kind == Kind::String) { advance(); return Value::fromString(token.text); }
        if (token.kind == Kind::Identifier) {
            std::string name = advance().text;
            if (name == "true") return Value::fromBool(true);
            if (name == "false") return Value::fromBool(false);
            if (name == "nil" || name == "null") return Value::nil();
            auto it = variables_.find(name);
            if (it == variables_.end()) {
                error_ = "Undefined variable: " + name;
                return Value::nil();
            }
            return it->second;
        }
        if (match(Kind::LParen)) {
            Value value = parseOr(depth + 1);
            if (!error_.empty()) return Value::nil();
            if (!match(Kind::RParen)) { error_ = "Missing ')'"; return Value::nil(); }
            return value;
        }
        error_ = "Unexpected token in expression";
        return Value::nil();
    }
};

} // namespace

bool evaluateExpression(const std::string& expression,
                        const std::unordered_map<std::string, Value>& variables,
                        Value& out, std::string& error) {
    error.clear();
    if (expression.size() > kMaxExpressionBytes) {
        error = "Expression exceeds 1024-byte bound";
        return false;
    }
    if (expression.empty()) {
        error = "Expression is empty";
        return false;
    }
    std::vector<ExprToken> tokens;
    tokens.reserve(32);
    if (!tokenize(expression, tokens, error)) return false;
    Parser parser(tokens, variables, error);
    return parser.parse(out);
}

} // namespace nevaarize::dap
