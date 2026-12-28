#include "state/StateHandler.h"

#include <Arduino.h>

#include "ble/ScaleClient.h"
#include "output/StateActor.h"

StateHandler::StateHandler(State &state, const ButtonEvent &buttonEvent, MachineSettings &machineSettings,
                           ShotHistory &history)
    : state(state), settings(machineSettings), history(history), boilerStateHandler(state),
      groups{
          {state.groupOne, buttonEvent.groupOne, machineSettings, history, counters, 1},
#if GROUP_TWO_ACTIVE
          {state.groupTwo, buttonEvent.groupTwo, machineSettings, history, counters, 2},
#endif
      },
      teaStateHandler(buttonEvent, state, machineSettings) {}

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
        if (settings.scale.reservesProgramming())
            settings.scale.finishSession(false);
        return;
    }
    for (size_t i = 0; i < groupCount; ++i)
        groups[i].handleState(inputs[i], now);
    teaStateHandler.handleState(now);
}

void StateHandler::applyOutputs(StateActor &actor)
{
    const FlowMeter *meters[groupCount];
    for (size_t i = 0; i < groupCount; ++i)
        meters[i] = &groups[i].meter;
    StateActor::GroupFlow flows[groupCount];
    {
        const std::lock_guard lock(scale::openingMutex);
        for (size_t i = 0; i < groupCount; ++i)
            if (!actor.groupValveOpen(i))
                groups[i].checkOpening();
        actor.apply(state, meters, flows);
    }
    for (size_t i = 0; i < groupCount; ++i)
    {
        const auto &flow = flows[i];
        if (flow.phase == StateActor::GroupFlow::Opening)
            groups[i].valveOpened(flow.sample);
        else if (flow.phase != StateActor::GroupFlow::Idle)
            groups[i].outputsApplied(flow.sample, flow.phase == StateActor::GroupFlow::Open);
    }
    actor.showStatus(state);
    const auto frame = state.outputs();
    counters.sample(millis(), frame.fill, frame.tea, frame.pump());
}

void StateHandler::persist(PreferenceHelper &preferences, bool writeShotSlots)
{
    // Flash can stall the next STOP or probe sample. Only RAM may change while water flows.
    const auto frame = state.outputs();
    const bool waterOff = !frame.pump() && !frame.tea;
    const bool canSaveCompletedWork = waterOff && !state.updatingFirmware;
    if (canSaveCompletedWork)
    {
        settings.saveLearned();
        for (auto &group : groups)
            group.releaseSavedDose();
    }
    std::array<std::optional<int16_t>, 2> weights{};
    for (size_t i = 0; i < groupCount; ++i)
    {
        const auto &channel = settings.scale.forGroup(int(i) + 1);
        if (channel.settled()) weights[i] = channel.lastShotWeight();
    }
    history.commit(weights);
    if (canSaveCompletedWork)
        history.save(preferences, writeShotSlots);
    // A reserved learning result may save after cutoff. Settings maintenance waits for the reservation to end.
    const bool canMaintainSettings = idle();
    if (canMaintainSettings)
        settings.maintain();
    counters.persist(preferences, canMaintainSettings);
}

bool StateHandler::idle() const { return !editsBlocked(commandAccess()); }

CommandAccess StateHandler::commandAccess(CommandAccess atStart) const
{
    if (atStart == CommandAccess::Operation || state.settingsBlockedByOperation())
        return CommandAccess::Operation;
    if (atStart == CommandAccess::Free && !state.programming.busy())
        return CommandAccess::Free;
    return settings.scale.reservesProgramming() ? CommandAccess::WeightSession : CommandAccess::Programming;
}

bool StateHandler::scaleWanted() const { return settings.scaleEnabled() && !state.updatingFirmware; }

UpdateReadiness StateHandler::updateReadiness() const
{
    // The same physical conditions must hold for admission and for reboot during OTA.
    if (state.operationBusy() || state.programming.busy())
        return UpdateReadiness::Blocked;
    return boilerStateHandler.updateReadiness();
}

telemetry::Snapshot StateHandler::snapshot() const
{
    const auto frame = state.outputs();
    const uint8_t flags = frame.fill | (frame.pump() << 1) |
                          (frame.tea << 2) | (frame.one << 3) |
                          (frame.two << 4) | (1 << 5) |
                          (GROUP_TWO_ACTIVE << 6) | (FLOWMETERS_ACTIVE << 7);
    // The BLE packet always has two slots, even on a single-group machine.
    constexpr telemetry::Group idle{uint8_t(GroupHeadButtonEvent::NONE), 0, 0, 0};
    telemetry::Group slots[2]{idle, idle};
    for (size_t i = 0; i < groupCount; ++i)
        slots[i] = groups[i].snapshot();
    return {flags, uint8_t(state.programming.keypad()), slots[0], slots[1],
            state.updatingFirmware,
            boilerStateHandler.fillingTooLong(millis())};
}

FlowMeter &StateHandler::flowMeter(int group)
{
    return groups[group - 1].meter;
}

const shots::LiveShot &StateHandler::liveShot(int group) const
{
    return groups[group - 1].liveShot();
}

cleaning::Status StateHandler::cleaningStatus() const
{
    cleaning::Status status{settings.cleaning.settings().reminderEvery, counters.values().sinceCleaning, {}, false, counters.countsReliable()};
    for (size_t i = 0; i < groupCount; ++i)
        status.reminder[i] = status.reminderEvery != 0 && status.sinceCleaning[i] >= status.reminderEvery;
    if constexpr (GROUP_TWO_ACTIVE)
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
