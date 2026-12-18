#pragma once

#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "state/BoilerStateHandler.h"
#include "state/GroupHeadStateHandler.h"
#include "state/State.h"
#include "state/TeaStateHandler.h"
#include "storage/VolumetricsHelper.h"

class StateHandler
{
private:
    State &state;
    const ScaleControl &scale;
    BoilerStateHandler boilerStateHandler;
    GroupHeadStateHandler groupOneStateHandler;
    GroupHeadStateHandler groupTwoStateHandler;
    TeaStateHandler teaStateHandler;

public:
    StateHandler(State &state, const ButtonEvent &buttonEvent, VolumetricsHelper &volumetricsHelper, ShotHistory &history);

    // Claims the boiler probe pins. Call once from setup().
    void setup();
    void handleState();
    // Stops a weight dose whose scale stopped reporting since handleState(). Call before writing outputs.
    void abortUnsafeDose();
    telemetry::Snapshot snapshot() const;

    // A firmware update may only start on a settled machine: boiler confirmed full, everything else off.
    bool readyForFirmwareUpdate() const;

    // Run in interrupt context and are placed in IRAM.
    void groupOneFlowMeterPulseInterrupt();
    void groupTwoFlowMeterPulseInterrupt();
};
