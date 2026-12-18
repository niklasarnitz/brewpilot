#include "output/StateActor.h"

#include "config/BoardPins.h"
#include "config/SelectedMachine.h"

StateActor::StateActor(const State &state)
    : state(state), pumpRelay(pins::RELAY_PUMP, "Pump", machineConfig.relayConfig.pumpInverted),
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
    boilerFillSolenoid.setOpen(state.isFillingBoiler);
    teaWaterSolenoid.setOpen(state.isExtractingTeaWater);

    if constexpr (GROUP_ONE_ACTIVE)
        groupOneSolenoid.setOpen(state.groupOneIsExtracting);
    if constexpr (GROUP_TWO_ACTIVE)
        groupTwoSolenoid.setOpen(state.groupTwoIsExtracting);
    pumpRelay.setEnabled(state.pumpRequested());

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    ledActor.loop(state);
#endif
}
