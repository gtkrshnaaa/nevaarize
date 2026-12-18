#ifndef NEVAARIZE_STDLIB_TIME_ISO_HPP
#define NEVAARIZE_STDLIB_TIME_ISO_HPP

#include <cstdint>
#include <string>

namespace nevaarize {
namespace stdlib {

// Parses strict RFC 3339 UTC timestamps with optional fractional seconds and
// numeric offsets. Returns epoch milliseconds UTC or -1 for invalid input.
int64_t parseIso8601UtcMillis(const std::string& text);

// Formats epoch milliseconds UTC as YYYY-MM-DDTHH:MM:SS.mmmZ.
// Returns an empty string when the timestamp is outside 1970..9999.
std::string formatIso8601UtcMillis(int64_t epochMs);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_TIME_ISO_HPP
