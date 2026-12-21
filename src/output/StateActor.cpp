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

std::optional<FlowMeter::Sample> StateActor::setGroupValve(size_t i, bool open, const FlowMeter &meter,
                                                          const DigitalOutput::Permit *permit)
{
    // Lock order is waterLock, GPIO guard (if any), then the meter's ISR lock.
    struct Edge
    {
        const FlowMeter &meter;
        std::optional<FlowMeter::Sample> sample;

        static void read(void *context)
        {
            auto &edge = *static_cast<Edge *>(context);
            edge.sample = edge.meter.sample();
        }
    } edge{meter, {}};
    const DigitalOutput::EdgeCapture capture{&edge, Edge::read};
    groupValves[i].setOpen(open, permit, &capture);
    return edge.sample;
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
        const auto &guard = guards[i];
        if (!guard)
        {
            independent = true;
            continue;
        }
        auto &inhibitors = scale::readingValidity(guard->slot).pendingLosses;
        const DigitalOutput::Permit permit{inhibitors, guard->sampleAt, scale::staleAfterMs};
        if constexpr (groupCount == 2)
            if (first.has_value())
            {
                second.emplace(permit);
                first->alternate = &*second;
                continue;
            }
        first.emplace(permit);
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
        // Only an open valve keeps a guard after applyWater. Clearing it here
        // prevents repeated losses from overwriting the unconsumed closure.
        pendingClose[i] = setGroupValve(i, false, guards[i]->meter);
        guards[i].reset();
        return true;
    };
    bool cut = closeGuarded(0);
    if constexpr (groupCount == 2) cut = closeGuarded(1) || cut;
    if (cut) updatePump();
    ++validity.generation;
    --validity.pendingLosses;
}

unsigned StateActor::applyWater(const State &state, const ScaleControl &control,
                                const FlowMeter *const (&meters)[groupCount], GroupWater (&water)[groupCount],
                                uint32_t &pumpMs)
{
    const auto frame = state.outputs();
    teaWaterSolenoid.setOpen(frame.tea);
    const std::scoped_lock lock(waterLock);
    boilerFillSolenoid.setOpen(frame.fill);
    unsigned denied = 0;
    unsigned nextClose = 0;
    const auto closed = [&](size_t i, FlowMeter::Sample sample) {
        water[i].closed = sample;
        water[i].closeOrder = nextClose++;
    };
    // Drain earlier edges before issuing any new group writes.
    for (size_t i = 0; i < groupCount; ++i)
        if (pendingClose[i])
        {
            closed(i, *pendingClose[i]);
            water[i].cutOff = true;
            pendingClose[i].reset();
        }
    const bool demand[]{frame.one, frame.two};
    for (size_t i = 0; i < groupCount; ++i)
    {
        const int group = firstGroup + int(i);
        auto &valve = groupValves[i];
        const auto &scale = control.forGroup(group);
        bool open = demand[group - 1];
        guards[i].reset();
        if (water[i].cutOff)
        {
            // Reconcile the old pour before accepting another opening.
            if (open) denied |= 1u << i;
            continue;
        }
        const bool guarded = open && scale.owns(group) && (!valve.isOpen() || scale.requiresLiveScale());
        if (guarded && !scale.permitsWater())
        {
            denied |= 1u << i;
            open = false;
        }
        std::optional<FlowMeter::Sample> edge;
        if (open && guarded)
        {
            const auto slot = scale.clientSlot();
            guards[i].emplace(Guard{slot, scale.sampleTime(), *meters[i]});
            const DigitalOutput::Permit permit{scale::readingValidity(slot).pendingLosses, scale.sampleTime(), scale::staleAfterMs};
            edge = setGroupValve(i, true, *meters[i], &permit);
        }
        else
            edge = setGroupValve(i, open, *meters[i]);
        if (edge)
        {
            if (valve.isOpen()) water[i].wet = edge;
            else closed(i, *edge);
        }
    }

    // A loss during the valve write must not start the pump. Check again
    // after the last GPIO write so the loop records a late abort this pass.
    const auto veto = [&] {
        bool cut = false;
        for (size_t i = 0; i < groupCount; ++i)
            if (guards[i] && !control.forGroup(firstGroup + int(i)).permitsWater())
            {
                denied |= 1u << i;
                if (const auto edge = setGroupValve(i, false, *meters[i])) closed(i, *edge);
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
    {
        if (!control.forGroup(firstGroup + int(i)).requiresLiveScale()) guards[i].reset();
        // Sample flowing valves under waterLock too, so a wet sample never
        // includes pulses after an asynchronous closure.
        if (groupValves[i].isOpen() && !water[i].wet) water[i].wet = meters[i]->sample();
    }
    pumpMs = pendingPumpMs;
    pendingPumpMs = 0;
    return denied;
}
