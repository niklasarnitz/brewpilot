#pragma once

#include <optional>
#include <stdint.h>
#include "domain/Shots.h"
#include "protocol/Telemetry.h"

#include "input/ButtonEvents.h"
#include "state/FlowMeter.h"
#include "state/ShotTracker.h"
#include "state/State.h"
#include "storage/ShotHistory.h"
#include "storage/UsageCounters.h"
#include "storage/MachineSettings.h"

class GroupHeadStateHandler
{
    MachineSettings &machineSettings;
    ShotHistory &history;
    usage::Counters &counters;
    const GroupHeadButtonEvent &event;
    using Phase = GroupState::Phase;
    GroupState &group;
    Programming &programming;
    const ProgrammingTarget ownTarget;

    Preset activePreset = Preset::None;
    uint32_t target = 0; // Pulses or milliseconds, latched when the valve is requested.
    bool timed = false; // Keep the unit until the closing frame has been recorded.

    int groupNumber;

    cleaning::Settings washSettings{};
    uint8_t washCycle = 0;
    uint32_t washSampledAt = 0;
    uint32_t washRemainingMs = 0;

    ShotTracker tracker;
    ShotTracker::Ending ending;
    std::optional<int16_t> releasedWeight;

public:
    GroupHeadStateHandler(GroupState &group, const GroupHeadButtonEvent &event, MachineSettings &machineSettings,
                          ShotHistory &history, usage::Counters &counters, int groupNumber);

    struct Input { FlowMeter::Sample flow; bool requiresScale; };
    Input sample() const;
    void handleState(Input input, uint32_t now);
    // Before driving a closed valve: stops a weight dose whose zero no longer holds.
    void checkOpening();
    // After driving the valve, on the pass that opened it.
    void valveOpened(FlowMeter::Sample flow);
    // After driving the valve, on every later pass it is open and on the pass that closed it.
    void outputsApplied(FlowMeter::Sample flow, bool open);
    void releaseSavedDose();
    telemetry::Group snapshot() const;
    const shots::LiveShot &liveShot() const;

    FlowMeter meter;

    void stop();

private:
    int16_t outputWeight() const;
    void finishAppliedPour(FlowMeter::Sample flow, int16_t weight);

    void startExtraction(Preset preset, Input input, uint32_t now);
    void startScaleExtraction(uint32_t now);
    void handleScaleDose(FlowMeter::Sample flow, uint32_t now);
    bool queueScaleDose();
    void handleExtraction(FlowMeter::Sample flow);

    void startAutoBackflush(uint32_t now);

    void handleAutoBackflush(uint32_t now);

    void resetOperation();
};
