/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Parser.cpp - Nevaarize Recursive Descent Parser Implementation
 *
 * Full parser implementation with expression precedence handling.
 */

#include "parser.hpp"
#include "lexer.hpp"
#include "numeric_text.hpp"
#include "diagnostic_text.hpp"
#include <functional>
#include <unordered_set>

namespace nevaarize {

namespace {
struct ParseDepthGuard {
    size_t& depth;
    explicit ParseDepthGuard(size_t& d) : depth(d) { ++depth; }
    ~ParseDepthGuard() { --depth; }
};

std::string unescapeStringSlice(std::string_view str) {
    std::string unescaped;
    unescaped.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '\\' && i + 1 < str.size()) {
            char next = str[++i];
            switch (next) {
                case 'n': unescaped += '\n'; break;
                case 't': unescaped += '\t'; break;
                case 'r': unescaped += '\r'; break;
                case '\\': unescaped += '\\'; break;
                case '"': unescaped += '"'; break;
                case '\'': unescaped += '\''; break;
                case '0': unescaped += '\0'; break;
                case 'x': {
                    auto hexVal = [](char ch) -> int {
                        if (ch >= '0' && ch <= '9') return ch - '0';
                        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
                        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
                        return -1;
                    };
                    if (i + 2 < str.size()) {
                        int hi = hexVal(str[i + 1]);
                        int lo = hexVal(str[i + 2]);
                        if (hi >= 0 && lo >= 0) {
                            unescaped += static_cast<char>((hi << 4) | lo);
                            i += 2;
                            break;
                        }
                    }
                    unescaped += "\\x";
                    break;
                }
                default: unescaped += '\\'; unescaped += next; break;
            }
        } else {
            unescaped += str[i];
        }
    }
    return unescaped;
}

std::string decodeStringLiteral(std::string_view rawTok) {
    bool isRaw = false;
    if (rawTok.size() >= 2 && rawTok[0] == 'r' && (rawTok[1] == '"' || rawTok[1] == '\'')) {
        isRaw = true;
        rawTok = rawTok.substr(1);
    }
    std::string_view inner = rawTok;
    if (rawTok.size() >= 6 &&
        ((rawTok.substr(0, 3) == "\"\"\"" && rawTok.substr(rawTok.size() - 3) == "\"\"\"") ||
         (rawTok.substr(0, 3) == "'''" && rawTok.substr(rawTok.size() - 3) == "'''"))) {
        inner = rawTok.substr(3, rawTok.size() - 6);
    } else if (rawTok.size() >= 2) {
        inner = rawTok.substr(1, rawTok.size() - 2);
    }
    if (isRaw) return std::string(inner);
    return unescapeStringSlice(inner);
}

std::string_view stripFStringDelims(std::string_view rawTok) {
    if (rawTok.size() >= 2 && rawTok[0] == 'f') {
        rawTok = rawTok.substr(1);
    }
    if (rawTok.size() >= 6 &&
        ((rawTok.substr(0, 3) == "\"\"\"" && rawTok.substr(rawTok.size() - 3) == "\"\"\"") ||
         (rawTok.substr(0, 3) == "'''" && rawTok.substr(rawTok.size() - 3) == "'''"))) {
        return rawTok.substr(3, rawTok.size() - 6);
    }
    if (rawTok.size() >= 2) {
        return rawTok.substr(1, rawTok.size() - 2);
    }
    return rawTok;
}
} // namespace

Parser::Parser(const std::vector<Token>& toks, std::string_view src)
    : tokens(toks)
    , source(src)
    , current(0)
    , maxParseDepth(nevaarize::parseDepthLimit()) {}

const Token& Parser::peek() const {
    return tokens[current];
}

const Token& Parser::previous() const {
    return tokens[current - 1];
}

const Token& Parser::advance() {
    if (!isAtEnd()) current++;
    return previous();
}

bool Parser::isAtEnd() const {
    return peek().type == TokenType::ENDOFFILE;
}

bool Parser::check(TokenType type) const {
    if (isAtEnd()) return false;
    return peek().type == type;
}

bool Parser::checkNext(TokenType type) const {
    if (current + 1 >= tokens.size()) return false;
    return tokens[current + 1].type == type;
}

bool Parser::match(TokenType type) {
    if (check(type)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::matchAny(std::initializer_list<TokenType> types) {
    for (auto type : types) {
        if (check(type)) {
            advance();
            return true;
        }
    }
    return false;
}

Token Parser::consume(TokenType type, const std::string& message) {
    if (check(type)) return advance();

    std::string text = message + " (got '" +
                       nevaarize::diagnostic_text::sanitize(peek().lexeme) + "')";
    error(peek(), text);

    return Token(TokenType::ERROR, "", peek().line, peek().column);
}

std::string Parser::formatError(const Token& tok, const std::string& message) const {
    std::string out = "\033[1;31merror\033[0m [Line " + nevaarize::formatDecimal(tok.line) +
                      ", Col " + nevaarize::formatDecimal(tok.column) + "]: " + message + "\n";

    if (source.empty() || tok.type == TokenType::ENDOFFILE) {
        return out;
    }

    // Verify tok.lexeme points into source before subtracting pointers (prevents UB on synthetic tokens)
    const char* lexPtr = tok.lexeme.data();
    const char* srcBegin = source.data();
    const char* srcEnd = srcBegin + source.size();
    if (!lexPtr || std::less<const char*>()(lexPtr, srcBegin) || !std::less<const char*>()(lexPtr, srcEnd)) {
        return out;
    }
    size_t offset = static_cast<size_t>(lexPtr - srcBegin);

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

    size_t colOffset = (tok.column > 1) ? static_cast<size_t>(tok.column - 1) : 0;
    out.append(nevaarize::diagnostic_text::pointerPrefix(errorLineView, colOffset));

    // Use token length for pointer if possible, otherwise just one ^
    size_t pointerLen = tok.lexeme.length();
    if (pointerLen == 0) pointerLen = 1;
    out += "\033[1;31m";
    for (size_t i = 0; i < pointerLen; i++) {
        out.push_back('^');
    }
    out += "\033[0m\n";
    
    return out;
}

void Parser::error(const Token& tok, const std::string& message) {
    errorMessages.push_back(formatError(tok, message));
}

void Parser::synchronize() {
    advance();
    while (!isAtEnd()) {
        if (previous().type == TokenType::NEWLINE || previous().type == TokenType::SEMICOLON) return;
        switch (peek().type) {
            case TokenType::FUNC:
            case TokenType::ASYNC:
            case TokenType::STRUCT:
            case TokenType::IF:
            case TokenType::FOR:
            case TokenType::WHILE:
            case TokenType::RETURN:
            case TokenType::IMPORT:
                return;
            default:
                break;
        }
        advance();
    }
}

void Parser::skipNewlines() {
    while (match(TokenType::NEWLINE) || match(TokenType::SEMICOLON)) {}
}

void Parser::skipStatementRemainder() {
    while (!isAtEnd() && !check(TokenType::NEWLINE) && !check(TokenType::SEMICOLON) &&
           !check(TokenType::RBRACE)) {
        advance();
    }
}

bool Parser::requireStatementEnd(const std::string& context) {
    if (!check(TokenType::NEWLINE) && !check(TokenType::SEMICOLON) &&
        !check(TokenType::RBRACE) && !isAtEnd()) {
        error(peek(), "Unexpected token after " + context);
        skipStatementRemainder();
        return false;
    }
    return true;
}

NodeIndex Parser::parse() {
    ast.reserve(tokens.size() / 2 + 16);
    NodeIndex root = program();
    ast.setRoot(root);

    // Zero-overhead default parameter expansion across all execution modes (JIT/eval/AOT)
    std::unordered_map<std::string, std::vector<NodeIndex>> fnDefaults;
    const ASTNode& rootNode = ast.get(root);
    for (NodeIndex declIdx : rootNode.children) {
        const ASTNode& d = ast.get(declIdx);
        if ((d.type == NodeType::FUNC_DECL || d.type == NodeType::ASYNC_FUNC_DECL) && !d.defaultArgs.empty()) {
            fnDefaults[d.name] = d.defaultArgs;
        }
    }
    if (!fnDefaults.empty()) {
        std::function<NodeIndex(NodeIndex)> cloneTree = [&](NodeIndex idx) -> NodeIndex {
            if (idx == INVALID_NODE) return INVALID_NODE;
            ASTNode c = ast.get(idx);
            c.left = cloneTree(c.left);
            c.right = cloneTree(c.right);
            c.extra = cloneTree(c.extra);
            for (NodeIndex& ch : c.children) ch = cloneTree(ch);
            for (NodeIndex& df : c.defaultArgs) df = cloneTree(df);
            return ast.addNode(std::move(c));
        };
        const size_t origCount = ast.size();
        for (size_t i = 0; i < origCount; ++i) {
            if (ast.get(static_cast<NodeIndex>(i)).type != NodeType::CALL) continue;
            NodeIndex leftIdx = ast.get(static_cast<NodeIndex>(i)).left;
            if (leftIdx == INVALID_NODE) continue;
            if (ast.get(leftIdx).type != NodeType::IDENTIFIER) continue;
            auto it = fnDefaults.find(ast.get(leftIdx).name);
            if (it == fnDefaults.end()) continue;
            const auto& defs = it->second;
            while (true) {
                size_t curSize = ast.get(static_cast<NodeIndex>(i)).children.size();
                if (curSize >= defs.size()) break;
                NodeIndex defIdx = defs[curSize];
                if (defIdx == INVALID_NODE) break;
                NodeIndex cloned = cloneTree(defIdx);
                ast.get(static_cast<NodeIndex>(i)).children.push_back(cloned);
            }
        }
    }

    return root;
}

NodeIndex Parser::program() {
    ASTNode node(NodeType::PROGRAM, 1, 1);

    skipNewlines();
    while (!isAtEnd()) {
        size_t beforePos = current;
        NodeIndex decl = declaration();
        if (decl != INVALID_NODE) {
            node.children.push_back(decl);
        }
        
        if (current == beforePos && !isAtEnd()) {
            advance();
        }
        
        skipNewlines();
    }

    if (!liftedLambdas.empty()) {
        std::vector<NodeIndex> combined;
        combined.reserve(liftedLambdas.size() + node.children.size());
        combined.insert(combined.end(), liftedLambdas.begin(), liftedLambdas.end());
        combined.insert(combined.end(), node.children.begin(), node.children.end());
        node.children = std::move(combined);
        liftedLambdas.clear();
    }

    return ast.addNode(std::move(node));
}

NodeIndex Parser::declaration() {
    ParseDepthGuard guard(parseDepth);
    if (maxParseDepth != 0 && parseDepth > maxParseDepth) {
        error(peek(), "Maximum nesting depth exceeded");
        if (!isAtEnd()) advance();
        return INVALID_NODE;
    }

    if (match(TokenType::ASYNC)) {
        return funcDeclaration(true);
    }
    if (match(TokenType::FUNC)) {
        return funcDeclaration(false);
    }
    if (match(TokenType::STRUCT)) {
        return structDeclaration();
    }
    if (check(TokenType::IDENTIFIER) && peek().lexeme == "enum" && checkNext(TokenType::IDENTIFIER)) {
        advance(); // consume contextual 'enum'
        return enumDeclaration();
    }
    if (match(TokenType::IMPORT)) {
        return importStatement();
    }
    return statement();
}

NodeIndex Parser::funcDeclaration(bool isAsync) {
    if (isAsync) {
        consume(TokenType::FUNC, "Expected 'function' after 'async'");
    }

    Token nameToken = consume(TokenType::IDENTIFIER, "Expected function name");
    consume(TokenType::LPAREN, "Expected '(' after function name");

    ASTNode node(isAsync ? NodeType::ASYNC_FUNC_DECL : NodeType::FUNC_DECL,
                 nameToken.line, nameToken.column);
    node.name = std::string(nameToken.lexeme);

    if (!check(TokenType::RPAREN)) {
        std::unordered_set<std::string> seenParams;
        bool anyParamTyped = false;
        bool anyDefault = false;
        bool sawDefault = false;
        std::vector<TypeExpr> parsedParamTypes;
        std::vector<NodeIndex> parsedDefaults;
        do {
            Token param = consume(TokenType::IDENTIFIER, "Expected parameter name");
            if (param.type == TokenType::IDENTIFIER) {
                std::string paramName(param.lexeme);
                if (!seenParams.insert(paramName).second) {
                    error(param, "Duplicate parameter name '" + paramName + "'");
                }
                TypeExpr paramType;
                if (match(TokenType::COLON)) {
                    paramType = parseType(true);
                    anyParamTyped = true;
                }
                NodeIndex defNode = INVALID_NODE;
                if (match(TokenType::EQUAL)) {
                    defNode = expression();
                    anyDefault = true;
                    sawDefault = true;
                } else if (sawDefault) {
                    error(param, "Non-default parameter cannot follow a default parameter");
                }
                node.paramNames.push_back(std::move(paramName));
                parsedParamTypes.push_back(std::move(paramType));
                parsedDefaults.push_back(defNode);
            }
        } while (match(TokenType::COMMA));
        if (anyParamTyped) {
            node.paramTypes = std::move(parsedParamTypes);
            node.hasTypeAnnotations = true;
        }
        if (anyDefault) {
            node.defaultArgs = std::move(parsedDefaults);
        }
    }
    consume(TokenType::RPAREN, "Expected ')' after parameters");

    if (match(TokenType::COLON)) {
        node.declaredType = parseType(true);
        node.hasTypeAnnotations = true;
    }

    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' before function body");
    int savedLoopDepth = loopDepth;
    int savedFunctionDepth = functionDepth;
    loopDepth = 0;
    functionDepth++;
    node.left = block();
    functionDepth = savedFunctionDepth;
    loopDepth = savedLoopDepth;

    return ast.addNode(std::move(node));
}

NodeIndex Parser::structDeclaration() {
    Token nameToken = consume(TokenType::IDENTIFIER, "Expected struct name");

    ASTNode node(NodeType::STRUCT_DECL, nameToken.line, nameToken.column);
    node.name = std::string(nameToken.lexeme);

    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' before struct fields");
    skipNewlines();

    std::unordered_set<std::string> seenFields;
    bool anyFieldTyped = false;
    std::vector<TypeExpr> parsedFieldTypes;
    while (!check(TokenType::RBRACE) && !isAtEnd()) {
        Token field = consume(TokenType::IDENTIFIER, "Expected field name");
        if (field.type == TokenType::IDENTIFIER) {
            std::string fieldName(field.lexeme);
            if (!seenFields.insert(fieldName).second) {
                error(field, "Duplicate struct field '" + fieldName + "'");
            }
            TypeExpr fieldType;
            if (match(TokenType::COLON)) {
                fieldType = parseType(true);
                anyFieldTyped = true;
            }
            node.paramNames.push_back(std::move(fieldName));
            parsedFieldTypes.push_back(std::move(fieldType));
        }

        if (match(TokenType::COMMA)) {
            skipNewlines();
        } else if (check(TokenType::RBRACE) || isAtEnd()) {
            break;
        } else if (match(TokenType::NEWLINE) || match(TokenType::SEMICOLON)) {
            skipNewlines();
        } else {
            error(peek(), "Expected ',' or newline after struct field");
            skipStatementRemainder();
        }
        skipNewlines();
    }
    if (anyFieldTyped) {
        node.paramTypes = std::move(parsedFieldTypes);
        node.hasTypeAnnotations = true;
    }

    consume(TokenType::RBRACE, "Expected '}' after struct fields");

    return ast.addNode(std::move(node));
}

NodeIndex Parser::enumDeclaration() {
    Token nameToken = consume(TokenType::IDENTIFIER, "Expected enum name");

    ASTNode node(NodeType::ENUM_DECL, nameToken.line, nameToken.column);
    node.name = std::string(nameToken.lexeme);
    node.hasTypeAnnotations = true;

    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' before enum variants");
    skipNewlines();

    std::unordered_set<std::string> seenVariants;
    while (!check(TokenType::RBRACE) && !isAtEnd()) {
        Token variant = consume(TokenType::IDENTIFIER, "Expected enum variant name");
        if (variant.type != TokenType::IDENTIFIER) break;
        std::string variantName(variant.lexeme);
        if (!seenVariants.insert(variantName).second) {
            error(variant, "Duplicate enum variant '" + variantName + "'");
        }
        ASTNode vnode(NodeType::STRUCT_DECL, variant.line, variant.column);
        vnode.name = variantName;
        vnode.hasTypeAnnotations = true;

        if (match(TokenType::LPAREN)) {
            if (!check(TokenType::RPAREN)) {
                do {
                    skipNewlines();
                    Token fname = consume(TokenType::IDENTIFIER, "Expected variant field name");
                    consume(TokenType::COLON, "Expected ':' after variant field name");
                    TypeExpr ftype = parseType(true);
                    vnode.paramNames.push_back(std::string(fname.lexeme));
                    vnode.paramTypes.push_back(std::move(ftype));
                    skipNewlines();
                } while (match(TokenType::COMMA));
            }
            consume(TokenType::RPAREN, "Expected ')' after enum variant fields");
        }

        node.paramNames.push_back(std::move(variantName));
        node.children.push_back(ast.addNode(std::move(vnode)));

        if (match(TokenType::COMMA)) {
            skipNewlines();
        } else if (check(TokenType::RBRACE) || isAtEnd()) {
            break;
        } else if (match(TokenType::NEWLINE) || match(TokenType::SEMICOLON)) {
            skipNewlines();
        } else {
            error(peek(), "Expected ',' or newline after enum variant");
            skipStatementRemainder();
        }
        skipNewlines();
    }

    consume(TokenType::RBRACE, "Expected '}' after enum variants");
    return ast.addNode(std::move(node));
}

NodeIndex Parser::importStatement() {
    Token first = peek();

    if (match(TokenType::STDLIB)) {
        Token libName;
        if (check(TokenType::IDENTIFIER) || check(TokenType::ASYNC)) {
            libName = advance();
        } else {
            libName = consume(TokenType::IDENTIFIER, "Expected library name after 'stdlib'");
        }
        consume(TokenType::AS, "Expected 'as' in import statement");
        Token alias = consume(TokenType::IDENTIFIER, "Expected alias name");

        ASTNode node(NodeType::IMPORT_STDLIB, first.line, first.column);
        node.name = std::string(libName.lexeme);
        node.paramNames.push_back(std::string(alias.lexeme));
        if (!requireStatementEnd("import statement")) {
            return INVALID_NODE;
        }

        return ast.addNode(std::move(node));
    } else if (match(TokenType::STRING)) {
        Token pathToken = previous();
        consume(TokenType::AS, "Expected 'as' in import statement");
        Token alias = consume(TokenType::IDENTIFIER, "Expected alias name");

        ASTNode node(NodeType::IMPORT_FILE, first.line, first.column);
        node.name = decodeStringLiteral(pathToken.lexeme);
        node.paramNames.push_back(std::string(alias.lexeme));
        if (!requireStatementEnd("import statement")) {
            return INVALID_NODE;
        }

        return ast.addNode(std::move(node));
    }

    error(first, "Expected 'stdlib' or file path after 'import'");
    return INVALID_NODE;
}

NodeIndex Parser::statement() {
    if (match(TokenType::IF)) return ifStatement();
    if (match(TokenType::FOR)) return forStatement();
    if (match(TokenType::WHILE)) return whileStatement();
    if (match(TokenType::BREAK)) return breakStatement();
    if (match(TokenType::CONTINUE)) return continueStatement();
    if (match(TokenType::RETURN)) return returnStatement();
    if (match(TokenType::TRY)) return tryStatement();
    if (match(TokenType::THROW)) return throwStatement();
    if (check(TokenType::LBRACE)) {
        size_t p = current + 1;
        bool isDestruct = (p < tokens.size() && tokens[p].type == TokenType::IDENTIFIER);
        while (isDestruct) {
            ++p;
            if (p < tokens.size() && tokens[p].type == TokenType::COMMA) {
                ++p;
                isDestruct = (p < tokens.size() && tokens[p].type == TokenType::IDENTIFIER);
            } else {
                break;
            }
        }
        if (isDestruct && p + 1 < tokens.size() &&
            tokens[p].type == TokenType::RBRACE && tokens[p + 1].type == TokenType::EQUAL) {
            return assignmentOrExprStmt();
        }
    }
    if (match(TokenType::LBRACE)) return block();

    return assignmentOrExprStmt();
}

NodeIndex Parser::ifStatement() {
    Token ifToken = previous();
    consume(TokenType::LPAREN, "Expected '(' after 'if'");
    NodeIndex condition = expression();
    consume(TokenType::RPAREN, "Expected ')' after condition");

    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' after if condition");
    NodeIndex thenBranch = block();

    ASTNode node(NodeType::IF_STMT, ifToken.line, ifToken.column);
    node.left = condition;
    node.right = thenBranch;

    skipNewlines();

    if (match(TokenType::ELIF)) {
        Token elifToken = previous();
        consume(TokenType::LPAREN, "Expected '(' after 'elif'");
        NodeIndex elifCond = expression();
        consume(TokenType::RPAREN, "Expected ')' after condition");

        skipNewlines();
        consume(TokenType::LBRACE, "Expected '{' after elif condition");
        NodeIndex elifBody = block();

        ASTNode elifNode(NodeType::IF_STMT, elifToken.line, elifToken.column);
        elifNode.left = elifCond;
        elifNode.right = elifBody;

        skipNewlines();
        if (match(TokenType::ELIF)) {
            ASTNode wrapBlock(NodeType::BLOCK, previous().line, previous().column);
            NodeIndex nestedIf = ifStatement();
            wrapBlock.children.push_back(nestedIf);
            elifNode.extra = ast.addNode(std::move(wrapBlock));
        } else if (match(TokenType::ELSE)) {
            skipNewlines();
            consume(TokenType::LBRACE, "Expected '{' after 'else'");
            elifNode.extra = block();
        }

        NodeIndex elifIdx = ast.addNode(std::move(elifNode));

        ASTNode elseBlock(NodeType::BLOCK, elifToken.line, elifToken.column);
        elseBlock.children.push_back(elifIdx);
        node.extra = ast.addNode(std::move(elseBlock));
    } else if (match(TokenType::ELSE)) {
        skipNewlines();
        consume(TokenType::LBRACE, "Expected '{' after 'else'");
        node.extra = block();
    }

    return ast.addNode(std::move(node));
}

NodeIndex Parser::forStatement() {
    Token forToken = previous();
    consume(TokenType::LPAREN, "Expected '(' after 'for'");

    Token iterVar = consume(TokenType::IDENTIFIER, "Expected iterator variable");
    consume(TokenType::IN, "Expected 'in' after iterator variable");
    NodeIndex iterable = expression();

    consume(TokenType::RPAREN, "Expected ')' after for clause");

    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' after for clause");
    loopDepth++;
    NodeIndex body = block();
    loopDepth--;

    ASTNode node(NodeType::FOR_STMT, forToken.line, forToken.column);
    node.name = std::string(iterVar.lexeme);
    node.left = iterable;
    node.right = body;

    return ast.addNode(std::move(node));
}

NodeIndex Parser::whileStatement() {
    Token whileToken = previous();
    consume(TokenType::LPAREN, "Expected '(' after 'while'");
    NodeIndex condition = expression();
    consume(TokenType::RPAREN, "Expected ')' after condition");

    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' after while condition");
    loopDepth++;
    NodeIndex body = block();
    loopDepth--;

    ASTNode node(NodeType::WHILE_STMT, whileToken.line, whileToken.column);
    node.left = condition;
    node.right = body;

    return ast.addNode(std::move(node));
}

NodeIndex Parser::breakStatement() {
    Token tok = previous();
    if (loopDepth <= 0) {
        error(tok, "'break' used outside of a loop");
        return INVALID_NODE;
    }
    if (!check(TokenType::NEWLINE) && !check(TokenType::SEMICOLON) &&
        !check(TokenType::RBRACE) && !isAtEnd()) {
        error(peek(), "Unexpected token after 'break'");
        synchronize();
        return INVALID_NODE;
    }
    return ast.addNode(ASTNode(NodeType::BREAK_STMT, tok.line, tok.column));
}

NodeIndex Parser::continueStatement() {
    Token tok = previous();
    if (loopDepth <= 0) {
        error(tok, "'continue' used outside of a loop");
        return INVALID_NODE;
    }
    if (!check(TokenType::NEWLINE) && !check(TokenType::SEMICOLON) &&
        !check(TokenType::RBRACE) && !isAtEnd()) {
        error(peek(), "Unexpected token after 'continue'");
        synchronize();
        return INVALID_NODE;
    }
    return ast.addNode(ASTNode(NodeType::CONTINUE_STMT, tok.line, tok.column));
}

NodeIndex Parser::tryStatement() {
    Token tryToken = previous();
    
    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' after 'try'");
    NodeIndex tryBlock = block();
    
    skipNewlines();
    consume(TokenType::CATCH, "Expected 'catch' after 'try' block");
    
    std::string errVarName = "";
    if (match(TokenType::LPAREN)) {
        Token errToken = consume(TokenType::IDENTIFIER, "Expected error variable name after '('");
        errVarName = std::string(errToken.lexeme);
        consume(TokenType::RPAREN, "Expected ')' after catch variable");
    }
    
    skipNewlines();
    consume(TokenType::LBRACE, "Expected '{' before 'catch' block");
    NodeIndex catchBlock = block();
    
    ASTNode node(NodeType::TRY_STMT, tryToken.line, tryToken.column);
    node.left = tryBlock;
    node.right = catchBlock;
    if (!errVarName.empty()) {
        node.name = errVarName;
    }
    
    // Optional finally block
    skipNewlines();
    if (match(TokenType::FINALLY)) {
        skipNewlines();
        consume(TokenType::LBRACE, "Expected '{' after 'finally'");
        NodeIndex finallyBlock = block();
        node.children.push_back(finallyBlock);
    }
    
    return ast.addNode(std::move(node));
}

NodeIndex Parser::throwStatement() {
    Token throwToken = previous();
    
    ASTNode node(NodeType::THROW_STMT, throwToken.line, throwToken.column);
    node.left = expression();
    if (!requireStatementEnd("throw statement")) {
        return INVALID_NODE;
    }
    
    return ast.addNode(std::move(node));
}

NodeIndex Parser::returnStatement() {
    Token retToken = previous();

    ASTNode node(NodeType::RETURN_STMT, retToken.line, retToken.column);

    if (functionDepth <= 0) {
        error(retToken, "'return' used outside of a function");
    }

    if (!check(TokenType::NEWLINE) && !check(TokenType::SEMICOLON) &&
        !check(TokenType::RBRACE) && !isAtEnd()) {
        node.left = expression();
    }
    if (!requireStatementEnd("return statement")) {
        return INVALID_NODE;
    }

    return ast.addNode(std::move(node));
}

NodeIndex Parser::block() {
    ParseDepthGuard guard(parseDepth);
    if (maxParseDepth != 0 && parseDepth > maxParseDepth) {
        error(peek(), "Maximum nesting depth exceeded");
        if (!isAtEnd()) advance();
        return INVALID_NODE;
    }

    Token startToken = previous();
    ASTNode node(NodeType::BLOCK, startToken.line, startToken.column);

    skipNewlines();
    while (!check(TokenType::RBRACE) && !isAtEnd()) {
        size_t beforePos = current;
        NodeIndex stmt = declaration();
        if (stmt != INVALID_NODE) {
            node.children.push_back(stmt);
        }
        if (current == beforePos && !isAtEnd()) {
            advance();
        }
        skipNewlines();
    }

    consume(TokenType::RBRACE, "Expected '}' after block");

    return ast.addNode(std::move(node));
}

NodeIndex Parser::expressionStatement() {
    NodeIndex expr = expression();

    if (expr == INVALID_NODE) {
        return INVALID_NODE;
    }

    ASTNode node(NodeType::EXPR_STMT, ast.get(expr).line, ast.get(expr).column);
    node.left = expr;

    return ast.addNode(std::move(node));
}

NodeIndex Parser::assignmentOrExprStmt() {
    auto requireStmtEnd = [this]() -> bool {
        return requireStatementEnd("statement");
    };

    if (check(TokenType::IDENTIFIER) && checkNext(TokenType::COMMA)) {
        Token firstTok = advance();
        ASTNode node(NodeType::TUPLE_ASSIGN, firstTok.line, firstTok.column);
        node.paramNames.push_back(std::string(firstTok.lexeme));
        while (match(TokenType::COMMA)) {
            Token nextTok = consume(TokenType::IDENTIFIER, "Expected variable name in tuple destructuring");
            node.paramNames.push_back(std::string(nextTok.lexeme));
        }
        consume(TokenType::EQUAL, "Expected '=' after tuple destructuring targets");
        NodeIndex value = expression();
        if (value == INVALID_NODE) {
            return INVALID_NODE;
        }
        if (!requireStmtEnd()) {
            return INVALID_NODE;
        }
        node.left = value;
        node.hasTypeAnnotations = true;
        return ast.addNode(std::move(node));
    }

    if (check(TokenType::LBRACKET)) {
        size_t savedPos = current;
        Token lbr = advance();
        std::vector<std::string> names;
        bool okDestruct = !check(TokenType::RBRACKET);
        while (okDestruct) {
            if (!check(TokenType::IDENTIFIER)) { okDestruct = false; break; }
            names.push_back(std::string(advance().lexeme));
            if (!match(TokenType::COMMA)) break;
        }
        if (okDestruct && match(TokenType::RBRACKET) && match(TokenType::EQUAL)) {
            NodeIndex rhs = expression();
            if (rhs == INVALID_NODE || !requireStmtEnd()) return INVALID_NODE;
            std::string tmpName = "\x01" "d" + std::to_string(tempCounter++);
            ASTNode blk(NodeType::BLOCK, lbr.line, lbr.column);
            ASTNode tmpAssign(NodeType::VAR_ASSIGN, lbr.line, lbr.column);
            tmpAssign.name = tmpName;
            tmpAssign.left = rhs;
            blk.children.push_back(ast.addNode(std::move(tmpAssign)));
            for (size_t i = 0; i < names.size(); ++i) {
                ASTNode ref(NodeType::IDENTIFIER, lbr.line, lbr.column);
                ref.name = tmpName;
                ASTNode idx(NodeType::LITERAL_INT, lbr.line, lbr.column);
                idx.literal = LiteralValue(static_cast<int64_t>(i));
                ASTNode acc(NodeType::INDEX_ACCESS, lbr.line, lbr.column);
                acc.left = ast.addNode(std::move(ref));
                acc.right = ast.addNode(std::move(idx));
                ASTNode va(NodeType::VAR_ASSIGN, lbr.line, lbr.column);
                va.name = std::move(names[i]);
                va.left = ast.addNode(std::move(acc));
                blk.children.push_back(ast.addNode(std::move(va)));
            }
            return ast.addNode(std::move(blk));
        }
        current = savedPos;
    }

    if (check(TokenType::LBRACE)) {
        size_t savedPos = current;
        Token lbc = advance();
        std::vector<std::string> names;
        bool okDestruct = !check(TokenType::RBRACE);
        while (okDestruct) {
            if (!check(TokenType::IDENTIFIER)) { okDestruct = false; break; }
            names.push_back(std::string(advance().lexeme));
            if (!match(TokenType::COMMA)) break;
        }
        if (okDestruct && match(TokenType::RBRACE) && match(TokenType::EQUAL)) {
            NodeIndex rhs = expression();
            if (rhs == INVALID_NODE || !requireStmtEnd()) return INVALID_NODE;
            std::string tmpName = "\x01m" + std::to_string(tempCounter++);
            ASTNode blk(NodeType::BLOCK, lbc.line, lbc.column);
            ASTNode tmpAssign(NodeType::VAR_ASSIGN, lbc.line, lbc.column);
            tmpAssign.name = tmpName;
            tmpAssign.left = rhs;
            blk.children.push_back(ast.addNode(std::move(tmpAssign)));
            for (size_t i = 0; i < names.size(); ++i) {
                ASTNode ref(NodeType::IDENTIFIER, lbc.line, lbc.column);
                ref.name = tmpName;
                ASTNode key(NodeType::LITERAL_STRING, lbc.line, lbc.column);
                key.literal = LiteralValue(names[i]);
                ASTNode acc(NodeType::INDEX_ACCESS, lbc.line, lbc.column);
                acc.left = ast.addNode(std::move(ref));
                acc.right = ast.addNode(std::move(key));
                ASTNode va(NodeType::VAR_ASSIGN, lbc.line, lbc.column);
                va.name = std::move(names[i]);
                va.left = ast.addNode(std::move(acc));
                blk.children.push_back(ast.addNode(std::move(va)));
            }
            return ast.addNode(std::move(blk));
        }
        current = savedPos;
    }

    if (check(TokenType::IDENTIFIER) && checkNext(TokenType::COLON)) {
        Token nameTok = advance();
        consume(TokenType::COLON, "Expected ':' in typed binding");
        TypeExpr declType = parseType(true);
        consume(TokenType::EQUAL, "Expected '=' after type annotation in binding");
        NodeIndex value = expression();
        if (value == INVALID_NODE) {
            return INVALID_NODE;
        }
        if (!requireStmtEnd()) {
            return INVALID_NODE;
        }
        ASTNode node(NodeType::VAR_ASSIGN, nameTok.line, nameTok.column);
        node.name = std::string(nameTok.lexeme);
        node.left = value;
        node.declaredType = std::move(declType);
        node.hasTypeAnnotations = true;
        return ast.addNode(std::move(node));
    }

    NodeIndex expr = expression();

    if (expr == INVALID_NODE) {
        return INVALID_NODE;
    }

    if (matchAny({TokenType::EQUAL, TokenType::PLUSEQUAL, TokenType::MINUSEQUAL,
                  TokenType::STAREQUAL, TokenType::SLASHEQUAL, TokenType::PERCENTEQUAL})) {
        Token assignTok = previous();
        NodeIndex value = expression();
        if (value == INVALID_NODE) {
            return INVALID_NODE;
        }
        if (!requireStmtEnd()) {
            return INVALID_NODE;
        }

        if (assignTok.type != TokenType::EQUAL) {
            BinaryOp bop = BinaryOp::ADD;
            switch (assignTok.type) {
                case TokenType::PLUSEQUAL: bop = BinaryOp::ADD; break;
                case TokenType::MINUSEQUAL: bop = BinaryOp::SUB; break;
                case TokenType::STAREQUAL: bop = BinaryOp::MUL; break;
                case TokenType::SLASHEQUAL: bop = BinaryOp::DIV; break;
                case TokenType::PERCENTEQUAL: bop = BinaryOp::MOD; break;
                default: break;
            }
            ASTNode bin(NodeType::BINARY_OP, assignTok.line, assignTok.column);
            bin.binaryOp = bop;
            bin.left = expr;
            bin.right = value;
            value = ast.addNode(std::move(bin));
        }

        const ASTNode& target = ast.get(expr);

        if (target.type == NodeType::IDENTIFIER) {
            ASTNode node(NodeType::VAR_ASSIGN, target.line, target.column);
            node.name = target.name;
            node.left = value;
            return ast.addNode(std::move(node));
        } else if (target.type == NodeType::MEMBER_ACCESS) {
            ASTNode node(NodeType::MEMBER_ASSIGN, target.line, target.column);
            node.name = target.name;
            node.left = target.left;
            node.right = value;
            return ast.addNode(std::move(node));
        } else if (target.type == NodeType::INDEX_ACCESS) {
            ASTNode node(NodeType::INDEX_ASSIGN, target.line, target.column);
            node.left = target.left;
            node.right = target.right;
            node.extra = value;
            return ast.addNode(std::move(node));
        } else if (target.type == NodeType::UNARY_OP && target.unaryOp == UnaryOp::DEREF) {
            ASTNode node(NodeType::DEREF_ASSIGN, target.line, target.column);
            node.left = target.left;
            node.right = value;
            return ast.addNode(std::move(node));
        }

        error(previous(), "Invalid assignment target");
        return INVALID_NODE;
    }

    if (!requireStmtEnd()) {
        return INVALID_NODE;
    }

    const ASTNode& exprNode = ast.get(expr);
    ASTNode node(NodeType::EXPR_STMT, exprNode.line, exprNode.column);
    node.left = expr;
    return ast.addNode(std::move(node));
}

NodeIndex Parser::expression() {
    ParseDepthGuard guard(parseDepth);
    if (maxParseDepth != 0 && parseDepth > maxParseDepth) {
        error(peek(), "Maximum expression nesting depth exceeded");
        if (!isAtEnd()) advance();
        return INVALID_NODE;
    }

    if (match(TokenType::AWAIT)) {
        Token awaitToken = previous();
        NodeIndex expr = expression();

        ASTNode node(NodeType::AWAIT_EXPR, awaitToken.line, awaitToken.column);
        node.left = expr;
        return ast.addNode(std::move(node));
    }

    NodeIndex cond = orExpr();
    if (match(TokenType::QUESTION)) {
        Token qTok = previous();
        NodeIndex thenExpr = expression();
        consume(TokenType::COLON, "Expected ':' in ternary expression");
        NodeIndex elseExpr = expression();
        ASTNode node(NodeType::TERNARY, qTok.line, qTok.column);
        node.left = cond;
        node.right = thenExpr;
        node.extra = elseExpr;
        return ast.addNode(std::move(node));
    }
    return cond;
}

NodeIndex Parser::orExpr() {
    NodeIndex left = andExpr();

    while (match(TokenType::OR)) {
        Token op = previous();
        NodeIndex right = andExpr();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = BinaryOp::OR;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::andExpr() {
    NodeIndex left = bitorExpr();

    while (match(TokenType::AND)) {
        Token op = previous();
        NodeIndex right = bitorExpr();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = BinaryOp::AND;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::bitorExpr() {
    NodeIndex left = bitxorExpr();

    while (match(TokenType::PIPE)) {
        Token op = previous();
        NodeIndex right = bitxorExpr();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = BinaryOp::BIT_OR;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::bitxorExpr() {
    NodeIndex left = bitandExpr();

    while (match(TokenType::CARET)) {
        Token op = previous();
        NodeIndex right = bitandExpr();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = BinaryOp::BIT_XOR;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::bitandExpr() {
    NodeIndex left = equality();

    while (match(TokenType::AMPERSAND)) {
        Token op = previous();
        NodeIndex right = equality();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = BinaryOp::BIT_AND;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::equality() {
    NodeIndex left = comparison();

    while (matchAny({TokenType::EQUALEQUAL, TokenType::BANGEQUAL})) {
        Token op = previous();
        NodeIndex right = comparison();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = (op.type == TokenType::EQUALEQUAL) ? BinaryOp::EQ : BinaryOp::NEQ;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::comparison() {
    NodeIndex left = shift();

    std::vector<std::pair<BinaryOp, NodeIndex>> chain;
    std::vector<Token> chainToks;

    while (true) {
        if (match(TokenType::IN)) {
            Token op = previous();
            NodeIndex container = shift();
            ASTNode mem(NodeType::MEMBER_ACCESS, op.line, op.column);
            mem.left = container;
            mem.name = "contains";
            ASTNode call(NodeType::CALL, op.line, op.column);
            call.left = ast.addNode(std::move(mem));
            call.children.push_back(left);
            left = ast.addNode(std::move(call));
            continue;
        }
        if ((check(TokenType::NOT) || (check(TokenType::IDENTIFIER) && peek().lexeme == "not")) &&
            checkNext(TokenType::IN)) {
            Token notTok = advance();
            advance();
            NodeIndex container = shift();
            ASTNode mem(NodeType::MEMBER_ACCESS, notTok.line, notTok.column);
            mem.left = container;
            mem.name = "contains";
            ASTNode call(NodeType::CALL, notTok.line, notTok.column);
            call.left = ast.addNode(std::move(mem));
            call.children.push_back(left);
            ASTNode neg(NodeType::UNARY_OP, notTok.line, notTok.column);
            neg.unaryOp = UnaryOp::NOT;
            neg.left = ast.addNode(std::move(call));
            left = ast.addNode(std::move(neg));
            continue;
        }
        if (!matchAny({TokenType::LESS, TokenType::LESSEQUAL,
                       TokenType::GREATER, TokenType::GREATEREQUAL})) {
            break;
        }
        Token op = previous();
        NodeIndex right = shift();
        BinaryOp bop = BinaryOp::LT;
        switch (op.type) {
            case TokenType::LESS: bop = BinaryOp::LT; break;
            case TokenType::LESSEQUAL: bop = BinaryOp::LTE; break;
            case TokenType::GREATER: bop = BinaryOp::GT; break;
            case TokenType::GREATEREQUAL: bop = BinaryOp::GTE; break;
            default: break;
        }
        chain.push_back({bop, right});
        chainToks.push_back(op);
    }

    if (chain.empty()) return left;
    if (chain.size() == 1) {
        ASTNode node(NodeType::BINARY_OP, chainToks[0].line, chainToks[0].column);
        node.binaryOp = chain[0].first;
        node.left = left;
        node.right = chain[0].second;
        return ast.addNode(std::move(node));
    }

    // Chained comparison: a < b < c -> (a < b) and (b < c)
    NodeIndex acc = INVALID_NODE;
    NodeIndex prevOperand = left;
    for (size_t i = 0; i < chain.size(); ++i) {
        ASTNode cmp(NodeType::BINARY_OP, chainToks[i].line, chainToks[i].column);
        cmp.binaryOp = chain[i].first;
        cmp.left = prevOperand;
        cmp.right = chain[i].second;
        NodeIndex cmpIdx = ast.addNode(std::move(cmp));
        if (acc == INVALID_NODE) {
            acc = cmpIdx;
        } else {
            ASTNode andNode(NodeType::BINARY_OP, chainToks[i].line, chainToks[i].column);
            andNode.binaryOp = BinaryOp::AND;
            andNode.left = acc;
            andNode.right = cmpIdx;
            acc = ast.addNode(std::move(andNode));
        }
        prevOperand = chain[i].second;
    }
    return acc;
}

NodeIndex Parser::shift() {
    NodeIndex left = term();

    while (matchAny({TokenType::LSHIFT, TokenType::RSHIFT})) {
        Token op = previous();
        NodeIndex right = term();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = (op.type == TokenType::LSHIFT) ? BinaryOp::SHL : BinaryOp::SHR;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::term() {
    NodeIndex left = factor();

    while (matchAny({TokenType::PLUS, TokenType::MINUS})) {
        Token op = previous();
        NodeIndex right = factor();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        node.binaryOp = (op.type == TokenType::PLUS) ? BinaryOp::ADD : BinaryOp::SUB;
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::factor() {
    NodeIndex left = unary();

    while (matchAny({TokenType::STAR, TokenType::SLASH, TokenType::PERCENT})) {
        Token op = previous();
        NodeIndex right = unary();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        switch (op.type) {
            case TokenType::STAR: node.binaryOp = BinaryOp::MUL; break;
            case TokenType::SLASH: node.binaryOp = BinaryOp::DIV; break;
            case TokenType::PERCENT: node.binaryOp = BinaryOp::MOD; break;
            default: break;
        }
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
}

NodeIndex Parser::unary() {
    ParseDepthGuard guard(parseDepth);
    if (maxParseDepth != 0 && parseDepth > maxParseDepth) {
        error(peek(), "Maximum expression nesting depth exceeded");
        if (!isAtEnd()) advance();
        return INVALID_NODE;
    }

    if (matchAny({TokenType::MINUS, TokenType::BANG, TokenType::NOT, TokenType::TILDE,
                  TokenType::AMPERSAND, TokenType::STAR})) {
        Token op = previous();
        NodeIndex right = unary();

        ASTNode node(NodeType::UNARY_OP, op.line, op.column);
        if (op.type == TokenType::MINUS) {
            node.unaryOp = UnaryOp::NEG;
        } else if (op.type == TokenType::TILDE) {
            node.unaryOp = UnaryOp::BIT_NOT;
        } else if (op.type == TokenType::AMPERSAND) {
            node.unaryOp = UnaryOp::ADDR_OF;
        } else if (op.type == TokenType::STAR) {
            node.unaryOp = UnaryOp::DEREF;
        } else {
            node.unaryOp = UnaryOp::NOT;
        }
        node.left = right;
        return ast.addNode(std::move(node));
    }

    return postfix();
}

NodeIndex Parser::postfix() {
    NodeIndex expr = primary();

    while (true) {
        if (match(TokenType::LPAREN)) {
            Token callToken = previous();
            std::vector<NodeIndex> args = argumentList();
            consume(TokenType::RPAREN, "Expected ')' after arguments");

            ASTNode node(NodeType::CALL, callToken.line, callToken.column);
            node.left = expr;
            node.children = std::move(args);
            expr = ast.addNode(std::move(node));
        } else if (match(TokenType::DOT)) {
            Token memberToken;
            if (check(TokenType::IDENTIFIER) || check(TokenType::AWAIT)) {
                memberToken = advance();
            } else {
                memberToken = consume(TokenType::IDENTIFIER, "Expected member name after '.'");
            }

            ASTNode node(NodeType::MEMBER_ACCESS, memberToken.line, memberToken.column);
            node.left = expr;
            node.name = std::string(memberToken.lexeme);
            expr = ast.addNode(std::move(node));
        } else if (match(TokenType::LBRACKET)) {
            Token bracketToken = previous();
            if (match(TokenType::COLON)) {
                NodeIndex endExpr = INVALID_NODE;
                if (!check(TokenType::RBRACKET)) {
                    endExpr = expression();
                }
                consume(TokenType::RBRACKET, "Expected ']' after slice");
                ASTNode node(NodeType::SLICE_ACCESS, bracketToken.line, bracketToken.column);
                node.left = expr;
                node.right = INVALID_NODE;
                node.extra = endExpr;
                expr = ast.addNode(std::move(node));
            } else {
                NodeIndex index = expression();
                if (match(TokenType::COLON)) {
                    NodeIndex endExpr = INVALID_NODE;
                    if (!check(TokenType::RBRACKET)) {
                        endExpr = expression();
                    }
                    consume(TokenType::RBRACKET, "Expected ']' after slice");
                    ASTNode node(NodeType::SLICE_ACCESS, bracketToken.line, bracketToken.column);
                    node.left = expr;
                    node.right = index;
                    node.extra = endExpr;
                    expr = ast.addNode(std::move(node));
                } else {
                    consume(TokenType::RBRACKET, "Expected ']' after index");
                    ASTNode node(NodeType::INDEX_ACCESS, bracketToken.line, bracketToken.column);
                    node.left = expr;
                    node.right = index;
                    expr = ast.addNode(std::move(node));
                }
            }
        } else {
            break;
        }
    }

    return expr;
}

NodeIndex Parser::primary() {
    Token tok = peek();

    if (match(TokenType::INTEGER)) {
        ASTNode node(NodeType::LITERAL_INT, tok.line, tok.column);
        node.literal = LiteralValue(tok.intValue);
        return ast.addNode(std::move(node));
    }

    if (match(TokenType::FLOAT)) {
        ASTNode node(NodeType::LITERAL_FLOAT, tok.line, tok.column);
        node.literal = LiteralValue(tok.floatValue);
        return ast.addNode(std::move(node));
    }

    if (match(TokenType::STRING)) {
        ASTNode node(NodeType::LITERAL_STRING, tok.line, tok.column);
        node.literal = LiteralValue(decodeStringLiteral(tok.lexeme));
        return ast.addNode(std::move(node));
    }

    if (match(TokenType::FSTRING)) {
        std::string_view inner = stripFStringDelims(tok.lexeme);
        std::string litBuf;
        NodeIndex acc = INVALID_NODE;
        auto flushLit = [&]() {
            if (litBuf.empty()) return;
            ASTNode ln(NodeType::LITERAL_STRING, tok.line, tok.column);
            ln.literal = LiteralValue(unescapeStringSlice(litBuf));
            litBuf.clear();
            NodeIndex li = ast.addNode(std::move(ln));
            if (acc == INVALID_NODE) {
                acc = li;
            } else {
                ASTNode add(NodeType::BINARY_OP, tok.line, tok.column);
                add.binaryOp = BinaryOp::ADD;
                add.left = acc;
                add.right = li;
                acc = ast.addNode(std::move(add));
            }
        };
        for (size_t i = 0; i < inner.size(); ++i) {
            if (inner[i] == '{') {
                if (i + 1 < inner.size() && inner[i + 1] == '{') {
                    litBuf += '{';
                    ++i;
                    continue;
                }
                flushLit();
                size_t exprStart = i + 1;
                int depth = 1;
                ++i;
                while (i < inner.size() && depth > 0) {
                    if (inner[i] == '{') ++depth;
                    else if (inner[i] == '}') --depth;
                    if (depth > 0) ++i;
                }
                if (depth != 0) {
                    error(tok, "Unclosed '{' in f-string expression");
                    return INVALID_NODE;
                }
                std::string_view exprSrc = inner.substr(exprStart, i - exprStart);
                Lexer subLex(exprSrc);
                auto subToks = subLex.tokenize();
                if (!subLex.errors().empty()) {
                    error(tok, "Invalid expression in f-string");
                    return INVALID_NODE;
                }
                Parser subParser(subToks, exprSrc);
                NodeIndex subExpr = subParser.expression();
                if (subExpr == INVALID_NODE || subParser.hasErrors()) {
                    error(tok, "Failed to parse f-string expression");
                    return INVALID_NODE;
                }
                const AST& subAst = subParser.getAST();
                std::function<NodeIndex(NodeIndex)> cloneSub = [&](NodeIndex idx) -> NodeIndex {
                    if (idx == INVALID_NODE) return INVALID_NODE;
                    ASTNode c = subAst.get(idx);
                    c.line = tok.line;
                    c.column = tok.column;
                    c.left = cloneSub(c.left);
                    c.right = cloneSub(c.right);
                    c.extra = cloneSub(c.extra);
                    for (NodeIndex& ch : c.children) ch = cloneSub(ch);
                    for (NodeIndex& df : c.defaultArgs) df = cloneSub(df);
                    return ast.addNode(std::move(c));
                };
                NodeIndex cloned = cloneSub(subExpr);
                ASTNode strFn(NodeType::IDENTIFIER, tok.line, tok.column);
                strFn.name = "str";
                ASTNode call(NodeType::CALL, tok.line, tok.column);
                call.left = ast.addNode(std::move(strFn));
                call.children.push_back(cloned);
                NodeIndex callIdx = ast.addNode(std::move(call));
                if (acc == INVALID_NODE) {
                    acc = callIdx;
                } else {
                    ASTNode add(NodeType::BINARY_OP, tok.line, tok.column);
                    add.binaryOp = BinaryOp::ADD;
                    add.left = acc;
                    add.right = callIdx;
                    acc = ast.addNode(std::move(add));
                }
            } else if (inner[i] == '}' && i + 1 < inner.size() && inner[i + 1] == '}') {
                litBuf += '}';
                ++i;
            } else {
                litBuf += inner[i];
            }
        }
        flushLit();
        if (acc == INVALID_NODE) {
            ASTNode empty(NodeType::LITERAL_STRING, tok.line, tok.column);
            empty.literal = LiteralValue(std::string());
            return ast.addNode(std::move(empty));
        }
        return acc;
    }

    if (match(TokenType::TRUE)) {
        ASTNode node(NodeType::LITERAL_BOOL, tok.line, tok.column);
        node.literal = LiteralValue(true);
        return ast.addNode(std::move(node));
    }

    if (match(TokenType::FALSE)) {
        ASTNode node(NodeType::LITERAL_BOOL, tok.line, tok.column);
        node.literal = LiteralValue(false);
        return ast.addNode(std::move(node));
    }

    if (check(TokenType::IDENTIFIER) && checkNext(TokenType::FATARROW)) {
        Token paramTok = advance();
        advance(); // consume '=>'
        NodeIndex bodyExpr = expression();
        std::string fnName = "\x01fn" + std::to_string(tempCounter++);
        ASTNode retNode(NodeType::RETURN_STMT, paramTok.line, paramTok.column);
        retNode.left = bodyExpr;
        ASTNode blkNode(NodeType::BLOCK, paramTok.line, paramTok.column);
        blkNode.children.push_back(ast.addNode(std::move(retNode)));
        ASTNode fnNode(NodeType::FUNC_DECL, paramTok.line, paramTok.column);
        fnNode.name = fnName;
        fnNode.paramNames.push_back(std::string(paramTok.lexeme));
        fnNode.left = ast.addNode(std::move(blkNode));
        liftedLambdas.push_back(ast.addNode(std::move(fnNode)));
        ASTNode ref(NodeType::IDENTIFIER, paramTok.line, paramTok.column);
        ref.name = std::move(fnName);
        return ast.addNode(std::move(ref));
    }

    if (match(TokenType::IDENTIFIER)) {
        ASTNode node(NodeType::IDENTIFIER, tok.line, tok.column);
        node.name = std::string(tok.lexeme);
        return ast.addNode(std::move(node));
    }

    if (match(TokenType::LBRACKET)) {
        ASTNode node(NodeType::ARRAY_LITERAL, tok.line, tok.column);

        if (!check(TokenType::RBRACKET)) {
            do {
                skipNewlines();
                if (match(TokenType::DOTDOTDOT)) {
                    Token spTok = previous();
                    ASTNode sp(NodeType::SPREAD, spTok.line, spTok.column);
                    sp.left = expression();
                    node.children.push_back(ast.addNode(std::move(sp)));
                } else {
                    node.children.push_back(expression());
                }
                skipNewlines();
            } while (match(TokenType::COMMA));
        }

        consume(TokenType::RBRACKET, "Expected ']' after array elements");
        return ast.addNode(std::move(node));
    }

    if (match(TokenType::LBRACE)) {
        ASTNode node(NodeType::MAP_LITERAL, tok.line, tok.column);

        if (!check(TokenType::RBRACE)) {
            do {
                skipNewlines();
                if (match(TokenType::DOTDOTDOT)) {
                    Token spTok = previous();
                    ASTNode sp(NodeType::SPREAD, spTok.line, spTok.column);
                    sp.left = expression();
                    NodeIndex spIdx = ast.addNode(std::move(sp));
                    node.children.push_back(spIdx);
                    node.children.push_back(INVALID_NODE);
                } else {
                    node.children.push_back(expression());
                    consume(TokenType::COLON, "Expected ':' after map key");
                    skipNewlines();
                    node.children.push_back(expression());
                }
                skipNewlines();
            } while (match(TokenType::COMMA));
        }

        consume(TokenType::RBRACE, "Expected '}' after map elements");
        return ast.addNode(std::move(node));
    }

    if (check(TokenType::LPAREN)) {
        size_t savedPos = current;
        Token lpTok = advance();
        std::vector<std::string> params;
        bool okLambda = true;
        if (!check(TokenType::RPAREN)) {
            do {
                if (!check(TokenType::IDENTIFIER)) { okLambda = false; break; }
                params.push_back(std::string(advance().lexeme));
            } while (match(TokenType::COMMA));
        }
        if (okLambda && match(TokenType::RPAREN) && match(TokenType::FATARROW)) {
            NodeIndex bodyExpr = expression();
            std::string fnName = "\x01fn" + std::to_string(tempCounter++);
            ASTNode retNode(NodeType::RETURN_STMT, lpTok.line, lpTok.column);
            retNode.left = bodyExpr;
            ASTNode blkNode(NodeType::BLOCK, lpTok.line, lpTok.column);
            blkNode.children.push_back(ast.addNode(std::move(retNode)));
            ASTNode fnNode(NodeType::FUNC_DECL, lpTok.line, lpTok.column);
            fnNode.name = fnName;
            fnNode.paramNames = std::move(params);
            fnNode.left = ast.addNode(std::move(blkNode));
            liftedLambdas.push_back(ast.addNode(std::move(fnNode)));
            ASTNode ref(NodeType::IDENTIFIER, lpTok.line, lpTok.column);
            ref.name = std::move(fnName);
            return ast.addNode(std::move(ref));
        }
        current = savedPos;
    }

    if (match(TokenType::LPAREN)) {
        NodeIndex expr = expression();
        consume(TokenType::RPAREN, "Expected ')' after expression");
        return expr;
    }

    error(tok, "Expected expression");
    return INVALID_NODE;
}

std::vector<NodeIndex> Parser::argumentList() {
    std::vector<NodeIndex> args;

    if (!check(TokenType::RPAREN)) {
        do {
            skipNewlines();
            args.push_back(expression());
            skipNewlines();
        } while (match(TokenType::COMMA));
    }

    return args;
}

bool Parser::consumeTypeAngleClose(const std::string& message) {
    if (pendingRightAngle) {
        pendingRightAngle = false;
        return true;
    }
    if (match(TokenType::GREATER)) {
        return true;
    }
    if (match(TokenType::RSHIFT)) {
        pendingRightAngle = true;
        return true;
    }
    error(peek(), message + " (got '" +
                  nevaarize::diagnostic_text::sanitize(peek().lexeme) + "')");
    return false;
}

TypeExpr Parser::parseType(bool topLevel) {
    ParseDepthGuard guard(parseDepth);
    TypeExpr result;
    if (maxParseDepth != 0 && parseDepth > maxParseDepth) {
        error(peek(), "Maximum type nesting depth exceeded");
        return result;
    }

    if (match(TokenType::STAR)) {
        result.kind = TypeKind::PTR;
        TypeExpr inner = parseType(false);
        if (inner.kind == TypeKind::VOID) {
            error(peek(), "Pointer target type cannot be 'void'");
        }
        result.args.push_back(std::move(inner));
    } else if (match(TokenType::AMPERSAND)) {
        result.kind = TypeKind::REF;
        TypeExpr inner = parseType(false);
        if (inner.kind == TypeKind::VOID) {
            error(peek(), "Borrow target type cannot be 'void'");
        }
        result.args.push_back(std::move(inner));
    } else if (match(TokenType::LPAREN)) {
        std::vector<TypeExpr> items;
        if (!check(TokenType::RPAREN)) {
            do {
                skipNewlines();
                items.push_back(parseType(false));
                skipNewlines();
            } while (match(TokenType::COMMA));
        }
        consume(TokenType::RPAREN, "Expected ')' in type list");
        if (match(TokenType::MINUS)) {
            if (!match(TokenType::GREATER)) {
                error(peek(), "Expected '->' after parameter list in function type");
                return result;
            }
            result.kind = TypeKind::FUNC;
            result.args = std::move(items);
            result.args.push_back(parseType(false));
        } else {
            if (items.size() < 2) {
                error(peek(), "Tuple type requires at least 2 element types");
            }
            result.kind = TypeKind::TUPLE;
            result.args = std::move(items);
        }
    } else if (check(TokenType::IDENTIFIER)) {
        Token typeTok = advance();
        std::string_view name = typeTok.lexeme;
        if (name == "int") {
            result.kind = TypeKind::INT;
        } else if (name == "i32") {
            result.kind = TypeKind::I32;
        } else if (name == "u32") {
            result.kind = TypeKind::U32;
        } else if (name == "u64") {
            result.kind = TypeKind::U64;
        } else if (name == "f32") {
            result.kind = TypeKind::F32;
        } else if (name == "byte") {
            result.kind = TypeKind::BYTE;
        } else if (name == "float") {
            result.kind = TypeKind::FLOAT;
        } else if (name == "bool") {
            result.kind = TypeKind::BOOL;
        } else if (name == "string") {
            result.kind = TypeKind::STRING;
        } else if (name == "any") {
            result.kind = TypeKind::ANY;
        } else if (name == "void") {
            result.kind = TypeKind::VOID;
        } else if (name == "nil") {
            result.kind = TypeKind::NIL;
        } else if (name == "array") {
            result.kind = TypeKind::ARRAY;
            consume(TokenType::LESS, "Expected '<' after 'array'");
            result.args.push_back(parseType(false));
            consumeTypeAngleClose("Expected '>' after array element type");
        } else if (name == "map") {
            result.kind = TypeKind::MAP;
            consume(TokenType::LESS, "Expected '<' after 'map'");
            result.args.push_back(parseType(false));
            consume(TokenType::COMMA, "Expected ',' between map key and value types");
            result.args.push_back(parseType(false));
            consumeTypeAngleClose("Expected '>' after map value type");
        } else if (name == "task") {
            result.kind = TypeKind::TASK;
            consume(TokenType::LESS, "Expected '<' after 'task'");
            result.args.push_back(parseType(false));
            consumeTypeAngleClose("Expected '>' after task result type");
        } else if (name == "result") {
            result.kind = TypeKind::RESULT;
            consume(TokenType::LESS, "Expected '<' after 'result'");
            result.args.push_back(parseType(false));
            consume(TokenType::COMMA, "Expected ',' between result ok and err types");
            result.args.push_back(parseType(false));
            consumeTypeAngleClose("Expected '>' after result error type");
        } else {
            if (check(TokenType::LESS)) {
                error(peek(), "User-defined generic types are not supported in G005/G006");
            }
            result.kind = TypeKind::STRUCT;
            result.name = std::string(name);
        }
    } else {
        error(peek(), "Expected type annotation");
    }

    if (match(TokenType::QUESTION)) {
        if (result.kind == TypeKind::VOID) {
            error(previous(), "Type 'void' cannot be nullable");
        } else {
            result.nullable = true;
        }
    }

    if (topLevel && pendingRightAngle) {
        pendingRightAngle = false;
        error(peek(), "Unexpected extra '>' in type annotation");
    }
    return result;
}

} // namespace nevaarize
