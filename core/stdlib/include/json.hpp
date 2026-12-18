/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * JSON.hpp - Nevaarize JSON Standard Library
 *
 * High-performance JSON parsing with zero external dependencies.
 * Supports parsing JSON into Nevaarize native Map and Array structures.
 */

#ifndef NEVAARIZE_STDLIB_JSON_HPP
#define NEVAARIZE_STDLIB_JSON_HPP

#include "value.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

/**
 * Get all JSON library functions.
 */
std::unordered_map<std::string, NativeFunction> getJSONLibrary();

/**
 * Parse JSON file content into Nevaarize Value.
 * Resolves relative paths against the provided source directory.
 */
Value parseJSONFile(const std::string& filePath, const std::string& sourceDir);

/**
 * Parse a JSON string directly into Nevaarize Value.
 */
Value parseJSONString(const std::string& jsonContent);

/**
 * Last JSON parse error description including byte offset.
 */
std::string lastJSONError();
void clearJSONError();
void setJSONError(size_t pos, const std::string& message);

/**
 * Resolve an RFC 6901 JSON Pointer against a native JSON value.
 * Returns nil and sets LastError when the pointer is malformed or unresolved.
 * An empty pointer returns the original document.
 */
Value jsonPointerGet(const Value& document, const std::string& pointer);

/**
 * Apply an RFC 7396 JSON Merge Patch and return a new JSON value.
 * Inputs are not mutated. Non-string patch object keys and cyclic or
 * over-depth values raise catchable runtime errors.
 */
Value jsonMergePatch(const Value& target, const Value& patch);

/**
 * Scan one JSON token starting at offset. Returns a map describing the token.
 * String, number, and literal tokens that reach the end without a delimiter are
 * marked "incomplete" so callers can append the next chunk and rescan.
 */
Value scanJSONToken(const std::string& source, size_t offset);

/**
 * Tokenize a complete JSON document into an array of token description maps.
 */
Value tokenizeJSON(const std::string& source);

/**
 * Stateful incremental JSON stream parser handles.
 */
int64_t jsonStreamCreate();
int64_t jsonStreamFree(int64_t handle);
int64_t jsonStreamReset(int64_t handle);
int64_t jsonStreamFeed(int64_t handle, const std::string& chunk);
int64_t jsonStreamFinish(int64_t handle);
int64_t jsonStreamStatus(int64_t handle);
int64_t jsonStreamTokenCount(int64_t handle);
std::string jsonStreamError(int64_t handle);
Value jsonStreamValue(int64_t handle);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_JSON_HPP
