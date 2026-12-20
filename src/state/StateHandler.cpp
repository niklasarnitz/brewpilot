#include "state/StateHandler.h"

#include "Log.h"
#include "output/StateActor.h"

StateHandler::StateHandler(State &state, const ButtonEvent &buttonEvent, VolumetricsHelper &volumetricsHelper,
                           ShotHistory &history)
    : state(state), volumes(volumetricsHelper), boilerStateHandler(state),
      groupOneStateHandler(state.groupOne, buttonEvent.groupOne, volumetricsHelper, history, 1),
      groupTwoStateHandler(state.groupTwo, buttonEvent.groupTwo, volumetricsHelper, history, 2),
      teaStateHandler(buttonEvent.tea, state, volumetricsHelper) {}

void StateHandler::setup()
{
    boilerStateHandler.setup();
}

void StateHandler::handleState()
{
    // Capture both meters before taking the clock. Group one wins simultaneous claims, then two, then tea.
    const auto one = groupOneStateHandler.sample();
    [[maybe_unused]] const auto two = groupTwoStateHandler.sample();
    const uint32_t now = millis();
    boilerStateHandler.handleState(now);
    // During a firmware update the boiler only refills if its probe reads dry, so the heater never runs
    // dry. The update starts only when nothing else runs; this keeps everything else off.
    if (state.updatingFirmware)
    {
        if constexpr (GROUP_ONE_ACTIVE)
            groupOneStateHandler.stop();
        if constexpr (GROUP_TWO_ACTIVE)
            groupTwoStateHandler.stop();
        teaStateHandler.stop();
        if (volumes.scale.reservesProgramming())
            volumes.scale.finishSession(false);
        return;
    }
    if constexpr (GROUP_ONE_ACTIVE)
        groupOneStateHandler.handleState(one, now);
    if constexpr (GROUP_TWO_ACTIVE)
        groupTwoStateHandler.handleState(two, now);
    teaStateHandler.handleState(now);
}

void StateHandler::applyOutputs(StateActor &actor)
{
    const auto check = [&](bool extracting, GroupHeadStateHandler &group, int number) {
        if (extracting && !volumes.scale.permitsWater(number))
        {
            group.abort();
            appLog("SCALE", "Group %d: weight dose stopped, scale lost", number);
        }
    };
    check(state.groupOne.open(), groupOneStateHandler, 1);
    check(state.groupTwo.open(), groupTwoStateHandler, 2);
    actor.apply(state);
}

void StateHandler::saveLearnedSettings()
{
    // Finish the blocked phase before the next scan, never midway through handling a key.
    volumes.saveLearnedSettings();
    groupOneStateHandler.saveCompleted();
    groupTwoStateHandler.saveCompleted();
}

bool StateHandler::readyForFirmwareUpdate() const
{
    // The same physical conditions must hold for admission and for reboot during OTA.
    return boilerStateHandler.confirmedFull() && !state.operationBusy() && !state.programming.busy();
}

telemetry::Snapshot StateHandler::snapshot() const
{
    const auto frame = state.outputs();
    const uint8_t flags = frame.fill | (frame.pump() << 1) |
                          (frame.tea << 2) | (frame.one << 3) |
                          (frame.two << 4) | (GROUP_ONE_ACTIVE << 5) |
                          (GROUP_TWO_ACTIVE << 6) | (FLOWMETERS_ACTIVE << 7);
    return {flags, uint8_t(state.programming.keypad()), groupOneStateHandler.snapshot(), groupTwoStateHandler.snapshot(),
            state.updatingFirmware, volumes.scale.activeGroup(), volumes.scale.phase()};
}

void IRAM_ATTR StateHandler::groupOneFlowMeterPulseInterrupt()
{
    groupOneStateHandler.flowMeterPulseInterrupt();
}

void IRAM_ATTR StateHandler::groupTwoFlowMeterPulseInterrupt()
{
    groupTwoStateHandler.flowMeterPulseInterrupt();
}
