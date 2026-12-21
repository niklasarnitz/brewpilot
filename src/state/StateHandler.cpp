#include "state/StateHandler.h"

#include "Log.h"
#include "output/StateActor.h"
#include "storage/Diagnostics.h"

StateHandler::StateHandler(State &state, const ButtonEvent &buttonEvent, VolumetricsHelper &volumetricsHelper,
                           ShotHistory &history)
    : state(state), volumes(volumetricsHelper), history(history), boilerStateHandler(state),
      groups{
#if GROUP_ONE_ACTIVE
          {state.groupOne, buttonEvent.groupOne, volumetricsHelper, history, counters, 1},
#endif
#if GROUP_TWO_ACTIVE
          {state.groupTwo, buttonEvent.groupTwo, volumetricsHelper, history, counters, 2},
#endif
      },
      teaStateHandler(buttonEvent.tea, state, volumetricsHelper) {}

void StateHandler::setup()
{
    boilerStateHandler.setup();
}

void StateHandler::handleState()
{
    // Sample every installed meter before the clock or any group's claim.
    GroupHeadStateHandler::Input inputs[groupCount];
    for (size_t i = 0; i < groupCount; ++i)
        inputs[i] = groups[i].sample();
    const uint32_t now = millis();
    boilerStateHandler.handleState(now);
    // During a firmware update the boiler only refills if its probe reads dry, so the heater never runs
    // dry. The update starts only when nothing else runs; this keeps everything else off.
    if (state.updatingFirmware)
    {
        for (auto &group : groups)
            group.stop();
        teaStateHandler.stop();
        if (volumes.scale.reservesProgramming())
            volumes.scale.finishSession(false);
        return;
    }
    for (size_t i = 0; i < groupCount; ++i)
        groups[i].handleState(inputs[i], now);
    teaStateHandler.handleState(now);
}

void StateHandler::applyOutputs(StateActor &actor)
{
    uint32_t pumpMs;
    const auto denied = actor.applyWater(state, volumes.scale, pumpMs);
    for (size_t i = 0; i < groupCount; ++i)
    {
        if (!(denied & (1u << i))) continue;
        const int group = firstGroup + int(i);
        groups[i].abort();
        diagnostics::journal.record(diagnostics::Code::ScaleAborted, uint8_t(group),
                                    int32_t(diagnostics::ScaleAbort::WaterInterlock));
        appLog("SCALE", "Group %d: weight dose stopped, scale lost", group);
    }
    const auto frame = state.outputs();
    if constexpr (groupCount == 2)
    {
        // The scale reading precedes this frame. Closing a valve in this pass does not make it unambiguous.
        groups[0].outputsApplied(previousGroupOpen[1] || frame.two);
        groups[1].outputsApplied(previousGroupOpen[0] || frame.one);
        previousGroupOpen = {frame.one, frame.two};
    }
    else
        groups[0].outputsApplied();
    counters.sample(millis(), frame.fill, frame.tea, pumpMs);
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
        for (auto &group : groups)
            group.saveCompleted();
    }
    std::array<std::optional<int16_t>, 2> weights{};
    for (size_t i = firstGroup - 1; i < firstGroup - 1 + groupCount; ++i)
    {
        const auto &channel = volumes.scale.forGroup(int(i) + 1);
        if (channel.settled()) weights[i] = channel.lastShotWeight();
    }
    const bool committed = history.commit(weights);
    const bool restored = idle && history.save(preferences);
    const bool settingsIdle = !state.backflushSettingBusy() && !state.programming.busy();
    if (settingsIdle)
    {
        volumes.recoverCleaningSettings();
        volumes.scale.recoverSelection(preferences);
        volumes.dose.recover();
        volumes.dose.persistCorrection();
    }
    counters.persist(preferences, settingsIdle);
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
    // The BLE packet always has two slots, even on a single-group machine.
    constexpr telemetry::Group idle{uint8_t(GroupHeadButtonEvent::NONE), 0, 0, 0};
    telemetry::Group slots[2]{idle, idle};
    for (size_t i = 0; i < groupCount; ++i)
        slots[firstGroup - 1 + i] = groups[i].snapshot();
    return {flags, uint8_t(state.programming.keypad()), slots[0], slots[1],
            state.updatingFirmware, volumes.scale.activeGroup(), volumes.scale.phase(),
            boilerStateHandler.fillingTooLong(millis())};
}

FlowMeter &StateHandler::flowMeter(int group)
{
    return groups[group - firstGroup].meter;
}

const shots::LiveShot &StateHandler::liveShot(int group) const
{
    return groups[group - firstGroup].liveShot();
}

StateHandler::CleaningStatus StateHandler::cleaningStatus() const
{
    CleaningStatus status{volumes.cleaning().reminderEvery, counters.values().sinceCleaning, {}, false, counters.countsReliable()};
    for (size_t i = firstGroup - 1; i < firstGroup - 1 + groupCount; ++i)
        status.reminder[i] = status.reminderEvery != 0 && status.sinceCleaning[i] >= status.reminderEvery;
    if constexpr (GROUP_ONE_ACTIVE && GROUP_TWO_ACTIVE)
    {
        const bool oneWashing = state.groupOne.washing();
        const bool twoWashing = state.groupTwo.washing();
        if (oneWashing != twoWashing)
            status.concurrentBrewing = oneWashing ? state.groupTwo.open() : state.groupOne.open();
    }
    return status;
}

diagnostics::Probe StateHandler::probe() const { return boilerStateHandler.probe(); }

usage::Counters &StateHandler::usageCounters() { return counters; }
