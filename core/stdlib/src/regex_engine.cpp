#include "regex_engine.hpp"

#include <cctype>
#include <functional>
#include <memory>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

constexpr size_t kMaxPatternBytes = 4096;

enum class NodeKind { Empty, Literal, Any, Class, AnchorStart, AnchorEnd, Seq, Alt, Repeat };

struct CharClass {
    bool negate = false;
    bool bits[256] = {};
    void add(unsigned char ch) { bits[ch] = true; }
    void addRange(unsigned char low, unsigned char high) {
        for (unsigned int ch = low; ch <= high && ch < 256; ++ch) bits[ch] = true;
    }
    bool matches(unsigned char ch) const { return bits[ch] != negate; }
};

struct Node {
    NodeKind kind = NodeKind::Empty;
    unsigned char literal = 0;
    CharClass charClass;
    std::vector<std::shared_ptr<Node>> children;
    int minCount = 1;
    int maxCount = 1;
    bool unbounded = false;
    bool greedy = true;
};

class Parser {
public:
    explicit Parser(const std::string& pattern) : pattern_(pattern) {}

    std::shared_ptr<Node> parse(std::string& error) {
        auto node = parseAlternation();
        if (!error_.empty() || !node) {
            error = error_.empty() ? "Invalid regex pattern" : error_;
            return nullptr;
        }
        if (position_ != pattern_.size()) {
            error = "Unexpected regex token";
            return nullptr;
        }
        return node;
    }

private:
    const std::string& pattern_;
    size_t position_ = 0;
    std::string error_;

    char peek() const { return position_ < pattern_.size() ? pattern_[position_] : '\0'; }
    char advance() { return position_ < pattern_.size() ? pattern_[position_++] : '\0'; }
    bool atEnd() const { return position_ >= pattern_.size(); }

    std::shared_ptr<Node> makeNode(NodeKind kind) {
        auto node = std::make_shared<Node>();
        node->kind = kind;
        return node;
    }

    std::shared_ptr<Node> parseAlternation() {
        auto first = parseSequence();
        if (!error_.empty()) return nullptr;
        if (atEnd() || peek() != '|') return first;
        auto node = makeNode(NodeKind::Alt);
        node->children.push_back(first);
        while (!atEnd() && peek() == '|') {
            advance();
            auto next = parseSequence();
            if (!error_.empty()) return nullptr;
            node->children.push_back(next);
        }
        return node;
    }

    std::shared_ptr<Node> parseSequence() {
        auto node = makeNode(NodeKind::Seq);
        while (!atEnd() && peek() != ')' && peek() != '|') {
            auto atom = parseAtom();
            if (!error_.empty()) return nullptr;
            if (!atom) break;
            node->children.push_back(parseQuantifier(atom));
            if (!error_.empty()) return nullptr;
        }
        if (node->children.empty()) return makeNode(NodeKind::Empty);
        if (node->children.size() == 1) return node->children[0];
        return node;
    }

    std::shared_ptr<Node> parseAtom() {
        if (atEnd()) return nullptr;
        char ch = advance();
        if (ch == '(') {
            auto group = parseAlternation();
            if (!error_.empty()) return nullptr;
            if (atEnd() || peek() != ')') {
                error_ = "Unterminated regex group";
                return nullptr;
            }
            advance();
            return group;
        }
        if (ch == '[') return parseClass();
        if (ch == '.') return makeNode(NodeKind::Any);
        if (ch == '^') return makeNode(NodeKind::AnchorStart);
        if (ch == '$') return makeNode(NodeKind::AnchorEnd);
        if (ch == '\\') return parseEscape();
        if (ch == ')' || ch == '|' || ch == '*' || ch == '+' || ch == '?') {
            error_ = "Unexpected regex quantifier or delimiter";
            return nullptr;
        }
        auto node = makeNode(NodeKind::Literal);
        node->literal = static_cast<unsigned char>(ch);
        return node;
    }

    std::shared_ptr<Node> parseEscape() {
        if (atEnd()) {
            error_ = "Trailing regex escape";
            return nullptr;
        }
        char ch = advance();
        if (ch == 'd' || ch == 'D' || ch == 'w' || ch == 'W' || ch == 's' || ch == 'S') {
            auto node = makeNode(NodeKind::Class);
            if (ch == 'D' || ch == 'W' || ch == 'S') node->charClass.negate = true;
            if (ch == 'd' || ch == 'D') node->charClass.addRange('0', '9');
            if (ch == 'w' || ch == 'W') {
                node->charClass.addRange('0', '9');
                node->charClass.addRange('A', 'Z');
                node->charClass.addRange('a', 'z');
                node->charClass.add('_');
            }
            if (ch == 's' || ch == 'S') {
                node->charClass.add(' ');
                node->charClass.add('\t');
                node->charClass.add('\n');
                node->charClass.add('\r');
            }
            return node;
        }
        auto node = makeNode(NodeKind::Literal);
        switch (ch) {
            case 'n': node->literal = '\n'; break;
            case 'r': node->literal = '\r'; break;
            case 't': node->literal = '\t'; break;
            default: node->literal = static_cast<unsigned char>(ch); break;
        }
        return node;
    }

    std::shared_ptr<Node> parseClass() {
        auto node = makeNode(NodeKind::Class);
        if (!atEnd() && peek() == '^') {
            node->charClass.negate = true;
            advance();
        }
        bool first = true;
        while (!atEnd()) {
            if (peek() == ']' && !first) {
                advance();
                return node;
            }
            first = false;
            unsigned char low = 0;
            char ch = advance();
            if (ch == '\\') {
                if (atEnd()) {
                    error_ = "Trailing regex class escape";
                    return nullptr;
                }
                char escaped = advance();
                if (escaped == 'd') {
                    node->charClass.addRange('0', '9');
                    continue;
                }
                if (escaped == 'w') {
                    node->charClass.addRange('0', '9');
                    node->charClass.addRange('A', 'Z');
                    node->charClass.addRange('a', 'z');
                    node->charClass.add('_');
                    continue;
                }
                if (escaped == 's') {
                    node->charClass.add(' ');
                    node->charClass.add('\t');
                    node->charClass.add('\n');
                    node->charClass.add('\r');
                    continue;
                }
                ch = escaped == 'n' ? '\n' : escaped == 'r' ? '\r' : escaped == 't' ? '\t' : escaped;
            }
            low = static_cast<unsigned char>(ch);
            if (!atEnd() && peek() == '-' && position_ + 1 < pattern_.size() &&
                pattern_[position_ + 1] != ']') {
                advance();
                char next = advance();
                unsigned char high = static_cast<unsigned char>(next);
                if (low > high) {
                    error_ = "Regex class range is reversed";
                    return nullptr;
                }
                node->charClass.addRange(low, high);
            } else {
                node->charClass.add(low);
            }
        }
        error_ = "Unterminated regex character class";
        return nullptr;
    }

    std::shared_ptr<Node> parseQuantifier(std::shared_ptr<Node> atom) {
        if (atEnd()) return atom;
        char ch = peek();
        if (ch != '*' && ch != '+' && ch != '?' && ch != '{') return atom;
        int minCount = 1;
        int maxCount = 1;
        bool unbounded = false;
        if (ch == '*') {
            advance();
            minCount = 0;
            unbounded = true;
        } else if (ch == '+') {
            advance();
            minCount = 1;
            unbounded = true;
        } else if (ch == '?') {
            advance();
            minCount = 0;
            maxCount = 1;
        } else {
            advance();
            auto readNumber = [&](int& out) -> bool {
                if (atEnd() || !std::isdigit(static_cast<unsigned char>(peek()))) return false;
                int value = 0;
                while (!atEnd() && std::isdigit(static_cast<unsigned char>(peek()))) {
                    value = value * 10 + (advance() - '0');
                    if (value > 255) return false;
                }
                out = value;
                return true;
            };
            if (!readNumber(minCount)) {
                error_ = "Invalid regex repetition";
                return nullptr;
            }
            if (!atEnd() && peek() == ',') {
                advance();
                if (!atEnd() && peek() == '}') {
                    unbounded = true;
                    advance();
                } else {
                    if (!readNumber(maxCount) || atEnd() || peek() != '}') {
                        error_ = "Invalid regex repetition";
                        return nullptr;
                    }
                    advance();
                }
            } else if (!atEnd() && peek() == '}') {
                advance();
                maxCount = minCount;
            } else {
                error_ = "Unterminated regex repetition";
                return nullptr;
            }
            if (!unbounded && maxCount < minCount) {
                error_ = "Regex repetition maximum is below minimum";
                return nullptr;
            }
        }
        auto node = makeNode(NodeKind::Repeat);
        node->children.push_back(atom);
        node->minCount = minCount;
        node->maxCount = maxCount;
        node->unbounded = unbounded;
        if (!atEnd() && peek() == '?') {
            advance();
            node->greedy = false;
        }
        return node;
    }
};

struct Engine {
    const std::string& text;
    int64_t steps = 0;
    int64_t maxSteps = 500000;
    bool budgetExceeded = false;

    Engine(const std::string& input, int64_t limit) : text(input), maxSteps(limit) {}

    bool tick() {
        if (++steps > maxSteps) {
            budgetExceeded = true;
            return false;
        }
        return true;
    }

    bool match(const std::shared_ptr<Node>& node, size_t pos,
               const std::function<bool(size_t)>& continuation) {
        if (!tick()) return false;
        switch (node->kind) {
            case NodeKind::Empty:
                return continuation(pos);
            case NodeKind::Literal:
                return pos < text.size() &&
                       static_cast<unsigned char>(text[pos]) == node->literal &&
                       continuation(pos + 1);
            case NodeKind::Any:
                return pos < text.size() && text[pos] != '\n' && continuation(pos + 1);
            case NodeKind::Class:
                return pos < text.size() &&
                       node->charClass.matches(static_cast<unsigned char>(text[pos])) &&
                       continuation(pos + 1);
            case NodeKind::AnchorStart:
                return pos == 0 && continuation(pos);
            case NodeKind::AnchorEnd:
                return pos == text.size() && continuation(pos);
            case NodeKind::Seq:
                return matchSequence(node->children, 0, pos, continuation);
            case NodeKind::Alt:
                for (const auto& child : node->children) {
                    if (match(child, pos, continuation)) return true;
                    if (budgetExceeded) return false;
                }
                return false;
            case NodeKind::Repeat:
                return matchRepeat(node, 0, pos, continuation);
        }
        return false;
    }

    bool matchSequence(const std::vector<std::shared_ptr<Node>>& children, size_t index,
                       size_t pos, const std::function<bool(size_t)>& continuation) {
        if (index >= children.size()) return continuation(pos);
        return match(children[index], pos, [&](size_t next) {
            return matchSequence(children, index + 1, next, continuation);
        });
    }

    bool matchRepeat(const std::shared_ptr<Node>& node, int count, size_t pos,
                     const std::function<bool(size_t)>& continuation) {
        const auto& child = node->children[0];
        int maxCount = node->unbounded ? 256 : node->maxCount;
        if (count < node->minCount) {
            return match(child, pos, [&](size_t next) {
                if (next == pos) return matchRepeat(node, count + 1, next, continuation);
                return matchRepeat(node, count + 1, next, continuation);
            });
        }
        if (count >= maxCount) return continuation(pos);
        if (node->greedy) {
            if (match(child, pos, [&](size_t next) {
                    if (next == pos) return false;
                    return matchRepeat(node, count + 1, next, continuation);
                })) {
                return true;
            }
            if (budgetExceeded) return false;
            return continuation(pos);
        }
        if (continuation(pos)) return true;
        if (budgetExceeded) return false;
        return match(child, pos, [&](size_t next) {
            if (next == pos) return false;
            return matchRepeat(node, count + 1, next, continuation);
        });
    }
};

bool parseAndPrepare(const std::string& pattern, std::shared_ptr<Node>& root, std::string& error) {
    if (pattern.size() > kMaxPatternBytes) {
        error = "Regex pattern exceeds 4096 bytes";
        return false;
    }
    Parser parser(pattern);
    root = parser.parse(error);
    return root != nullptr;
}

} // namespace

bool regexValidatePattern(const std::string& pattern, std::string& error) {
    std::shared_ptr<Node> root;
    return parseAndPrepare(pattern, root, error);
}

RegexResult regexSearch(const std::string& pattern, const std::string& text,
                        int64_t maxSteps) {
    RegexResult result;
    if (text.size() > (1u << 20)) {
        result.error = "Regex subject exceeds 1 MiB";
        return result;
    }
    std::shared_ptr<Node> root;
    if (!parseAndPrepare(pattern, root, result.error)) return result;
    Engine engine(text, maxSteps > 0 ? maxSteps : 500000);
    for (size_t start = 0; start <= text.size(); ++start) {
        size_t end = start;
        bool matched = engine.match(root, start, [&](size_t position) {
            end = position;
            return true;
        });
        if (engine.budgetExceeded) {
            result.error = "Regex step budget exceeded";
            return result;
        }
        if (matched) {
            result.ok = true;
            result.matched = true;
            result.start = start;
            result.end = end;
            return result;
        }
    }
    result.ok = true;
    result.matched = false;
    return result;
}

RegexResult regexFullMatch(const std::string& pattern, const std::string& text,
                           int64_t maxSteps) {
    RegexResult result;
    if (text.size() > (1u << 20)) {
        result.error = "Regex subject exceeds 1 MiB";
        return result;
    }
    std::shared_ptr<Node> root;
    if (!parseAndPrepare(pattern, root, result.error)) return result;
    Engine engine(text, maxSteps > 0 ? maxSteps : 500000);
    size_t end = 0;
    bool matched = engine.match(root, 0, [&](size_t position) {
        end = position;
        return position == text.size();
    });
    if (engine.budgetExceeded) {
        result.error = "Regex step budget exceeded";
        return result;
    }
    result.ok = true;
    result.matched = matched;
    if (matched) {
        result.start = 0;
        result.end = end;
    }
    return result;
}

bool regexReplaceAll(const std::string& pattern, const std::string& text,
                     const std::string& replacement, std::string& output,
                     std::string& error, int64_t maxSteps) {
    if (text.size() > (1u << 20)) {
        error = "Regex subject exceeds 1 MiB";
        return false;
    }
    std::shared_ptr<Node> root;
    if (!parseAndPrepare(pattern, root, error)) return false;
    Engine engine(text, maxSteps > 0 ? maxSteps : 500000);
    output.clear();
    size_t cursor = 0;
    size_t replacements = 0;
    while (cursor <= text.size()) {
        size_t matchStart = text.size() + 1;
        size_t matchEnd = 0;
        for (size_t start = cursor; start <= text.size(); ++start) {
            size_t end = start;
            bool matched = engine.match(root, start, [&](size_t position) {
                end = position;
                return true;
            });
            if (engine.budgetExceeded) {
                error = "Regex step budget exceeded";
                return false;
            }
            if (matched) {
                matchStart = start;
                matchEnd = end;
                break;
            }
        }
        if (matchStart > text.size()) break;
        output.append(text, cursor, matchStart - cursor);
        for (size_t i = 0; i < replacement.size(); ++i) {
            if (replacement[i] == '$' && i + 1 < replacement.size() &&
                std::isdigit(static_cast<unsigned char>(replacement[i + 1]))) {
                output.append(text, matchStart, matchEnd - matchStart);
                ++i;
            } else if (replacement[i] == '$' && i + 1 < replacement.size() && replacement[i + 1] == '$') {
                output.push_back('$');
                ++i;
            } else {
                output.push_back(replacement[i]);
            }
        }
        ++replacements;
        if (matchEnd == matchStart) {
            if (matchStart < text.size()) output.push_back(text[matchStart]);
            cursor = matchStart + 1;
        } else {
            cursor = matchEnd;
        }
        if (replacements > 100000) {
            error = "Regex replacement count exceeded";
            return false;
        }
    }
    if (cursor <= text.size()) output.append(text, cursor, text.size() - cursor);
    return true;
}

bool regexFindAll(const std::string& pattern, const std::string& text,
                  std::vector<std::string>& matches, std::string& error,
                  int64_t maxSteps) {
    matches.clear();
    if (text.size() > (1u << 20)) {
        error = "Regex subject exceeds 1 MiB";
        return false;
    }
    std::shared_ptr<Node> root;
    if (!parseAndPrepare(pattern, root, error)) return false;
    Engine engine(text, maxSteps > 0 ? maxSteps : 500000);
    size_t cursor = 0;
    while (cursor <= text.size()) {
        size_t matchStart = text.size() + 1;
        size_t matchEnd = 0;
        for (size_t start = cursor; start <= text.size(); ++start) {
            size_t end = start;
            bool matched = engine.match(root, start, [&](size_t position) {
                end = position;
                return true;
            });
            if (engine.budgetExceeded) {
                error = "Regex step budget exceeded";
                return false;
            }
            if (matched) {
                matchStart = start;
                matchEnd = end;
                break;
            }
        }
        if (matchStart > text.size()) break;
        matches.push_back(text.substr(matchStart, matchEnd - matchStart));
        if (matchEnd == matchStart) {
            cursor = matchStart + 1;
        } else {
            cursor = matchEnd;
        }
        if (matches.size() > 100000) {
            error = "Regex match count exceeded";
            return false;
        }
    }
    return true;
}

bool regexSplit(const std::string& pattern, const std::string& text,
                std::vector<std::string>& parts, std::string& error,
                int64_t maxSteps) {
    parts.clear();
    if (text.size() > (1u << 20)) {
        error = "Regex subject exceeds 1 MiB";
        return false;
    }
    std::shared_ptr<Node> root;
    if (!parseAndPrepare(pattern, root, error)) return false;
    Engine engine(text, maxSteps > 0 ? maxSteps : 500000);
    size_t cursor = 0;
    while (cursor <= text.size()) {
        size_t matchStart = text.size() + 1;
        size_t matchEnd = 0;
        for (size_t start = cursor; start <= text.size(); ++start) {
            size_t end = start;
            bool matched = engine.match(root, start, [&](size_t position) {
                end = position;
                return true;
            });
            if (engine.budgetExceeded) {
                error = "Regex step budget exceeded";
                return false;
            }
            if (matched) {
                matchStart = start;
                matchEnd = end;
                break;
            }
        }
        if (matchStart > text.size()) break;
        if (matchEnd == matchStart) {
            if (matchStart == cursor) {
                if (matchStart >= text.size()) break;
                cursor = matchStart + 1;
                continue;
            }
            parts.push_back(text.substr(cursor, matchStart - cursor));
            cursor = matchStart + 1;
        } else {
            parts.push_back(text.substr(cursor, matchStart - cursor));
            cursor = matchEnd;
        }
        if (parts.size() > 100000) {
            error = "Regex split count exceeded";
            return false;
        }
    }
    parts.push_back(cursor <= text.size() ? text.substr(cursor) : std::string{});
    return true;
}

} // namespace stdlib
} // namespace nevaarize
