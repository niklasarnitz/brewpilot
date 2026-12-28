#pragma once

#include "config/SelectedMachine.h"
#include "domain/CommandAccess.h"
#include "input/ButtonEvents.h"
#include "state/BoilerStateHandler.h"
#include "state/GroupHeadStateHandler.h"
#include "state/State.h"
#include "state/TeaStateHandler.h"
#include "storage/UsageCounters.h"
#include "storage/MachineSettings.h"

class StateActor;

class StateHandler
{
private:
    State &state;
    MachineSettings &settings;
    ShotHistory &history;
    usage::Counters counters;
    BoilerStateHandler boilerStateHandler;
    GroupHeadStateHandler groups[groupCount];
    TeaStateHandler teaStateHandler;

public:
    StateHandler(State &state, const ButtonEvent &buttonEvent, MachineSettings &machineSettings, ShotHistory &history);

    // Claims the boiler probe pins. Call once from setup().
    void setup();
    void handleState();
    // Call after handleState(), before any persistence.
    void applyOutputs(StateActor &actor);
    // After applying outputs.
    void persist(PreferenceHelper &preferences, bool writeShotSlots = true);
    telemetry::Snapshot snapshot() const;
    // Read on the machine task, using an installed physical group number.
    const shots::LiveShot &liveShot(int group) const;
    cleaning::Status cleaningStatus() const;
    diagnostics::Probe probe() const;
    usage::Counters &usageCounters();

    // No operation, programming session or firmware update runs. Settings may change and be saved.
    bool idle() const;
    // A STOP or a released reservation still blocks edits for the rest of this pass.
    CommandAccess commandAccess(CommandAccess atStart = CommandAccess::Free) const;
    // Something needs a connected scale, and no firmware update owns the radio.
    bool scaleWanted() const;
    // Current on every call: handleState() can change it within a pass.
    UpdateReadiness updateReadiness() const;

    // Resolve the installed meter at setup, not in the ISR.
    FlowMeter &flowMeter(int group);
};
