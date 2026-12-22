#include "output/StateActor.h"

#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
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

void StateActor::apply(const State &state, const FlowMeter *const (&meters)[groupCount], GroupFlow (&flows)[groupCount])
{
    const auto frame = state.outputs();
    teaWaterSolenoid.setOpen(frame.tea);
    boilerFillSolenoid.setOpen(frame.fill);
    const bool demand[]{frame.one, frame.two};
    for (size_t i = 0; i < groupCount; ++i)
    {
        auto &valve = groupValves[i];
        const bool open = demand[firstGroup - 1 + i];
        const bool closing = valve.isOpen() && !open;
        // Count until the valve closes, and from the moment it has opened.
        if (closing)
            flows[i] = {meters[i]->sample(), false};
        valve.setOpen(open);
        if (open)
            flows[i] = {meters[i]->sample(), true};
    }
    pumpRelay.setEnabled(frame.pump());
}

void StateActor::showStatus([[maybe_unused]] const State &state)
{
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    ledActor.loop(state);
#endif
}
