/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * aot_diag.hpp - Human-readable (source snippet + caret + help) and
 * agent-friendly (--json-diagnostics) compile-time diagnostics for `nevaarize build`.
 */

#ifndef NEVAARIZE_AOT_DIAG_HPP
#define NEVAARIZE_AOT_DIAG_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace nevaarize {
namespace aot {

struct BuildDiagnostic {
    std::string severity; // "error" or "warning"
    std::string rule;     // e.g. "aot.divzero", "type.mismatch", "parse.syntax"
    std::string file;
    int32_t line = 0;     // 1-indexed when known
    int32_t column = 0;   // 1-indexed when known
    std::string message;
    std::string help;
};

void renderBuildDiagnostics(const std::vector<BuildDiagnostic>& diags,
                            const std::string& source,
                            bool jsonMode);

void renderBuildSummary(size_t errorCount, size_t warningCount,
                        const std::string& file, bool jsonMode);

// Parse "Line X, Col Y" or "[Line X, Col Y]" from legacy lexer/parser messages.
void extractLineCol(const std::string& raw, int32_t& line, int32_t& col);

} // namespace aot
} // namespace nevaarize

#endif // NEVAARIZE_AOT_DIAG_HPP
