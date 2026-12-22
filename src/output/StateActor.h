#pragma once

#include "config/SelectedMachine.h"
#include "drivers/Relay.h"
#include "drivers/Solenoid.h"
#include "state/FlowMeter.h"
#include <optional>
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
#include "output/LedActor.h"
#endif

struct State;

class StateActor
{
private:
    Relay pumpRelay;

    Solenoid boilerFillSolenoid;
    Solenoid groupValves[groupCount];
    Solenoid teaWaterSolenoid;

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    LedActor ledActor;
#endif

public:
    StateActor();

    // Drives installed relays and LEDs inactive. Call first in setup().
    void setup();

    // A group's meter reading while its valve is open, or at the edge that closed it. Empty for an idle group.
    struct GroupFlow
    {
        std::optional<FlowMeter::Sample> sample;
        bool open = false;
    };
    // Drives every relay from this pass's state.
    void apply(const State &state, const FlowMeter *const (&meters)[groupCount], GroupFlow (&flows)[groupCount]);
    // Panel LEDs, where the machine has them. Call once the applied outputs have settled into the state.
    void showStatus(const State &state);
};
