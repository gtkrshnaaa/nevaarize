/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * ResourceProbe.hpp - Linux cgroup and host resource metric snapshot.
 */

#ifndef NEVAARIZE_RESOURCE_PROBE_HPP
#define NEVAARIZE_RESOURCE_PROBE_HPP

#include <cstddef>
#include <cstdint>

namespace nevaarize {

enum class ResourceSource : int {
    Unknown = 0,
    Host = 1,
    CgroupV2 = 2,
    CgroupV1 = 3,
};

struct ResourceProbeSnapshot {
    bool valid = false;
    bool hasCgroupMemory = false;
    bool hasCgroupCpu = false;
    bool hasHostMemory = false;
    bool hasPressure = false;
    ResourceSource memorySource = ResourceSource::Unknown;
    ResourceSource cpuSource = ResourceSource::Unknown;

    size_t memoryLimitBytes = 0;
    size_t memoryUsedBytes = 0;
    size_t memoryAvailableBytes = 0;
    size_t hostMemTotalBytes = 0;
    size_t hostMemAvailableBytes = 0;
    size_t ownRssBytes = 0;

    double cpuQuotaCpus = 0.0;
    size_t cpuAffinityCpus = 0;
    double effectiveCpus = 1.0;

    double memoryPressure10 = 0.0;
    double cpuPressure10 = 0.0;
};

ResourceProbeSnapshot probeResourceEnvironment();

} // namespace nevaarize

#endif // NEVAARIZE_RESOURCE_PROBE_HPP
