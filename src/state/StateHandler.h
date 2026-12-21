#pragma once

#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "state/BoilerStateHandler.h"
#include "state/GroupHeadStateHandler.h"
#include "state/State.h"
#include "state/TeaStateHandler.h"
#include "storage/UsageCounters.h"
#include "storage/VolumetricsHelper.h"

class StateActor;

class StateHandler
{
private:
    State &state;
    VolumetricsHelper &volumes;
    ShotHistory &history;
    usage::Counters counters;
    BoilerStateHandler boilerStateHandler;
    GroupHeadStateHandler groups[groupCount];
    TeaStateHandler teaStateHandler;
    std::array<bool, 2> previousGroupOpen{};

public:
    StateHandler(State &state, const ButtonEvent &buttonEvent, VolumetricsHelper &volumetricsHelper, ShotHistory &history);

    // Claims the boiler probe pins. Call once from setup().
    void setup();
    void handleState();
    // Apply only after the last live safety check, before any persistence.
    void applyOutputs(StateActor &actor);
    // After applying outputs. Returns true when the BLE history needs refreshing.
    bool persist(PreferenceHelper &preferences);
    telemetry::Snapshot snapshot() const;
    // Read on the machine task, using an installed physical group number.
    const shots::LiveShot &liveShot(int group) const;
    struct CleaningStatus
    {
        uint32_t reminderEvery;
        std::array<uint64_t, 2> sinceCleaning;
        std::array<bool, 2> reminder;
        bool concurrentBrewing;
        bool countsReliable; // No unresolved storage fault; normal writes are still batched.
    };
    CleaningStatus cleaningStatus() const;
    diagnostics::Probe probe() const;
    usage::Counters &usageCounters();

    // A firmware update may only start on a settled machine: boiler confirmed full, everything else off.
    bool readyForFirmwareUpdate() const;

    // Resolve the installed meter at setup, not in the ISR.
    FlowMeter &flowMeter(int group);
};
