#pragma once

#include <optional>
#include <stdint.h>
#include "domain/Shots.h"
#include "protocol/Telemetry.h"

#include "input/ButtonEvents.h"
#include "state/FlowMeter.h"
#include "state/LiveShot.h"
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
    std::optional<int16_t> releasedWeight;

public:
    GroupHeadStateHandler(GroupState &group, const GroupHeadButtonEvent &event, MachineSettings &machineSettings,
                          ShotHistory &history, usage::Counters &counters, int groupNumber);

    struct Input { FlowMeter::Sample flow; bool requiresScale; };
    Input sample() const;
    void handleState(Input input, uint32_t now);
    void checkOpening();
    // After driving the valve, on every pass it is open and on the pass that closed it.
    void outputsApplied(FlowMeter::Sample flow, bool open);
    void releaseSavedDose();
    telemetry::Group snapshot() const;
    const shots::LiveShot &liveShot() const;

    FlowMeter meter;

    void stop();

private:
    int16_t outputWeight() const;
    void openShot(const ScaleControl::Channel &scale, FlowMeter::Sample opening, int16_t weight);
    void finishAppliedPour(ScaleControl::Channel &scale, int16_t weight);
    void closeShot(uint32_t pulses, uint32_t elapsed, int16_t weight, bool awaitingWeight);

    void startExtraction(Preset preset, Input input, uint32_t now);
    void startScaleExtraction(bool isContinuous, uint32_t now);
    void handleScaleDose(FlowMeter::Sample flow, uint32_t now);
    bool queueScaleDose();
    void handleExtraction(FlowMeter::Sample flow);

    void startAutoBackflush(uint32_t now);

    void handleAutoBackflush(uint32_t now);

    void resetOperation();
};
