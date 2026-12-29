#ifndef NEVAARIZE_REGEX_ENGINE_HPP
#define NEVAARIZE_REGEX_ENGINE_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

struct RegexResult {
    bool ok = false;
    bool matched = false;
    size_t start = 0;
    size_t end = 0;
    std::string error;
};

bool regexValidatePattern(const std::string& pattern, std::string& error);
RegexResult regexSearch(const std::string& pattern, const std::string& text,
                        int64_t maxSteps = 500000);
RegexResult regexFullMatch(const std::string& pattern, const std::string& text,
                           int64_t maxSteps = 500000);
bool regexReplaceAll(const std::string& pattern, const std::string& text,
                     const std::string& replacement, std::string& output,
                     std::string& error, int64_t maxSteps = 500000);
bool regexFindAll(const std::string& pattern, const std::string& text,
                  std::vector<std::string>& matches, std::string& error,
                  int64_t maxSteps = 500000);
bool regexSplit(const std::string& pattern, const std::string& text,
                std::vector<std::string>& parts, std::string& error,
                int64_t maxSteps = 500000);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_REGEX_ENGINE_HPP
