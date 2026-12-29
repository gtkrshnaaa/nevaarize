/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * edit.hpp - Atomic surgical source editing and unified diff stdlib module.
 */

#ifndef NEVAARIZE_STDLIB_EDIT_HPP
#define NEVAARIZE_STDLIB_EDIT_HPP

#include <cstdint>
#include <string>

namespace nevaarize {
namespace stdlib {

struct EditResult {
    bool ok = false;
    bool changed = false;
    int64_t count = 0;
    std::string diff;
    std::string error;
};

EditResult editReplaceExact(const std::string& path,
                            const std::string& target,
                            const std::string& replacement);
EditResult editReplaceUnique(const std::string& path,
                             const std::string& target,
                             const std::string& replacement);
EditResult editPreviewReplace(const std::string& path,
                              const std::string& target,
                              const std::string& replacement);
EditResult editReplaceRegex(const std::string& path,
                            const std::string& pattern,
                            const std::string& replacement);
EditResult editReplaceRange(const std::string& path,
                            int64_t startLine,
                            int64_t endLine,
                            const std::string& replacement);
EditResult editInsertLines(const std::string& path,
                           int64_t afterLine,
                           const std::string& text);
EditResult editDeleteRange(const std::string& path,
                           int64_t startLine,
                           int64_t endLine);
std::string editReadLines(const std::string& path,
                          int64_t startLine,
                          int64_t endLine);
std::string editDiffText(const std::string& oldText,
                         const std::string& newText,
                         const std::string& label);
std::string editDiffFile(const std::string& path,
                         const std::string& newText);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_EDIT_HPP
