/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * lsp_protocol.hpp - JSON and feature helpers for the LSP server.
 */

#ifndef NEVAARIZE_LSP_PROTOCOL_HPP
#define NEVAARIZE_LSP_PROTOCOL_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace nevaarize {
namespace lsp {

std::string jsonQuote(std::string_view value);
std::string localPathFromUri(const std::string& uri);
std::string stripAnsi(std::string_view value);
std::string trimWhitespace(std::string value);
std::string buildPublishDiagnostics(const std::string& uri, const std::string& source);
std::string buildHoverResult(const std::string& source, int64_t line, int64_t character);
std::string buildCompletionResult(const std::string& source, int64_t line, int64_t character);
std::string buildDefinitionResult(const std::string& source, const std::string& uri,
                                  int64_t line, int64_t character);
std::string buildReferencesResult(const std::string& source, const std::string& uri,
                                  int64_t line, int64_t character);
std::string buildRenameResult(const std::string& source, const std::string& uri,
                              int64_t line, int64_t character, const std::string& newName);
std::string buildDocumentSymbolsResult(const std::string& source);
std::string buildWorkspaceSymbolsResult(
    const std::unordered_map<std::string, std::string>& documents, const std::string& query);
std::string buildSignatureHelpResult(const std::string& source, int64_t line, int64_t character);
std::string buildSemanticTokensResult(const std::string& source);
std::string buildCodeActionsResult(const std::string& source, const std::string& uri,
                                   int64_t line, int64_t character);
std::string buildWorkspaceDefinitionResult(
    const std::unordered_map<std::string, std::string>& documents,
    const std::string& uri, int64_t line, int64_t character);
std::string buildWorkspaceReferencesResult(
    const std::unordered_map<std::string, std::string>& documents,
    const std::string& uri, int64_t line, int64_t character);
std::string buildWorkspaceRenameResult(
    const std::unordered_map<std::string, std::string>& documents,
    const std::string& uri, int64_t line, int64_t character, const std::string& newName);
std::string buildDocumentLinksResult(const std::string& source, const std::string& uri);
std::string applyDocumentChange(const std::string& source, int64_t startLine, int64_t startChar,
                                int64_t endLine, int64_t endChar, const std::string& text);

} // namespace lsp
} // namespace nevaarize

#endif // NEVAARIZE_LSP_PROTOCOL_HPP
