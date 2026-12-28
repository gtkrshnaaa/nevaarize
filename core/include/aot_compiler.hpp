/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * aot_compiler.hpp - `nevaarize build` AOT compiler entry points (Tier 1 pure
 * freestanding static ELF64 + Tier 2 full-language standalone ELF64 bundle).
 */

#ifndef NEVAARIZE_AOT_COMPILER_HPP
#define NEVAARIZE_AOT_COMPILER_HPP

#include <string>
#include <vector>

namespace nevaarize {
namespace aot {

// CLI handler for `nevaarize build <input.nva> [-o|-to <output>] [--aot-pure|--aot-bundle]`
int runBuildCli(const std::vector<std::string>& args, const char* exePath);

} // namespace aot
} // namespace nevaarize

#endif // NEVAARIZE_AOT_COMPILER_HPP
