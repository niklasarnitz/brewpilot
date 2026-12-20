#pragma once

#include "config/SelectedMachine.h"
#include "drivers/Relay.h"
#include "drivers/Solenoid.h"
#include <mutex>
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
#include "output/LedActor.h"
#endif
struct State;
class ScaleControl;

class StateActor
{
private:
    friend class StateHandler;
    int applyWater(const State &state, const ScaleControl &scale);
    void updatePump(const DigitalOutput::Permit *permit);
    void closeWeighedValve();
    std::mutex waterLock;
    Solenoid *weighedValve = nullptr;

    Relay pumpRelay;

    Solenoid boilerFillSolenoid;
    Solenoid groupOneSolenoid;
    Solenoid groupTwoSolenoid;
    Solenoid teaWaterSolenoid;

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    LedActor ledActor;
#endif

public:
    StateActor();

    // Drives every relay and LED inactive. Call first in setup(), before anything else can run.
    void setup();
    // Radio tasks can only withdraw permission, never start water or mutate machine state.
    void scaleLost();
};
