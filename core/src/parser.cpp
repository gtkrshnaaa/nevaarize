/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Parser.cpp - Nevaarize Recursive Descent Parser Implementation
 *
 * Full parser implementation with expression precedence handling.
 */

#include "parser.hpp"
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
        std::vector<TypeExpr> parsedParamTypes;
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
                node.paramNames.push_back(std::move(paramName));
                parsedParamTypes.push_back(std::move(paramType));
            }
        } while (match(TokenType::COMMA));
        if (anyParamTyped) {
            node.paramTypes = std::move(parsedParamTypes);
            node.hasTypeAnnotations = true;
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
        std::string_view path = pathToken.lexeme;
        if (path.size() >= 2) {
            path = path.substr(1, path.size() - 2);
        }
        node.name = std::string(path);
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

    if (match(TokenType::EQUAL)) {
        NodeIndex value = expression();
        if (value == INVALID_NODE) {
            return INVALID_NODE;
        }
        if (!requireStmtEnd()) {
            return INVALID_NODE;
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

    return orExpr();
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

    while (matchAny({TokenType::LESS, TokenType::LESSEQUAL,
                     TokenType::GREATER, TokenType::GREATEREQUAL})) {
        Token op = previous();
        NodeIndex right = shift();

        ASTNode node(NodeType::BINARY_OP, op.line, op.column);
        switch (op.type) {
            case TokenType::LESS: node.binaryOp = BinaryOp::LT; break;
            case TokenType::LESSEQUAL: node.binaryOp = BinaryOp::LTE; break;
            case TokenType::GREATER: node.binaryOp = BinaryOp::GT; break;
            case TokenType::GREATEREQUAL: node.binaryOp = BinaryOp::GTE; break;
            default: break;
        }
        node.left = left;
        node.right = right;
        left = ast.addNode(std::move(node));
    }

    return left;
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
            NodeIndex index = expression();
            consume(TokenType::RBRACKET, "Expected ']' after index");

            ASTNode node(NodeType::INDEX_ACCESS, bracketToken.line, bracketToken.column);
            node.left = expr;
            node.right = index;
            expr = ast.addNode(std::move(node));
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
        std::string_view str = tok.lexeme;
        if (str.size() >= 7 && str.substr(0, 4) == "r\"\"\"" && str.substr(str.size() - 3) == "\"\"\"") {
            node.literal = LiteralValue(std::string(str.substr(4, str.size() - 7)));
            return ast.addNode(std::move(node));
        }
        if (str.size() >= 6 && str.substr(0, 3) == "\"\"\"" && str.substr(str.size() - 3) == "\"\"\"") {
            str = str.substr(3, str.size() - 6);
        } else if (str.size() >= 2) {
            str = str.substr(1, str.size() - 2);
        }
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
                    default: unescaped += '\\'; unescaped += next; break;
                }
            } else {
                unescaped += str[i];
            }
        }
        node.literal = LiteralValue(std::move(unescaped));
        return ast.addNode(std::move(node));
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
                node.children.push_back(expression());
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
                node.children.push_back(expression());
                consume(TokenType::COLON, "Expected ':' after map key");
                skipNewlines();
                node.children.push_back(expression());
                skipNewlines();
            } while (match(TokenType::COMMA));
        }

        consume(TokenType::RBRACE, "Expected '}' after map elements");
        return ast.addNode(std::move(node));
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
