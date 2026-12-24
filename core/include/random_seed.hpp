#ifndef NEVAARIZE_RANDOM_SEED_HPP
#define NEVAARIZE_RANDOM_SEED_HPP

#include <atomic>
#include <chrono>
#include <cstdint>
#include <unistd.h>

namespace nevaarize {

inline uint32_t randomSeed() {
    static std::atomic<uint64_t> counter{0x9e3779b97f4a7c15ULL};
    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    uint64_t mix = static_cast<uint64_t>(now);
    mix ^= static_cast<uint64_t>(::getpid()) << 32;
    mix ^= reinterpret_cast<uintptr_t>(&counter);
    mix ^= counter.fetch_add(0x9e3779b97f4a7c15ULL, std::memory_order_relaxed);
    mix ^= mix >> 30;
    mix *= 0xbf58476d1ce4e5b9ULL;
    mix ^= mix >> 27;
    mix *= 0x94d049bb133111ebULL;
    mix ^= mix >> 31;
    return static_cast<uint32_t>(mix ^ (mix >> 32));
}

} // namespace nevaarize

#endif
