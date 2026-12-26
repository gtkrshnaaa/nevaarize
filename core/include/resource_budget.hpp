/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * ResourceBudget.hpp - Realtime smart dynamic resource limit snapshot.
 */

#ifndef NEVAARIZE_RESOURCE_BUDGET_HPP
#define NEVAARIZE_RESOURCE_BUDGET_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include "resource_probe.hpp"

namespace nevaarize {

struct ResourceBudgetStatus {
    size_t gcHeapBytes = 0;
    size_t httpMaxConnections = 0;
    size_t httpMaxBodyBytes = 0;
    size_t httpMaxResponseBytes = 0;
    size_t httpActiveBodyBytes = 0;
    size_t httpWorkers = 0;
    size_t asyncQueueLimit = 0;
    size_t bufferMaxBytes = 0;
    size_t bufferMaxTotalBytes = 0;
    size_t maxHandleLimit = 0;
    size_t harnessMaxLineBytes = 0;
    size_t harnessMaxJobs = 0;
    size_t orchestratorMaxJobs = 0;
    size_t workerMemoryBytes = 0;
    size_t cpuCount = 1;
    size_t memoryLimitBytes = 0;
    size_t memoryAvailableBytes = 0;
    size_t ownRssBytes = 0;
    double effectiveCpus = 1.0;
    double memoryPressure10 = 0.0;
    double cpuPressure10 = 0.0;
    ResourceSource source = ResourceSource::Unknown;
    bool smartEnabled = true;
    bool stale = false;
};

class ResourceBudget {
public:
    static ResourceBudget& instance();

    void refreshIfDue();
    void refreshNow();
    ResourceBudgetStatus status() const;

    size_t gcHeapBytes() const;
    size_t httpMaxConnections() const;
    size_t httpMaxBodyBytes() const;
    size_t httpMaxResponseBytes() const;
    size_t httpActiveBodyBytes() const;
    size_t httpWorkers() const;
    size_t asyncQueueLimit() const;
    size_t asyncQueueLimitCached() const {
        return asyncQueueLimit_.load(std::memory_order_acquire);
    }
    size_t bufferMaxBytes() const;
    size_t bufferMaxTotalBytes() const;
    size_t maxHandleLimit() const;
    size_t harnessMaxLineBytes() const;
    size_t harnessMaxJobs() const;
    size_t orchestratorMaxJobs() const;
    size_t workerMemoryBytes() const;
    size_t cpuCount() const;
    size_t memoryLimitBytes() const;
    size_t memoryAvailableBytes() const;
    size_t ownRssBytes() const;
    double effectiveCpus() const;
    double memoryPressure10() const;
    double cpuPressure10() const;
    ResourceSource source() const;
    bool smartEnabled() const;
    bool stale() const;

private:
    ResourceBudget();
    void refreshLocked(bool initial);
    size_t readSizeSlot(const std::atomic<size_t>& slot) const;
    ResourceProbeSnapshot lastValidProbe_{};
    bool haveLastProbe_ = false;

    mutable std::mutex refreshMutex_;
    std::atomic<uint64_t> nextRefreshMs_{0};
    std::atomic<size_t> gcHeapBytes_{0};
    std::atomic<size_t> httpMaxConnections_{1};
    std::atomic<size_t> httpMaxBodyBytes_{16 * 1024 * 1024};
    std::atomic<size_t> httpMaxResponseBytes_{16 * 1024 * 1024};
    std::atomic<size_t> httpActiveBodyBytes_{0};
    std::atomic<size_t> httpWorkers_{2};
    std::atomic<size_t> asyncQueueLimit_{0};
    std::atomic<size_t> bufferMaxBytes_{0};
    std::atomic<size_t> bufferMaxTotalBytes_{0};
    std::atomic<size_t> maxHandleLimit_{0};
    std::atomic<size_t> harnessMaxLineBytes_{0};
    std::atomic<size_t> harnessMaxJobs_{0};
    std::atomic<size_t> orchestratorMaxJobs_{64};
    std::atomic<size_t> workerMemoryBytes_{512ull * 1024 * 1024};
    std::atomic<size_t> cpuCount_{1};
    std::atomic<size_t> memoryLimitBytes_{0};
    std::atomic<size_t> memoryAvailableBytes_{0};
    std::atomic<size_t> ownRssBytes_{0};
    std::atomic<uint64_t> effectiveCpusMilli_{1000};
    std::atomic<uint64_t> memoryPressureMilli_{0};
    std::atomic<uint64_t> cpuPressureMilli_{0};
    std::atomic<int> source_{0};
    std::atomic<bool> smartEnabled_{true};
    std::atomic<bool> stale_{false};
    uint32_t consecutiveFailures_ = 0;
    bool initialized_ = false;
};

void logResourceBudgetIfEnabled();

} // namespace nevaarize

#endif // NEVAARIZE_RESOURCE_BUDGET_HPP
