/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * ResourceBudget.cpp - Realtime smart dynamic resource limit derivation.
 */

#include "resource_budget.hpp"
#include <cerrno>
#include "numeric_text.hpp"
#include "resource_env.hpp"
#include "code_layout.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <unistd.h>

namespace nevaarize {

namespace {

constexpr size_t kKiB = 1024ull;
constexpr size_t kMiB = 1024ull * 1024ull;
constexpr size_t kGiB = 1024ull * 1024ull * 1024ull;

uint64_t steadyNowMs() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

size_t percentOf(size_t value, unsigned percent) {
    if (value == 0 || percent == 0) return 0;
    if (percent >= 100) return value;
    size_t quotient = value / 100;
    size_t remainder = value % 100;
    if (quotient > static_cast<size_t>(-1) / percent) return static_cast<size_t>(-1);
    return quotient * percent + (remainder * percent) / 100;
}

size_t clampSize(size_t value, size_t low, size_t high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

size_t addSaturating(size_t a, size_t b) {
    if (a > static_cast<size_t>(-1) - b) return static_cast<size_t>(-1);
    return a + b;
}

unsigned pressurePercent(double pressure10) {
    if (pressure10 >= 75.0) return 50;
    if (pressure10 >= 50.0) return 70;
    if (pressure10 >= 25.0) return 85;
    return 100;
}

bool smartLimitsEnabled() {
    const char* raw = std::getenv("NEVAARIZE_SMART_LIMITS");
    if (!raw || !*raw) return true;
    return raw[0] != '0';
}

uint64_t refreshIntervalMs() {
    const char* raw = std::getenv("NEVAARIZE_RESOURCE_REFRESH_MS");
    if (!raw || !*raw) return 500;
    uint64_t parsed = 0;
    if (!nevaarize::parseUnsignedDecimal(raw, parsed)) return 500;
    if (parsed < 10) parsed = 10;
    if (parsed > 60000) parsed = 60000;
    return parsed;
}

size_t envOverride(const char* name, size_t fallback, bool& overridden) {
    SizeEnvValue parsed = inspectSizeEnv(name);
    if (parsed.present && parsed.valid) {
        overridden = true;
        return parsed.value;
    }
    overridden = false;
    return fallback;
}

size_t legacyCpuCount(const ResourceProbeSnapshot& probe) {
    double cpus = probe.effectiveCpus;
    if (!(cpus >= 1.0)) cpus = 1.0;
    return static_cast<size_t>(cpus);
}

size_t smartCpuCount(const ResourceProbeSnapshot& probe, unsigned cpuPressureFactor) {
    double cpus = probe.effectiveCpus * 0.92 * (static_cast<double>(cpuPressureFactor) / 100.0);
    if (cpus < 1.0) cpus = 1.0;
    size_t count = static_cast<size_t>(cpus);
    return count < 1 ? 1 : count;
}

} // namespace

ResourceBudget& ResourceBudget::instance() {
    static ResourceBudget budget;
    return budget;
}

ResourceBudget::ResourceBudget() {
    refreshLocked(true);
}

void ResourceBudget::refreshIfDue() {
    uint64_t now = steadyNowMs();
    if (now < nextRefreshMs_.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> lock(refreshMutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    now = steadyNowMs();
    if (now < nextRefreshMs_.load(std::memory_order_acquire)) return;
    refreshLocked(false);
}

void ResourceBudget::refreshNow() {
    std::lock_guard<std::mutex> lock(refreshMutex_);
    refreshLocked(false);
}

void ResourceBudget::refreshLocked(bool initial) {
    const uint64_t now = steadyNowMs();
    nextRefreshMs_.store(now + refreshIntervalMs(), std::memory_order_release);

    ResourceProbeSnapshot probe;
    try {
        probe = probeResourceEnvironment();
    } catch (...) {
        probe = ResourceProbeSnapshot{};
    }
    bool smart = smartLimitsEnabled();
    if (!probe.valid) {
        ++consecutiveFailures_;
        stale_.store(true, std::memory_order_release);
        if (initialized_) {
            if (!haveLastProbe_ || consecutiveFailures_ < 100) return;
            probe = lastValidProbe_;
            probe.valid = true;
            probe.memoryAvailableBytes = percentOf(probe.memoryAvailableBytes, 50);
            probe.memoryPressure10 = std::max(probe.memoryPressure10, 75.0);
            probe.cpuPressure10 = std::max(probe.cpuPressure10, 75.0);
        }
    } else {
        consecutiveFailures_ = 0;
        stale_.store(false, std::memory_order_release);
        lastValidProbe_ = probe;
        haveLastProbe_ = true;
    }

    const size_t memoryHeadroom = probe.memoryAvailableBytes;
    const size_t availableForProcess = addSaturating(memoryHeadroom, probe.ownRssBytes);
    const size_t usableBase = percentOf(availableForProcess, 80);
    const unsigned memoryPressureFactor = pressurePercent(probe.memoryPressure10);
    const unsigned cpuPressureFactor = pressurePercent(probe.cpuPressure10);
    const size_t usable = percentOf(usableBase, memoryPressureFactor);

    const size_t legacyGc = probe.hasCgroupMemory ? probe.memoryLimitBytes : 0;
    const size_t legacyCpu = legacyCpuCount(probe);
    const size_t smartCpu = smartCpuCount(probe, cpuPressureFactor);

    const size_t gcSmart = std::max<size_t>(32 * kMiB, percentOf(usable, 90));
    const size_t bodySmart = clampSize(usable / 128, 1 * kMiB, 16 * kMiB);
    const size_t activeBodySmart = clampSize(usable / 4, 1 * kMiB, 512 * kMiB);
    const size_t connectionsSmart = clampSize(
        std::min(usable / (64 * kKiB), smartCpu * 256), 64, 16384);
    const size_t stackWorkers = std::max<size_t>(2, usable / (8 * kMiB));
    const size_t workersSmart = clampSize(smartCpu, 2, std::min<size_t>(32, stackWorkers));
    const size_t queueSmart = clampSize(usable / (256 * kKiB), 64, 4096);
    const size_t bufferTotalSmart = clampSize(usable / 4, 8 * kMiB, 512 * kMiB);
    const size_t bufferMaxSmart = bufferTotalSmart;
    const size_t handlesSmart = clampSize(usable / (64 * kKiB), 1024, 65536);
    const size_t harnessLineSmart = clampSize(usable / 32, 64 * kKiB, 16 * kMiB);
    const size_t harnessJobsSmart = clampSize(smartCpu * 4, 8, 256);
    const size_t orchestratorJobsSmart = clampSize(smartCpu * 8, 8, 256);
    const size_t workerMemorySmart = clampSize(usable / 4, 64 * kMiB, 4 * kGiB);

    bool overrideFlag = false;
    size_t targetGc = envOverride("NEVAARIZE_MAX_MEMORY_BYTES",
        smart && probe.valid ? gcSmart : legacyGc, overrideFlag);
    bool overrideGc = overrideFlag;
    targetGc = overrideFlag ? targetGc : (smart && probe.valid ? gcSmart : legacyGc);

    size_t targetConnections = envOverride("NEVAARIZE_HTTP_MAX_CONNECTIONS",
        smart && probe.valid ? connectionsSmart : 1024, overrideFlag);
    bool overrideConnections = overrideFlag;
    targetConnections = overrideFlag ? targetConnections
        : (smart && probe.valid ? connectionsSmart : 1024);

    size_t targetBody = envOverride("NEVAARIZE_HTTP_MAX_BODY_BYTES",
        smart && probe.valid ? bodySmart : 16 * kMiB, overrideFlag);
    bool overrideBody = overrideFlag;
    targetBody = overrideFlag ? targetBody : (smart && probe.valid ? bodySmart : 16 * kMiB);

    size_t targetResponse = envOverride("NEVAARIZE_HTTP_MAX_RESPONSE_BYTES",
        smart && probe.valid ? bodySmart : 16 * kMiB, overrideFlag);
    bool overrideResponse = overrideFlag;
    targetResponse = overrideFlag ? targetResponse
        : (smart && probe.valid ? bodySmart : 16 * kMiB);

    size_t targetActiveBody = envOverride("NEVAARIZE_HTTP_ACTIVE_BODY_BUDGET",
        smart && probe.valid ? activeBodySmart : 0, overrideFlag);
    bool overrideActiveBody = overrideFlag;
    targetActiveBody = overrideFlag ? targetActiveBody
        : (smart && probe.valid ? activeBodySmart : 0);

    size_t targetWorkers = envOverride("NEVAARIZE_HTTP_WORKERS",
        smart && probe.valid ? workersSmart : clampSize(legacyCpu, 2, 8), overrideFlag);
    bool overrideWorkers = overrideFlag && targetWorkers != 0;
    if (!overrideWorkers) {
        targetWorkers = smart && probe.valid ? workersSmart : clampSize(legacyCpu, 2, 8);
    }

    size_t targetQueue = envOverride("NEVAARIZE_MAX_ASYNC_QUEUE",
        smart && probe.valid ? queueSmart : 0, overrideFlag);
    bool overrideQueue = overrideFlag;
    targetQueue = overrideFlag ? targetQueue : (smart && probe.valid ? queueSmart : 0);

    size_t targetBufferTotal = envOverride("NEVAARIZE_BUFFER_MAX_TOTAL_BYTES",
        smart && probe.valid ? bufferTotalSmart : 0, overrideFlag);
    bool overrideBufferTotal = overrideFlag;
    targetBufferTotal = overrideFlag ? targetBufferTotal
        : (smart && probe.valid ? bufferTotalSmart : 0);

    size_t targetBufferMax = envOverride("NEVAARIZE_BUFFER_MAX_BYTES",
        smart && probe.valid ? bufferMaxSmart : 0, overrideFlag);
    bool overrideBufferMax = overrideFlag;
    targetBufferMax = overrideFlag ? targetBufferMax
        : (smart && probe.valid ? bufferMaxSmart : 0);

    size_t targetHandles = envOverride("NEVAARIZE_MAX_HANDLES",
        smart && probe.valid ? handlesSmart : 0, overrideFlag);
    bool overrideHandles = overrideFlag;
    targetHandles = overrideFlag ? targetHandles : (smart && probe.valid ? handlesSmart : 0);

    size_t targetHarnessLine = envOverride("NEVAARIZE_HARNESS_MAX_LINE_BYTES",
        smart && probe.valid ? harnessLineSmart : 0, overrideFlag);
    bool overrideHarnessLine = overrideFlag;
    targetHarnessLine = overrideFlag ? targetHarnessLine
        : (smart && probe.valid ? harnessLineSmart : 0);

    size_t targetHarnessJobs = envOverride("NEVAARIZE_HARNESS_MAX_JOBS",
        smart && probe.valid ? harnessJobsSmart : 0, overrideFlag);
    bool overrideHarnessJobs = overrideFlag;
    targetHarnessJobs = overrideFlag ? targetHarnessJobs
        : (smart && probe.valid ? harnessJobsSmart : 0);

    size_t targetOrchestratorJobs = envOverride("NEVAARIZE_ORCHESTRATOR_MAX_JOBS",
        smart && probe.valid ? orchestratorJobsSmart : 64, overrideFlag);
    bool overrideOrchestratorJobs = overrideFlag;
    targetOrchestratorJobs = overrideFlag ? targetOrchestratorJobs
        : (smart && probe.valid ? orchestratorJobsSmart : 64);

    size_t targetWorkerMemory = envOverride("NEVAARIZE_WORKER_MEMORY_BYTES",
        smart && probe.valid ? workerMemorySmart : 512 * kMiB, overrideFlag);
    bool overrideWorkerMemory = overrideFlag;
    targetWorkerMemory = overrideFlag ? targetWorkerMemory
        : (smart && probe.valid ? workerMemorySmart : 512 * kMiB);

    const size_t targetCpu = smart && probe.valid ? smartCpu : legacyCpu;

    auto publish = [&](std::atomic<size_t>& slot, size_t target, bool overridden) {
        bool immediate = initial || overridden || !smart || !probe.valid;
        size_t old = slot.load(std::memory_order_relaxed);
        size_t next = target;
        if (!immediate && target > old) {
            if (old == 0) {
                next = target;
            } else {
                next = old + (target - old + 1) / 2;
                if (next > target) next = target;
            }
        }
        slot.store(next, std::memory_order_release);
    };

    publish(gcHeapBytes_, targetGc, overrideGc);
    publish(httpMaxConnections_, targetConnections, overrideConnections);
    publish(httpMaxBodyBytes_, targetBody, overrideBody);
    publish(httpMaxResponseBytes_, targetResponse, overrideResponse);
    publish(httpActiveBodyBytes_, targetActiveBody, overrideActiveBody);
    publish(httpWorkers_, targetWorkers, overrideWorkers);
    publish(asyncQueueLimit_, targetQueue, overrideQueue);
    publish(bufferMaxBytes_, targetBufferMax, overrideBufferMax);
    publish(bufferMaxTotalBytes_, targetBufferTotal, overrideBufferTotal);
    publish(maxHandleLimit_, targetHandles, overrideHandles);
    publish(harnessMaxLineBytes_, targetHarnessLine, overrideHarnessLine);
    publish(harnessMaxJobs_, targetHarnessJobs, overrideHarnessJobs);
    publish(orchestratorMaxJobs_, targetOrchestratorJobs, overrideOrchestratorJobs);
    publish(workerMemoryBytes_, targetWorkerMemory, overrideWorkerMemory);
    publish(cpuCount_, targetCpu, false);

    memoryLimitBytes_.store(probe.memoryLimitBytes, std::memory_order_release);
    memoryAvailableBytes_.store(probe.memoryAvailableBytes, std::memory_order_release);
    ownRssBytes_.store(probe.ownRssBytes, std::memory_order_release);
    effectiveCpusMilli_.store(
        static_cast<uint64_t>(std::max(0.0, probe.effectiveCpus) * 1000.0),
        std::memory_order_release);
    memoryPressureMilli_.store(
        static_cast<uint64_t>(std::max(0.0, probe.memoryPressure10) * 1000.0),
        std::memory_order_release);
    cpuPressureMilli_.store(
        static_cast<uint64_t>(std::max(0.0, probe.cpuPressure10) * 1000.0),
        std::memory_order_release);
    ResourceSource source = ResourceSource::Unknown;
    if (probe.memorySource != ResourceSource::Unknown) source = probe.memorySource;
    else if (probe.cpuSource != ResourceSource::Unknown) source = probe.cpuSource;
    source_.store(static_cast<int>(source), std::memory_order_release);
    smartEnabled_.store(smart && probe.valid, std::memory_order_release);

    initialized_ = true;
}

size_t ResourceBudget::readSizeSlot(const std::atomic<size_t>& slot) const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    return slot.load(std::memory_order_acquire);
}

#define NVA_BUDGET_GETTER(Name, Slot) \
size_t ResourceBudget::Name() const { return readSizeSlot(Slot); }

NVA_BUDGET_GETTER(gcHeapBytes, gcHeapBytes_)
NVA_BUDGET_GETTER(httpMaxConnections, httpMaxConnections_)
NVA_BUDGET_GETTER(httpMaxBodyBytes, httpMaxBodyBytes_)
NVA_BUDGET_GETTER(httpMaxResponseBytes, httpMaxResponseBytes_)
NVA_BUDGET_GETTER(httpActiveBodyBytes, httpActiveBodyBytes_)
NVA_BUDGET_GETTER(httpWorkers, httpWorkers_)
NVA_BUDGET_GETTER(asyncQueueLimit, asyncQueueLimit_)
NVA_BUDGET_GETTER(bufferMaxBytes, bufferMaxBytes_)
NVA_BUDGET_GETTER(bufferMaxTotalBytes, bufferMaxTotalBytes_)
NVA_BUDGET_GETTER(maxHandleLimit, maxHandleLimit_)
NVA_BUDGET_GETTER(harnessMaxLineBytes, harnessMaxLineBytes_)
NVA_BUDGET_GETTER(harnessMaxJobs, harnessMaxJobs_)
NVA_BUDGET_GETTER(orchestratorMaxJobs, orchestratorMaxJobs_)
NVA_BUDGET_GETTER(workerMemoryBytes, workerMemoryBytes_)
NVA_BUDGET_GETTER(cpuCount, cpuCount_)
NVA_BUDGET_GETTER(memoryLimitBytes, memoryLimitBytes_)
NVA_BUDGET_GETTER(memoryAvailableBytes, memoryAvailableBytes_)
NVA_BUDGET_GETTER(ownRssBytes, ownRssBytes_)

#undef NVA_BUDGET_GETTER

ResourceBudgetStatus ResourceBudget::status() const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    ResourceBudgetStatus result;
    result.gcHeapBytes = gcHeapBytes_.load(std::memory_order_acquire);
    result.httpMaxConnections = httpMaxConnections_.load(std::memory_order_acquire);
    result.httpMaxBodyBytes = httpMaxBodyBytes_.load(std::memory_order_acquire);
    result.httpMaxResponseBytes = httpMaxResponseBytes_.load(std::memory_order_acquire);
    result.httpActiveBodyBytes = httpActiveBodyBytes_.load(std::memory_order_acquire);
    result.httpWorkers = httpWorkers_.load(std::memory_order_acquire);
    result.asyncQueueLimit = asyncQueueLimit_.load(std::memory_order_acquire);
    result.bufferMaxBytes = bufferMaxBytes_.load(std::memory_order_acquire);
    result.bufferMaxTotalBytes = bufferMaxTotalBytes_.load(std::memory_order_acquire);
    result.maxHandleLimit = maxHandleLimit_.load(std::memory_order_acquire);
    result.harnessMaxLineBytes = harnessMaxLineBytes_.load(std::memory_order_acquire);
    result.harnessMaxJobs = harnessMaxJobs_.load(std::memory_order_acquire);
    result.orchestratorMaxJobs = orchestratorMaxJobs_.load(std::memory_order_acquire);
    result.workerMemoryBytes = workerMemoryBytes_.load(std::memory_order_acquire);
    result.cpuCount = cpuCount_.load(std::memory_order_acquire);
    result.memoryLimitBytes = memoryLimitBytes_.load(std::memory_order_acquire);
    result.memoryAvailableBytes = memoryAvailableBytes_.load(std::memory_order_acquire);
    result.ownRssBytes = ownRssBytes_.load(std::memory_order_acquire);
    result.effectiveCpus = static_cast<double>(effectiveCpusMilli_.load(std::memory_order_acquire)) / 1000.0;
    result.memoryPressure10 = static_cast<double>(memoryPressureMilli_.load(std::memory_order_acquire)) / 1000.0;
    result.cpuPressure10 = static_cast<double>(cpuPressureMilli_.load(std::memory_order_acquire)) / 1000.0;
    result.source = static_cast<ResourceSource>(source_.load(std::memory_order_acquire));
    result.smartEnabled = smartEnabled_.load(std::memory_order_acquire);
    result.stale = stale_.load(std::memory_order_acquire);
    return result;
}

double ResourceBudget::effectiveCpus() const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    return static_cast<double>(effectiveCpusMilli_.load(std::memory_order_acquire)) / 1000.0;
}

double ResourceBudget::memoryPressure10() const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    return static_cast<double>(memoryPressureMilli_.load(std::memory_order_acquire)) / 1000.0;
}

double ResourceBudget::cpuPressure10() const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    return static_cast<double>(cpuPressureMilli_.load(std::memory_order_acquire)) / 1000.0;
}

ResourceSource ResourceBudget::source() const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    return static_cast<ResourceSource>(source_.load(std::memory_order_acquire));
}

bool ResourceBudget::smartEnabled() const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    return smartEnabled_.load(std::memory_order_acquire);
}

bool ResourceBudget::stale() const {
    const_cast<ResourceBudget*>(this)->refreshIfDue();
    return stale_.load(std::memory_order_acquire);
}

NEVAARIZE_HOT_CODE void logResourceBudgetIfEnabled() {
    const char* raw = std::getenv("NEVAARIZE_RESOURCE_LOG");
    if (!raw || !*raw || raw[0] == '0') return;
    ResourceBudgetStatus status = ResourceBudget::instance().status();
    const char* source = "unknown";
    switch (status.source) {
        case ResourceSource::Host: source = "host"; break;
        case ResourceSource::CgroupV2: source = "cgroup_v2"; break;
        case ResourceSource::CgroupV1: source = "cgroup_v1"; break;
        default: break;
    }
    std::string line = "[resource] source=";
    line += source;
    line += " smart=" + nevaarize::formatInt64Decimal(status.smartEnabled ? 1 : 0);
    line += " stale=" + nevaarize::formatInt64Decimal(status.stale ? 1 : 0);
    line += " memoryLimit=" + nevaarize::formatUint64Decimal(status.memoryLimitBytes);
    line += " memoryAvailable=" + nevaarize::formatUint64Decimal(status.memoryAvailableBytes);
    line += " ownRss=" + nevaarize::formatUint64Decimal(status.ownRssBytes);
    line += " gc=" + nevaarize::formatUint64Decimal(status.gcHeapBytes);
    line += " connections=" + nevaarize::formatUint64Decimal(status.httpMaxConnections);
    line += " body=" + nevaarize::formatUint64Decimal(status.httpMaxBodyBytes);
    line += " activeBody=" + nevaarize::formatUint64Decimal(status.httpActiveBodyBytes);
    line += " workers=" + nevaarize::formatUint64Decimal(status.httpWorkers);
    line += " queue=" + nevaarize::formatUint64Decimal(status.asyncQueueLimit);
    line += " bufferMax=" + nevaarize::formatUint64Decimal(status.bufferMaxBytes);
    line += " bufferTotal=" + nevaarize::formatUint64Decimal(status.bufferMaxTotalBytes);
    line += " handles=" + nevaarize::formatUint64Decimal(status.maxHandleLimit);
    line += " memoryPressure10=" + nevaarize::formatDoubleFixedDecimal(status.memoryPressure10, 2);
    line += " cpuPressure10=" + nevaarize::formatDoubleFixedDecimal(status.cpuPressure10, 2);
    line += "\n";
    size_t offset = 0;
    while (offset < line.size()) {
        ssize_t written = ::write(2, line.data() + offset, line.size() - offset);
        if (written > 0) offset += static_cast<size_t>(written);
        else if (written < 0 && errno == EINTR) continue;
        else break;
    }
}
} // namespace nevaarize
