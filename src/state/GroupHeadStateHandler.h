#pragma once

#include <stdint.h>
#include "ble/Shots.h"
#include "ble/Telemetry.h"

#include "input/ButtonEvents.h"
#include "state/FlowMeter.h"
#include "state/State.h"
#include "storage/ShotHistory.h"
#include "storage/VolumetricsHelper.h"

class GroupHeadStateHandler
{
    VolumetricsHelper &volumetricsHelper;
    ShotHistory &history;
    const GroupHeadButtonEvent &event;
    using Phase = GroupState::Phase;
    GroupState &group;
    Programming &programming;
    const ProgrammingTarget ownTarget;

    uint32_t targetPulses = 0;
    FlowMeter meter;
    FlowMeter::Sample baseline{};

    int groupNumber;

    int autoBackflushCycle = 0;
    uint32_t autoBackflushStartTime = 0;
    static constexpr uint32_t EXTRACT_DURATION_MS = 10000;
    static constexpr uint32_t PAUSE_DURATION_MS = 5000;

    // The operation's shot record, from the first time water flows until the operation ends.
    shots::Record shot{};
    shots::Outcome outcome = shots::Outcome::Stopped;
    uint32_t openedAt = 0;
    bool recording = false;

public:
    GroupHeadStateHandler(GroupState &group, const GroupHeadButtonEvent &event, VolumetricsHelper &volumetricsHelper,
                          ShotHistory &history, int groupNumber);

    struct Input { FlowMeter::Sample flow; bool requiresScale; };
    Input sample() const;
    void handleState(Input input, uint32_t now);
    void saveCompleted();
    telemetry::Group snapshot() const;

    // Runs in interrupt context and is placed in IRAM.
    void flowMeterPulseInterrupt();

    void stop();
    // Stops on a safety interlock; the shot record says it was aborted.
    void abort();

private:
    void update(Input input, uint32_t now);
    void closeShot(FlowMeter::Sample flow, uint32_t now);

    void startExtraction(Input input, uint32_t now);
    void handleScaleDose(FlowMeter::Sample flow, uint32_t now);
    void handleExtraction(FlowMeter::Sample flow);

    void startAutoBackflush(uint32_t now);

    void handleAutoBackflush(uint32_t now);

    void stopAutoBackflush();
};
