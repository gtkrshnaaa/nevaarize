#ifndef NEVAARIZE_FORMATTER_HPP
#define NEVAARIZE_FORMATTER_HPP

#include <string>
#include <vector>

namespace nevaarize {
namespace formatter {

bool formatSource(const std::string& input, std::string& output, std::string& error);
int runCli(const std::vector<std::string>& args, const char* program);

} // namespace formatter
} // namespace nevaarize

#endif // NEVAARIZE_FORMATTER_HPP
