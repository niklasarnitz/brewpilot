#include "state/StateHandler.h"

#include "Log.h"

StateHandler::StateHandler(State &state, const ButtonEvent &buttonEvent, VolumetricsHelper &volumetricsHelper,
                           ShotHistory &history)
    : state(state), scale(volumetricsHelper.scale), boilerStateHandler(state.isFillingBoiler, state.boilerFillFault),
      groupOneStateHandler(state.groupOneIsExtracting, state.groupOneActiveButton,
                           buttonEvent.groupOne, volumetricsHelper, history, state.programmingTarget, 1),
      groupTwoStateHandler(state.groupTwoIsExtracting, state.groupTwoActiveButton,
                           buttonEvent.groupTwo, volumetricsHelper, history, state.programmingTarget, 2),
      teaStateHandler(buttonEvent.tea,
                      state.isExtractingTeaWater, volumetricsHelper, state.programmingTarget) {}

void StateHandler::setup()
{
    boilerStateHandler.setup();
}

void StateHandler::handleState()
{
    boilerStateHandler.handleState();
    // During a firmware update the boiler only refills if its probe reads dry, so the heater never runs
    // dry. The update starts only when nothing else runs; this keeps everything else off.
    if (state.updatingFirmware)
    {
        if constexpr (GROUP_ONE_ACTIVE)
            groupOneStateHandler.stop();
        if constexpr (GROUP_TWO_ACTIVE)
            groupTwoStateHandler.stop();
        state.isExtractingTeaWater = false;
        state.programmingTarget = ProgrammingTarget::NONE;
        return;
    }
    if constexpr (GROUP_ONE_ACTIVE)
        groupOneStateHandler.handleState();
    if constexpr (GROUP_TWO_ACTIVE)
        groupTwoStateHandler.handleState();
    // Tea draws hot water from the boiler, which cannot refill after a fill fault.
    if (!state.boilerFillFault)
        teaStateHandler.handleState();
    else
    {
        state.isExtractingTeaWater = false;
        if (state.programmingTarget == ProgrammingTarget::TEA)
            state.programmingTarget = ProgrammingTarget::NONE;
    }
}

void StateHandler::abortUnsafeDose()
{
    const auto check = [&](bool extracting, GroupHeadStateHandler &group, int number) {
        if (extracting && !scale.permitsWater(number))
        {
            group.abort();
            appLog("SCALE", "Group %d: weight dose stopped, scale lost", number);
        }
    };
    check(state.groupOneIsExtracting, groupOneStateHandler, 1);
    check(state.groupTwoIsExtracting, groupTwoStateHandler, 2);
}

bool StateHandler::readyForFirmwareUpdate() const
{
    return boilerStateHandler.confirmedFull() && !state.backflushSettingBusy() &&
           state.programmingTarget == ProgrammingTarget::NONE;
}

telemetry::Snapshot StateHandler::snapshot() const
{
    const uint8_t flags = state.isFillingBoiler | (state.pumpRequested() << 1) |
                          (state.isExtractingTeaWater << 2) | (state.groupOneIsExtracting << 3) |
                          (state.groupTwoIsExtracting << 4) | (GROUP_ONE_ACTIVE << 5) |
                          (GROUP_TWO_ACTIVE << 6) | (FLOWMETERS_ACTIVE << 7);
    return {flags, uint8_t(state.programmingTarget), groupOneStateHandler.snapshot(), groupTwoStateHandler.snapshot(),
            state.updatingFirmware, state.boilerFillFault};
}

void IRAM_ATTR StateHandler::groupOneFlowMeterPulseInterrupt()
{
    groupOneStateHandler.flowMeterPulseInterrupt();
}

void IRAM_ATTR StateHandler::groupTwoFlowMeterPulseInterrupt()
{
    groupTwoStateHandler.flowMeterPulseInterrupt();
}
