#ifndef NEVAARIZE_CRASH_REPORT_HPP
#define NEVAARIZE_CRASH_REPORT_HPP

#include <string>

namespace nevaarize::crash_report {

std::string redactText(const std::string& text);
bool enabled();
bool verbose();
std::string build(const std::string& errorText, const std::string& scriptPath,
                  const std::string& mode);
void emit(const std::string& errorText, const std::string& scriptPath,
          const std::string& mode);

} // namespace nevaarize::crash_report

#endif
