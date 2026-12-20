#pragma once

#include "config/SelectedMachine.h"
#include "drivers/Relay.h"
#include "drivers/Solenoid.h"
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
#include "output/LedActor.h"
#endif
class StateHandler;

class StateActor
{
private:
    StateHandler &handler;

    Relay pumpRelay;

    Solenoid boilerFillSolenoid;
    Solenoid groupOneSolenoid;
    Solenoid groupTwoSolenoid;
    Solenoid teaWaterSolenoid;

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    LedActor ledActor;
#endif

public:
    explicit StateActor(StateHandler &handler);

    // Drives every relay and LED inactive. Call first in setup(), before anything else can run.
    void setup();

    void loop();
};
