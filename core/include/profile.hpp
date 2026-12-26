#ifndef NEVAARIZE_PROFILE_HPP
#define NEVAARIZE_PROFILE_HPP

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace nevaarize::profile {

extern std::atomic<bool> g_profileActive;

void start();
void stop();
void reset();
void registerJitSymbols(uintptr_t base, size_t size,
                        const std::vector<std::pair<std::string, uint64_t>>& offsets);
std::string toJson(const std::string& mode, int64_t wallNs, int64_t peakRssKb,
                   uint64_t codeBytes, uint64_t functionCount);
std::string toSvg(const std::string& mode, uint64_t samples);

} // namespace nevaarize::profile

#endif
