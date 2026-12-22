#ifndef NEVAARIZE_SHARDED_MUTEX_HPP
#define NEVAARIZE_SHARDED_MUTEX_HPP

#include <array>
#include <cstdint>
#include <mutex>

namespace nevaarize {

// Fixed-width striped mutex set keyed by handle or pointer hash. Keeps
// independent handle operations from serializing on one global lock.
class ShardedMutex {
public:
    static constexpr size_t STRIPE_COUNT = 64;

    std::mutex& forKey(uint64_t key) {
        uint64_t mixed = key * 0x9E3779B97F4A7C15ULL;
        mixed ^= mixed >> 29;
        return stripes[static_cast<size_t>(mixed) & (STRIPE_COUNT - 1)];
    }

private:
    std::array<std::mutex, STRIPE_COUNT> stripes;
};

} // namespace nevaarize

#endif // NEVAARIZE_SHARDED_MUTEX_HPP
