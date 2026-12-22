#pragma once

#include <cstddef>
#include "state/FlowMeter.h"

class PreferenceHelper;
class StateHandler;
namespace telemetry { struct Snapshot; }

namespace diagnostics
{
struct Probe
{
    bool sampled;
    int status;
    int raw;
};

struct Health
{
    const char *firmware;
    const char *hardware;
    const char *machine;
    uint32_t uptimeSeconds;
    uint32_t boot;
    uint32_t freeHeap;
    uint32_t minimumHeap;
    int resetReason;
    uint32_t loopWorkUs;
    uint32_t maxLoopWorkUs;
    int16_t wifiRssi; // 0 when no association is available.
    bool storageStatsAvailable;
    size_t nvsUsed;
    size_t nvsFree;
    size_t nvsTotal;
    Probe probe;
    FlowMeter::Sample flow[2]; // Total pulses, sample time and last edge (milliseconds).
};

// Starts the clock and journal. Do not run the machine if the loop watchdog fails.
bool begin(PreferenceHelper &store);
void journalConditions(const telemetry::Snapshot &snapshot, int rawProbe);
// Sample from the machine task. Callers publish copies if another task needs them.
Health health(StateHandler &machine);
// How long one pass of the machine loop worked, without its fixed delay.
void recordLoopWork(uint32_t microseconds);
} // namespace diagnostics
