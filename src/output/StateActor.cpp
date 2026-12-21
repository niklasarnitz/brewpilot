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

void StateActor::updatePump()
{
    // Both the control loop and an asynchronous scale cutoff use this path under waterLock.
    const uint32_t now = millis();
    pendingPumpMs += pumpRelay.isEnabled() ? now - pumpSampledAt : 0;
    pumpSampledAt = now;
    bool independent = boilerFillSolenoid.isOpen();
    std::optional<DigitalOutput::Permit> first;
    std::optional<DigitalOutput::Permit> second;
    for (size_t i = 0; i < groupCount; ++i)
    {
        if (!groupValves[i].isOpen()) continue;
        if (const auto &guard = guards[i])
        {
            auto &inhibitors = scale::readingValidity(guard->slot).pendingLosses;
            if constexpr (groupCount == 2)
                if (first)
                {
                    second.emplace(DigitalOutput::Permit{inhibitors, guard->sampleAt, scale::staleAfterMs});
                    first->alternate = &*second;
                    continue;
                }
            first.emplace(DigitalOutput::Permit{inhibitors, guard->sampleAt, scale::staleAfterMs});
        }
        else
            independent = true;
    }
    pumpRelay.setEnabled(independent || first.has_value(), independent || !first ? nullptr : &*first);
}

void StateActor::scaleLost(scale::ClientSlot slot)
{
    // Signal an in-flight commit, but serialize the generation change with
    // GPIO writes. No old-generation write can follow a completed cutoff.
    auto &validity = scale::readingValidity(slot);
    DigitalOutput::inhibit(validity.pendingLosses);
    const std::scoped_lock lock(waterLock);
    const auto closeGuarded = [&](size_t i) {
        if (!guards[i] || guards[i]->slot != slot) return false;
        groupValves[i].setOpen(false);
        guards[i].reset();
        return true;
    };
    bool cut = closeGuarded(0);
    if constexpr (groupCount == 2) cut = closeGuarded(1) || cut;
    if (cut) updatePump();
    ++validity.generation;
    --validity.pendingLosses;
}

unsigned StateActor::applyWater(const State &state, const ScaleControl &control, uint32_t &pumpMs)
{
    const auto frame = state.outputs();
    teaWaterSolenoid.setOpen(frame.tea);
    const std::scoped_lock lock(waterLock);
    boilerFillSolenoid.setOpen(frame.fill);
    unsigned denied = 0;
    const bool demand[]{frame.one, frame.two};
    for (size_t i = 0; i < groupCount; ++i)
    {
        const int group = firstGroup + int(i);
        auto &valve = groupValves[i];
        const auto &scale = control.forGroup(group);
        bool open = demand[group - 1];
        guards[i].reset();
        const bool guarded = open && scale.owns(group) && (!valve.isOpen() || scale.requiresLiveScale());
        if (guarded && !scale.permitsWater())
        {
            denied |= 1u << i;
            open = false;
        }
        if (open && guarded)
        {
            const auto slot = scale.clientSlot();
            guards[i] = Guard{slot, scale.sampleTime()};
            const DigitalOutput::Permit permit{scale::readingValidity(slot).pendingLosses, scale.sampleTime(), scale::staleAfterMs};
            valve.setOpen(true, &permit);
        }
        else
            valve.setOpen(open);
    }

    // A loss during the valve write must not start the pump. Check again
    // after the last GPIO write so the loop records a late abort this pass.
    const auto veto = [&] {
        bool cut = false;
        for (size_t i = 0; i < groupCount; ++i)
            if (guards[i] && !control.forGroup(firstGroup + int(i)).permitsWater())
            {
                denied |= 1u << i;
                groupValves[i].setOpen(false);
                guards[i].reset();
                cut = true;
            }
        return cut;
    };
    veto();
    updatePump();
    if (veto()) updatePump();
    // An ordinary shot only needs the interlock until its opening frame commits.
    for (size_t i = 0; i < groupCount; ++i)
        if (!control.forGroup(firstGroup + int(i)).requiresLiveScale()) guards[i].reset();
    pumpMs = pendingPumpMs;
    pendingPumpMs = 0;
    return denied;
}
