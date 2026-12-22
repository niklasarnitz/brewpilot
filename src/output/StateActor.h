#pragma once

#include "config/SelectedMachine.h"
#include "domain/Scale.h"
#include "drivers/Relay.h"
#include "drivers/Solenoid.h"
#include "state/FlowMeter.h"
#include <mutex>
#include <optional>
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
#include "output/LedActor.h"
#endif
struct State;
class ScaleControl;

class StateActor
{
private:
    friend class StateHandler;
    struct GroupWater
    {
        std::optional<FlowMeter::Sample> wet;
        std::optional<FlowMeter::Sample> closed;
        unsigned closeOrder = groupCount; // Open or idle groups sort last.
        bool cutOff = false;
    };
    unsigned applyWater(const State &state, const ScaleControl &scale, const FlowMeter *const (&meters)[groupCount],
                        GroupWater (&water)[groupCount], uint32_t &pumpMs);
    std::optional<FlowMeter::Sample> setGroupValve(size_t i, bool open, const FlowMeter &meter,
                                                  const DigitalOutput::Permit *permit = nullptr);
    void updatePump();
    std::mutex waterLock;
    struct Guard { scale::ClientSlot slot; uint32_t sampleAt; const FlowMeter &meter; };
    std::optional<Guard> guards[groupCount];
    std::optional<FlowMeter::Sample> pendingClose[groupCount];
    uint32_t pumpSampledAt = 0;
    uint32_t pendingPumpMs = 0;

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
    // Radio tasks can only withdraw permission, never start water or mutate machine state.
    void scaleLost(scale::ClientSlot slot = scale::ClientSlot::Primary);
};
