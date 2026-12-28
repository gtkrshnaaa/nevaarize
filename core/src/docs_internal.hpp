#ifndef NEVAARIZE_DOCS_INTERNAL_HPP
#define NEVAARIZE_DOCS_INTERNAL_HPP

#include <span>
#include <string_view>

namespace nevaarize::docs::detail {

std::string_view overview();
std::string_view gettingStarted();
std::string_view cli();
std::string_view language();
std::string_view types();
std::string_view stdlib();
std::string_view security();
std::string_view environment();
std::string_view testing();
std::string_view internals();
std::string_view aot();
std::string_view development();
std::string_view examples();
std::string_view troubleshooting();

struct ModuleDoc {
    std::string_view name;
    std::string_view summary;
    std::string_view content;
};

std::span<const ModuleDoc> modules();

} // namespace nevaarize::docs::detail

#endif // NEVAARIZE_DOCS_INTERNAL_HPP
