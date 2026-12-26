#ifndef NEVAARIZE_STDLIB_WAL_STORE_HPP
#define NEVAARIZE_STDLIB_WAL_STORE_HPP

#include <cstdint>
#include <string>

namespace nevaarize {
namespace stdlib {

class WalStoreRuntime {
public:
    static WalStoreRuntime& instance();
    int64_t open(const std::string& rootDir);
    int64_t close(int64_t handle);
    int64_t sync(int64_t handle);
    int64_t compact(int64_t handle);
    std::string stats(int64_t handle);

    int64_t cacheSet(int64_t handle, const std::string& key, const std::string& value,
                     int64_t ttlMs);
    std::string cacheGet(int64_t handle, const std::string& key);
    int64_t cacheDelete(int64_t handle, const std::string& key);

    int64_t sessionSet(int64_t handle, const std::string& key, const std::string& value);
    std::string sessionGet(int64_t handle, const std::string& key);
    int64_t sessionDelete(int64_t handle, const std::string& key);

    int64_t queuePush(int64_t handle, const std::string& queue, const std::string& payload);
    std::string queueClaim(int64_t handle, const std::string& queue, int64_t visibilityMs);
    int64_t queueLastClaimId(int64_t handle);
    int64_t queueAck(int64_t handle, int64_t id);
    int64_t queueNack(int64_t handle, int64_t id);

    std::string lastError();

    bool fuzzValidateLog(const std::string& data);

private:
    WalStoreRuntime();
    struct Impl;
    Impl* impl_;
};

} // namespace stdlib
} // namespace nevaarize

#endif
