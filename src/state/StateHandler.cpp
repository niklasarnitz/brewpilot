#include "state/StateHandler.h"

#include "Log.h"
#include "output/StateActor.h"

StateHandler::StateHandler(State &state, const ButtonEvent &buttonEvent, VolumetricsHelper &volumetricsHelper,
                           ShotHistory &history)
    : state(state), volumes(volumetricsHelper), history(history), boilerStateHandler(state),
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
    if (const int denied = actor.applyWater(state, volumes.scale))
    {
        GroupHeadStateHandler *groups[]{&groupOneStateHandler, &groupTwoStateHandler};
        groups[denied - 1]->abort();
        appLog("SCALE", "Group %d: weight dose stopped, scale lost", denied);
    }
    if constexpr (GROUP_ONE_ACTIVE)
        groupOneStateHandler.outputsApplied();
    if constexpr (GROUP_TWO_ACTIVE)
        groupTwoStateHandler.outputsApplied();
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    actor.ledActor.loop(state);
#endif
}

bool StateHandler::persist(PreferenceHelper &preferences)
{
    // Flash can stall the next STOP or probe sample. Only RAM may change while water flows.
    const auto frame = state.outputs();
    const bool idle = !frame.pump() && !frame.tea && !state.updatingFirmware;
    if (idle)
    {
        volumes.saveLearnedSettings();
        groupOneStateHandler.saveCompleted();
        groupTwoStateHandler.saveCompleted();
    }
    const bool committed = volumes.scale.settled() && history.commit(volumes.scale.lastShotWeight());
    const bool restored = idle && history.save(preferences);
    return committed || restored;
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
