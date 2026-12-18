/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * lsp.hpp - Nevaarize Language Server Protocol entry point.
 */

#ifndef NEVAARIZE_LSP_HPP
#define NEVAARIZE_LSP_HPP

namespace nevaarize {
namespace lsp {

/**
 * Run the framed JSON-RPC Language Server Protocol loop over stdin/stdout.
 * Returns 0 after clean shutdown/exit and non-zero on transport or protocol
 * startup failure.
 */
int runServer();

} // namespace lsp
} // namespace nevaarize

#endif // NEVAARIZE_LSP_HPP
