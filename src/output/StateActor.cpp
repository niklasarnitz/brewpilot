#include "output/StateActor.h"

#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "state/State.h"

StateActor::StateActor()
    : pumpRelay(pins::RELAY_PUMP, "Pump", machineConfig.relayConfig.pumpInverted),
      boilerFillSolenoid(pins::RELAY_BOILER_FILL, "Boiler Fill", machineConfig.relayConfig.boilerFillInverted),
      groupValves{
          {pins::RELAY_GROUP_ONE, "Group One", machineConfig.relayConfig.groupOneInverted},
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

bool StateActor::groupValveOpen(size_t group) const { return groupValves[group].isOpen(); }

void StateActor::apply(const State &state, const FlowMeter *const (&meters)[groupCount], GroupFlow (&flows)[groupCount])
{
    const auto frame = state.outputs();
    teaWaterSolenoid.setOpen(frame.tea);
    boilerFillSolenoid.setOpen(frame.fill);
    const bool demand[]{frame.one, frame.two};
    for (size_t i = 0; i < groupCount; ++i)
    {
        auto &valve = groupValves[i];
        const bool open = demand[i];
        const bool wasOpen = valve.isOpen();
        // Count until the valve closes, and from the moment it has opened.
        if (wasOpen && !open)
            flows[i] = {GroupFlow::Closing, meters[i]->sample()};
        valve.setOpen(open);
        if (open)
            flows[i] = {wasOpen ? GroupFlow::Open : GroupFlow::Opening, meters[i]->sample()};
    }
    pumpRelay.setEnabled(frame.pump());
}

void StateActor::showStatus([[maybe_unused]] const State &state)
{
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    ledActor.loop(state);
#endif
}
