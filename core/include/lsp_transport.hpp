/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * lsp_transport.hpp - Content-Length framed stdin/stdout transport helpers.
 */

#ifndef NEVAARIZE_LSP_TRANSPORT_HPP
#define NEVAARIZE_LSP_TRANSPORT_HPP

#include <string>

namespace nevaarize {
namespace lsp {

enum class ReadStatus {
    Message,
    EndOfFile,
    Error
};

ReadStatus readFramedMessage(std::string& message, std::string& error);
bool writeFramedMessage(const std::string& message);

} // namespace lsp
} // namespace nevaarize

#endif // NEVAARIZE_LSP_TRANSPORT_HPP
