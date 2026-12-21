#pragma once

#include <stdint.h>
#include "ble/Shots.h"
#include "ble/Telemetry.h"

#include "input/ButtonEvents.h"
#include "state/FlowMeter.h"
#include "state/LiveShot.h"
#include "state/State.h"
#include "storage/ShotHistory.h"
#include "storage/UsageCounters.h"
#include "storage/VolumetricsHelper.h"

class GroupHeadStateHandler
{
    VolumetricsHelper &volumetricsHelper;
    ShotHistory &history;
    usage::Counters &counters;
    const GroupHeadButtonEvent &event;
    using Phase = GroupState::Phase;
    GroupState &group;
    Programming &programming;
    const ProgrammingTarget ownTarget;

    uint32_t target = 0; // Pulses or milliseconds, latched when the valve is requested.
    bool timed = false; // Keep the unit until the closing frame has been recorded.
    uint64_t valveOpenedAt = 0; // Full-width milliseconds at the applied valve opening.
    uint64_t settledPourMs = 0; // Applied interval, excluding tare and settlement.
    FlowMeter::Sample baseline{};
    FlowMeter::Sample wearSample{};

    int groupNumber;

    cleaning::Settings washSettings{};
    uint8_t washCycle = 0;
    uint32_t washSampledAt = 0;
    uint32_t washRemainingMs = 0;

    // The operation's shot record, from the first time water flows until the operation ends.
    shots::Record shot{};
    shots::LiveShot live;
    shots::Outcome outcome = shots::Outcome::Stopped;
    bool recording = false;
    bool programmingEntry = false;
    bool interrupted = false;

public:
    GroupHeadStateHandler(GroupState &group, const GroupHeadButtonEvent &event, VolumetricsHelper &volumetricsHelper,
                          ShotHistory &history, usage::Counters &counters, int groupNumber);

    struct Input { FlowMeter::Sample flow; bool requiresScale; };
    Input sample() const;
    void handleState(Input input, uint32_t now);
    void outputsApplied(bool otherGroupOpen = false);
    void saveCompleted();
    telemetry::Group snapshot() const;
    const shots::LiveShot &liveShot() const;

    FlowMeter meter;

    void stop();
    // Stops on a safety interlock; the shot record says it was aborted.
    void abort();

private:
    int16_t liveWeight(const ScaleControl::Channel &scale, bool otherGroupOpen) const;
    void openShot(const ScaleControl::Channel &scale, bool otherGroupOpen);
    void finishAppliedPour(ScaleControl::Channel &scale);
    void closeShot(uint32_t pulses, uint32_t elapsed);

    void startExtraction(Input input, uint32_t now);
    void startScaleExtraction(bool isContinuous, uint32_t now);
    void handleScaleDose(FlowMeter::Sample flow, uint32_t now);
    bool queueScaleDose();
    void handleExtraction(FlowMeter::Sample flow);

    void startAutoBackflush(uint32_t now);

    void handleAutoBackflush(uint32_t now);

    void stopAutoBackflush();
};
