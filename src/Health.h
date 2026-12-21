#pragma once

#include <cstddef>
#include "state/FlowMeter.h"

namespace diagnostics
{
struct Probe
{
    bool sampled;
    int status, raw;
};

struct Health
{
    const char *firmware, *hardware, *machine;
    uint32_t uptimeSeconds, boot, freeHeap, minimumHeap;
    int resetReason;
    uint32_t loopWorkUs, maxLoopWorkUs;
    int16_t wifiRssi; // 0 when no association is available.
    bool storageStatsAvailable;
    size_t nvsUsed, nvsFree, nvsTotal;
    Probe probe;
    FlowMeter::Sample flow[2]; // Total pulses, sample time and last edge (milliseconds).
};

// Sample from the machine task. Callers publish copies if another task needs them.
Health health();
} // namespace diagnostics
