/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * string.hpp - Nevaarize Standard Library
 *
 * Provides string manipulation functions for the Nevaarize interpreter fallback.
 */

#ifndef NEVAARIZE_STDLIB_STRING_HPP
#define NEVAARIZE_STDLIB_STRING_HPP

#include "value.hpp"
#include <string>
#include <unordered_map>
#include <vector>

namespace nevaarize {
namespace stdlib {

std::string formatString(const std::string& pattern, const std::vector<std::string>& args);
std::string renderTemplateString(const std::string& text,
                                 const std::unordered_map<std::string, std::string>& values);

// Registrasi namespace std.string
std::unordered_map<std::string, NativeFunction> getStringLibrary();

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_STRING_HPP
