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

namespace nevaarize {
namespace lsp {

std::string jsonQuote(std::string_view value);
std::string stripAnsi(std::string_view value);
std::string trimWhitespace(std::string value);
std::string buildPublishDiagnostics(const std::string& uri, const std::string& source);
std::string buildHoverResult(const std::string& source, int64_t line, int64_t character);
std::string buildCompletionResult(const std::string& source, int64_t line, int64_t character);

} // namespace lsp
} // namespace nevaarize

#endif // NEVAARIZE_LSP_PROTOCOL_HPP
