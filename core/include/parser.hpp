/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Parser.hpp - Nevaarize Recursive Descent Parser
 *
 * Parses token stream into a flattened AST with expression precedence handling.
 */

#ifndef NEVAARIZE_PARSER_HPP
#define NEVAARIZE_PARSER_HPP

#include "token.hpp"
#include "ast.hpp"
#include "runtime_policy.hpp"
#include <vector>
#include <string>
#include <initializer_list>

namespace nevaarize {

/**
 * Recursive descent parser for Nevaarize.
 * Produces a flattened AST from a token stream.
 */
class Parser {
public:
    explicit Parser(const std::vector<Token>& tokens, std::string_view source);

    /**
     * Parse the entire token stream into an AST.
     * Returns the root node index, or INVALID_NODE on failure.
     */
    NodeIndex parse();

    /**
     * Get the constructed AST.
     */
    AST& getAST() { return ast; }
    const AST& getAST() const { return ast; }

    /**
     * Check if parsing had errors.
     */
    bool hasErrors() const { return !errorMessages.empty(); }

    /**
     * Get all error messages.
     */
    const std::vector<std::string>& errors() const { return errorMessages; }

private:
    const std::vector<Token>& tokens;
    std::string_view source;
    size_t current;
    AST ast;
    std::vector<std::string> errorMessages;
    size_t parseDepth = 0;
    size_t maxParseDepth = 0;
    int loopDepth = 0;
    int functionDepth = 0;
    bool pendingRightAngle = false;
    size_t tempCounter = 0;
    std::vector<NodeIndex> liftedLambdas;

    // Token navigation
    const Token& peek() const;
    const Token& previous() const;
    const Token& advance();
    bool isAtEnd() const;
    bool check(TokenType type) const;
    bool match(TokenType type);
    bool matchAny(std::initializer_list<TokenType> types);
    Token consume(TokenType type, const std::string& message);

    // Error handling
    std::string formatError(const Token& tok, const std::string& message) const;
    void error(const Token& tok, const std::string& message);
    void synchronize();
    bool requireStatementEnd(const std::string& context);
    void skipStatementRemainder();

    // Skip insignificant newlines
    void skipNewlines();

    // Grammar rules - Statements
    NodeIndex program();
    NodeIndex declaration();
    NodeIndex funcDeclaration(bool isAsync = false);
    NodeIndex structDeclaration();
    NodeIndex enumDeclaration();
    NodeIndex importStatement();
    NodeIndex statement();
    NodeIndex ifStatement();
    NodeIndex forStatement();
    NodeIndex whileStatement();
    NodeIndex breakStatement();
    NodeIndex continueStatement();
    NodeIndex returnStatement();
    NodeIndex tryStatement();
    NodeIndex throwStatement();
    NodeIndex block();
    NodeIndex expressionStatement();
    NodeIndex assignmentOrExprStmt();

    // Grammar rules - Expressions
    NodeIndex expression();
    NodeIndex orExpr();
    NodeIndex andExpr();
    NodeIndex bitorExpr();
    NodeIndex bitxorExpr();
    NodeIndex bitandExpr();
    NodeIndex equality();
    NodeIndex comparison();
    NodeIndex shift();
    NodeIndex term();
    NodeIndex factor();
    NodeIndex unary();
    NodeIndex postfix();
    NodeIndex primary();

    // Helper for call arguments
    std::vector<NodeIndex> argumentList();

    // Grammar rules - Optional static type annotations (G005)
    TypeExpr parseType(bool topLevel = true);
    bool consumeTypeAngleClose(const std::string& message);
    bool checkNext(TokenType type) const;
};

} // namespace nevaarize

#endif // NEVAARIZE_PARSER_HPP
