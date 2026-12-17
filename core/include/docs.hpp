/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * docs.hpp - Terminal-callable Nevaarize documentation and developer guide.
 */

#ifndef NEVAARIZE_DOCS_HPP
#define NEVAARIZE_DOCS_HPP

#include <string>
#include <vector>

namespace nevaarize::docs {

/**
 * Execute the terminal documentation command.
 * Arguments are the tokens after "docs" or "guide".
 */
int runDocs(const std::vector<std::string>& args, const char* program);

} // namespace nevaarize::docs

#endif // NEVAARIZE_DOCS_HPP
