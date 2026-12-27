/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * g006_lowering.hpp - AST lowering for G006 expanded static types
 *
 * Lowers verified G006 constructs (result<T, E>, tagged enums, tuple
 * destructuring, and contextual nil literals) into standard GC-safe AST
 * nodes after static type checking succeeds. Untyped dynamic programs
 * bypass this pass completely.
 */

#ifndef NEVAARIZE_G006_LOWERING_HPP
#define NEVAARIZE_G006_LOWERING_HPP

#include "ast.hpp"

namespace nevaarize {

void lowerG006Ast(AST& ast);

} // namespace nevaarize

#endif // NEVAARIZE_G006_LOWERING_HPP
