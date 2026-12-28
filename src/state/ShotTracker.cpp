#include "state/ShotTracker.h"

#include <algorithm>

ShotTracker::ShotTracker(ShotHistory &history, usage::Counters &counters, int groupNumber)
    : history(history), counters(counters), groupNumber(groupNumber) {}

void ShotTracker::valveOpened(FlowMeter::Sample flow)
{
    // Exclude pulses during tare.
    baseline = flow;
    latest = flow;
}

void ShotTracker::beginShot(const shots::Record &details, int16_t weight)
{
    shot = details;
    shot->group = uint8_t(groupNumber);
    shot->id = history.startShot();
    live.begin(shot->id, weight);
}

void ShotTracker::sample(FlowMeter::Sample flow, int16_t weight, bool closing)
{
    counters.groupWear(groupNumber, flow.at - latest.at, flow.count - latest.count);
    latest = flow;
    if (shot)
        live.sample({flow.at - baseline.at, flow.count - baseline.count, weight}, closing);
}

void ShotTracker::finishShot(const Ending &ending, uint32_t elapsed, int16_t weight, bool awaitingWeight)
{
    if (!ending.programmingEntry)
        counters.extraction(groupNumber, shot->button, ending.interrupted, elapsed);
    if (elapsed >= shots::minimumMs)
    {
        shot->durationTenths = uint16_t(std::min<uint32_t>(elapsed / 100, UINT16_MAX));
        shot->pulses = uint16_t(std::min<uint32_t>(latest.count - baseline.count, UINT16_MAX));
        shot->outcome = uint8_t(ending.outcome);
        if (byWeight()) shot->weight = weight;
        history.submit(*shot, awaitingWeight, latest.at);
    }
    shot.reset();
}

bool ShotTracker::recording() const { return shot.has_value(); }
bool ShotTracker::byWeight() const { return shot->flags & shots::ByWeight; }
const FlowMeter::Sample &ShotTracker::opening() const { return baseline; }
const shots::LiveShot &ShotTracker::liveShot() const { return live; }
