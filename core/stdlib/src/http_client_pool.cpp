#include "http_client_pool.hpp"

#include <poll.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

struct PooledConnection {
    int fd = -1;
    std::string key;
    int64_t idleSinceMs = 0;
    size_t requests = 0;
};

bool socketIdleHealthy(int fd) {
    if (fd < 0) return false;
    pollfd descriptor{};
    descriptor.fd = fd;
    descriptor.events = POLLIN;
    int ready = ::poll(&descriptor, 1, 0);
    if (ready <= 0) return ready == 0;
    return false;
}

struct PoolState {
    std::vector<PooledConnection> entries;

    ~PoolState() {
        for (const PooledConnection& entry : entries) {
            if (entry.fd >= 0) ::close(entry.fd);
        }
    }
};

PoolState& poolState() {
    thread_local PoolState state;
    return state;
}

} // namespace

bool httpClientPoolTake(const std::string& key, int64_t nowMs, int64_t idleTimeoutMs,
                        int& fd, size_t& requests) {
    auto& entries = poolState().entries;
    size_t index = 0;
    while (index < entries.size()) {
        PooledConnection& entry = entries[index];
        bool expired = idleTimeoutMs > 0 && nowMs - entry.idleSinceMs >= idleTimeoutMs;
        if (expired) {
            if (entry.fd >= 0) ::close(entry.fd);
            entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(index));
            continue;
        }
        if (entry.key != key) {
            ++index;
            continue;
        }
        int candidate = entry.fd;
        size_t count = entry.requests;
        entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(index));
        if (socketIdleHealthy(candidate)) {
            fd = candidate;
            requests = count;
            return true;
        }
        if (candidate >= 0) ::close(candidate);
    }
    return false;
}

void httpClientPoolPut(const std::string& key, int fd, size_t requests,
                       int64_t nowMs, size_t maxIdle) {
    if (fd < 0) return;
    if (maxIdle == 0) {
        ::close(fd);
        return;
    }
    auto& entries = poolState().entries;
    while (entries.size() >= maxIdle) {
        ::close(entries.front().fd);
        entries.erase(entries.begin());
    }
    PooledConnection entry;
    entry.fd = fd;
    entry.key = key;
    entry.idleSinceMs = nowMs;
    entry.requests = requests;
    entries.push_back(std::move(entry));
}

} // namespace stdlib
} // namespace nevaarize
