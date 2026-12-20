#include "output/StateActor.h"

#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "state/StateHandler.h"

StateActor::StateActor(StateHandler &handler)
    : handler(handler), pumpRelay(pins::RELAY_PUMP, "Pump", machineConfig.relayConfig.pumpInverted),
      boilerFillSolenoid(pins::RELAY_BOILER_FILL, "Boiler Fill", machineConfig.relayConfig.boilerFillInverted),
      groupOneSolenoid(pins::RELAY_GROUP_ONE, "Group One", machineConfig.relayConfig.groupOneInverted),
      groupTwoSolenoid(pins::RELAY_GROUP_TWO, "Group Two", machineConfig.relayConfig.groupTwoInverted),
      teaWaterSolenoid(pins::RELAY_TEA, "Tea Water Cold Water", machineConfig.relayConfig.teaInverted) {}

void StateActor::setup()
{
    pumpRelay.setup();
    boilerFillSolenoid.setup();
    groupOneSolenoid.setup();
    groupTwoSolenoid.setup();
    teaWaterSolenoid.setup();
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    ledActor.setup();
#endif
}

void StateActor::loop()
{
    const auto &state = handler.authorizedState();
    const auto frame = state.outputs();
    boilerFillSolenoid.setOpen(frame.fill);
    teaWaterSolenoid.setOpen(frame.tea);

    if constexpr (GROUP_ONE_ACTIVE)
        groupOneSolenoid.setOpen(frame.one);
    if constexpr (GROUP_TWO_ACTIVE)
        groupTwoSolenoid.setOpen(frame.two);
    pumpRelay.setEnabled(frame.pump());

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    ledActor.loop(state);
#endif
}
