#ifndef NEVAARIZE_LAZY_SOURCE_HPP
#define NEVAARIZE_LAZY_SOURCE_HPP

#include <string>
#include <vector>

namespace nevaarize {

struct LazyFunctionSpec {
    std::string name;
    std::vector<std::string> paramNames;
    bool isAsync = false;
    int32_t startLine = 1;
    std::string source;
};

struct LazySourceScanResult {
    bool ok = false;
    bool hasFunctions = false;
    std::string topLevelSource;
    std::vector<LazyFunctionSpec> functions;
};

LazySourceScanResult scanLazySource(const std::string& source);

} // namespace nevaarize

#endif
