#include "output/StateActor.h"

#include <Arduino.h>

#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "state/ScaleControl.h"
#include "state/State.h"

StateActor::StateActor()
    : pumpRelay(pins::RELAY_PUMP, "Pump", machineConfig.relayConfig.pumpInverted),
      boilerFillSolenoid(pins::RELAY_BOILER_FILL, "Boiler Fill", machineConfig.relayConfig.boilerFillInverted),
      groupValves{
#if GROUP_ONE_ACTIVE
          {pins::RELAY_GROUP_ONE, "Group One", machineConfig.relayConfig.groupOneInverted},
#endif
#if GROUP_TWO_ACTIVE
          {pins::RELAY_GROUP_TWO, "Group Two", machineConfig.relayConfig.groupTwoInverted},
#endif
      },
      teaWaterSolenoid(pins::RELAY_TEA, "Tea Water Cold Water", machineConfig.relayConfig.teaInverted) {}

void StateActor::setup()
{
    pumpRelay.setup();
    boilerFillSolenoid.setup();
    for (auto &valve : groupValves)
        valve.setup();
    teaWaterSolenoid.setup();
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    ledActor.setup();
#endif
}

void StateActor::updatePump(const DigitalOutput::Permit *permit)
{
    // Both the control loop and an asynchronous scale cutoff use this path under waterLock.
    const uint32_t now = millis();
    pendingPumpMs += pumpRelay.isEnabled() ? now - pumpSampledAt : 0;
    pumpSampledAt = now;
    bool independent = boilerFillSolenoid.isOpen();
    for (const auto &valve : groupValves)
        independent |= valve.isOpen() && weighedValve != &valve;
    if (weighedValve && !independent)
        pumpRelay.setEnabled(permit != nullptr, permit);
    else
        pumpRelay.setEnabled(independent);
}

void StateActor::closeWeighedValve()
{
    weighedValve->setOpen(false);
    weighedValve = nullptr;
    updatePump(nullptr);
}

void StateActor::scaleLost()
{
    // Signal an in-flight commit, but serialize the generation change with
    // GPIO writes. No old-generation write can follow a completed cutoff.
    DigitalOutput::inhibit(scale::Sample::pendingLosses);
    std::lock_guard<std::mutex> lock(waterLock);
    if (weighedValve)
        closeWeighedValve();
    ++scale::Sample::generation;
    --scale::Sample::pendingLosses;
}

int StateActor::applyWater(const State &state, const ScaleControl &scale, uint32_t &pumpMs)
{
    const auto frame = state.outputs();
    teaWaterSolenoid.setOpen(frame.tea);
    std::lock_guard<std::mutex> lock(waterLock);
    boilerFillSolenoid.setOpen(frame.fill);
    const DigitalOutput::Permit permit{scale::Sample::pendingLosses, scale.sampleTime(), scale::staleAfterMs};
    weighedValve = nullptr;
    int denied = 0;
    const auto apply = [&](Solenoid &valve, int group, bool open) {
        const bool guarded = open && scale.owns(group) && (!valve.isOpen() || scale.requiresLiveScale());
        if (guarded && !scale.permitsWater())
        {
            denied = group;
            open = false;
        }
        if (open && guarded)
            weighedValve = &valve;
        valve.setOpen(open, weighedValve == &valve ? &permit : nullptr);
    };
    if constexpr (GROUP_ONE_ACTIVE)
        apply(groupValves[0], 1, frame.one);
    if constexpr (GROUP_TWO_ACTIVE)
        apply(groupValves[groupCount - 1], 2, frame.two);

    // A loss during the valve write must not start the pump. Check again
    // after the last GPIO write so the loop records a late abort this pass.
    const auto veto = [&] {
        if (weighedValve && !scale.permitsWater())
        {
            denied = scale.activeGroup();
            closeWeighedValve();
            return true;
        }
        return false;
    };
    if (!veto())
    {
        updatePump(&permit);
        veto();
    }
    // An ordinary shot only needs the interlock until its opening frame commits.
    if (!scale.requiresLiveScale())
        weighedValve = nullptr;
    pumpMs = pendingPumpMs;
    pendingPumpMs = 0;
    return denied;
}
