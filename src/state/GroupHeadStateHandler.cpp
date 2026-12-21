#include "state/GroupHeadStateHandler.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include "input/Preset.h"
#include "storage/Diagnostics.h"
#include <algorithm>
#include <esp_timer.h>
#include <inttypes.h>

namespace
{
uint64_t valveTimeMs() { return uint64_t(esp_timer_get_time() / 1000); }
} // namespace

GroupHeadStateHandler::GroupHeadStateHandler(GroupState &group, const GroupHeadButtonEvent &event,
                                             VolumetricsHelper &volumetricsHelper, ShotHistory &history,
                                             usage::Counters &counters, int groupNumber)
    : volumetricsHelper(volumetricsHelper), history(history), counters(counters), event(event), group(group),
      programming(volumetricsHelper.programming),
      ownTarget(groupNumber == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO),
      groupNumber(groupNumber) {}

GroupHeadStateHandler::Input GroupHeadStateHandler::sample() const
{
    // Both panels see the same armed program even if the first group takes the scale this pass.
    const auto &dose = volumetricsHelper.dose;
    const bool weightDosing = event != GroupHeadButtonEvent::CONTINUOUS &&
                              dose.settings().mode == DoseMode::BrewByWeight && dose.ready();
    return {meter.sample(), weightDosing || volumetricsHelper.scale.required(event, groupNumber)};
}

int16_t GroupHeadStateHandler::outputWeight() const
{
    // A STOP can release a shared scale before the other group handles its key.
    if (releasedWeight) return *releasedWeight;
    const auto button = shot.group ? GroupHeadButtonEvent(shot.button) : group.active;
    if (button == GroupHeadButtonEvent::CONTINUOUS)
        return shots::unknownWeight;
    const auto &scale = volumetricsHelper.scale.forGroup(groupNumber);
    if constexpr (groupCount == 2)
    {
        if (!volumetricsHelper.scale.secondaryIdentity() && !scale.owns(groupNumber))
            return shots::unknownWeight;
    }
    return scale.liveWeight(millis());
}

void GroupHeadStateHandler::openShot(const ScaleControl::Channel &scale, FlowMeter::Sample opening, int16_t weight)
{
    // Exclude interrupts during tare and while the opening frame was pending.
    baseline = opening;
    wearSample = baseline;
    // A weight dose that aborted during tare opened no record and left its outcome behind.
    outcome = shots::Outcome::Stopped;
    programmingEntry = false;
    interrupted = false;
    releasedWeight.reset();
    // A calibration or program shot on the other group says nothing about this one.
    const bool ownsScale = scale.owns(groupNumber);
    recording = group.active != GroupHeadButtonEvent::AUTO_BACKFLUSH && !(ownsScale && scale.calibrating());
    shot = {};
    shot.group = uint8_t(groupNumber);
    shot.button = uint8_t(group.active);
    const bool learning = programming.keypad() == ownTarget || (ownsScale && scale.programming());
    shot.flags = (ownsScale ? shots::ByWeight : 0) | (learning ? shots::Programming : 0);
    if (ownsScale)
    {
        shot.targetTenths = scale.lastShotTarget();
        shot.correction = scale.lastShotCorrection();
    }
    shot.targetPulses = timed ? 0 : uint16_t(std::min<uint32_t>(target, UINT16_MAX));
    if (recording)
    {
        shot.id = history.startShot();
        lastWetWeight = weight;
        live.begin(shot.id, weight);
    }
}

void GroupHeadStateHandler::outputsApplied(std::optional<FlowMeter::Sample> wet, std::optional<FlowMeter::Sample> closed,
                                            int16_t weight, bool cutOff)
{
    auto &scale = volumetricsHelper.scale.forGroup(groupNumber);
    if (!shot.group)
    {
        if (wet)
        {
            if (closed)
                // A veto in the opening frame can leave a brief physical interval but no shot.
                counters.groupWear(groupNumber, closed->at - wet->at, closed->count - wet->count);
            else
                openShot(scale, *wet, weight);
        }
        return;
    }
    const auto flow = closed ? *closed : *wet;
    const auto pulses = flow.count - baseline.count;
    counters.groupWear(groupNumber, flow.at - wearSample.at, flow.count - wearSample.count);
    wearSample = flow;
    if (cutOff) weight = lastWetWeight;
    if (recording)
        live.sample({flow.at - baseline.at, pulses, weight}, closed.has_value());
    if (closed)
    {
        finishAppliedPour(scale, weight);
        releasedWeight.reset();
    }
    else if (weight != shots::unknownWeight)
        lastWetWeight = weight;
}

void GroupHeadStateHandler::finishAppliedPour(ScaleControl::Channel &scale, int16_t weight)
{
    const auto pulses = wearSample.count - baseline.count;
    const auto elapsed = timed ? wearSample.at - baseline.at : uint32_t(wearSample.at - baseline.at);
    // Learn only from the applied valve-open interval.
    if (group.phase == Phase::ClosingDose)
    {
        stop();
        volumetricsHelper.queueLearnedDose(activePreset, timed ? elapsed : pulses);
    }
    else if (group.phase == Phase::Settling)
    {
        settledPourMs = elapsed;
    }
    const bool awaitingWeight = (shot.flags & shots::ByWeight) && !scale.settled();
    if (group.phase == Phase::Settling || awaitingWeight)
        scale.confirmClosure(wearSample.at, pulses);
    closeShot(pulses, uint32_t(std::min<uint64_t>(elapsed, UINT32_MAX)), weight, awaitingWeight);
}

void GroupHeadStateHandler::closeShot(uint32_t pulses, uint32_t elapsed, int16_t weight, bool awaitingWeight)
{
    if (recording && !programmingEntry)
        counters.extraction(groupNumber, shot.button, interrupted, elapsed);
    if (recording && elapsed >= shots::minimumMs)
    {
        shot.durationTenths = uint16_t(std::min<uint32_t>(elapsed / 100, UINT16_MAX));
        shot.pulses = uint16_t(std::min<uint32_t>(pulses, UINT16_MAX));
        shot.outcome = uint8_t(outcome);
        if (shot.flags & shots::ByWeight) shot.weight = weight;
        history.submit(shot, awaitingWeight, wearSample.at);
    }
    shot = {};
    recording = false;
}

void GroupHeadStateHandler::saveCompleted()
{
    if (group.phase == Phase::AwaitingSave)
        group.phase = Phase::Idle;
}

void GroupHeadStateHandler::handleState(Input input, uint32_t now)
{
    const auto &scale = volumetricsHelper.scale;
    if (group.phase == Phase::AwaitingSave || group.phase == Phase::ClosingDose)
        return;
    if (event == GroupHeadButtonEvent::CONTINUOUS && group.phase == Phase::Selecting)
    {
        stop();
        appLog("BREW", "Group %d: programming selection canceled", groupNumber);
        return;
    }

    // Handle auto backflush mode
    if (group.washing())
    {
        handleAutoBackflush(now);
        return; // Auto backflush takes priority over normal operations
    }

    if (scale.owns(groupNumber))
    {
        handleScaleDose(input.flow, now);
        return;
    }

    // An active extraction handles this pass even if it reaches its stop condition.
    if (group.open())
        handleExtraction(input.flow);
    else if (event == GroupHeadButtonEvent::AUTO_BACKFLUSH)
    {
        if (!programming.busy())
            startAutoBackflush(now);
    }
    else if (const auto preset = presetFor(event); isPreset(preset) || event == GroupHeadButtonEvent::CONTINUOUS)
        startExtraction(preset, input, now);
}

void GroupHeadStateHandler::handleScaleDose(FlowMeter::Sample flow, uint32_t now)
{
    using Progress = ScaleControl::Progress;
    auto &control = volumetricsHelper.scale;
    auto &scale = control.forGroup(groupNumber);
    const bool cancel = event == GroupHeadButtonEvent::CONTINUOUS && scale.phase() != scale::Phase::Settling;
    auto progress = cancel ? Progress::Abort : scale.progress(activePreset, flow.count - baseline.count, now, volumetricsHelper.dose);
    if (progress == Progress::Reached && scale.programming() && !queueScaleDose())
    {
        control.finishSession(false);
        progress = Progress::Abort;
    }
    if (progress == Progress::Abort)
    {
        interrupted = !cancel || group.active != GroupHeadButtonEvent::CONTINUOUS;
        if (!cancel)
            outcome = shots::Outcome::Aborted;
        if (group.phase == Phase::Settling)
            history.abortSettlement(groupNumber);
        stop();
        appLog("SCALE", "Group %d: weight dose canceled", groupNumber);
    }
    else if (progress == Progress::Running && !group.open())
    {
        group.phase = Phase::Pouring;
    }
    else if (progress == Progress::Settling)
    {
        outcome = shots::Outcome::Target;
        group.phase = Phase::Settling;
    }
    else if (progress == Progress::Reached)
    {
        outcome = shots::Outcome::Target;
        stop();
        if (control.savingForGroup(groupNumber))
            group.phase = Phase::AwaitingSave;
    }
}

bool GroupHeadStateHandler::queueScaleDose()
{
    using diagnostics::ScaleAbort;
    const auto value = timed ? settledPourMs : volumetricsHelper.scale.learned().pulses;
    if (timed ? !value || value > UINT32_MAX : value < 2)
    {
        const auto cause = timed ? ScaleAbort::InvalidDuration : ScaleAbort::NoLearnableFlow;
        diagnostics::journal.record(diagnostics::Code::ScaleAborted, uint8_t(groupNumber), int32_t(cause));
        return false;
    }
    // The scale already owns the reservation through the pending save.
    volumetricsHelper.dose.queueLearnedTarget(activePreset, value);
    return true;
}

void GroupHeadStateHandler::handleExtraction(FlowMeter::Sample flow)
{
    const auto currentPulses = flow.count - baseline.count;
    const auto elapsed = timed ? valveTimeMs() - baseline.at : 0;
    const bool isContinuous = group.active == GroupHeadButtonEvent::CONTINUOUS;
    const bool learning = programming.keypad() == ownTarget;
    if (event == GroupHeadButtonEvent::CONTINUOUS_HELD && isContinuous &&
        volumetricsHelper.dose.settings().mode != DoseMode::BrewByWeight && programming.keypad() == ProgrammingTarget::NONE)
    {
        stop();
        if (!programming.claim(ownTarget))
            return;
        programmingEntry = true;
        appLog("BREW", "Group %d: entered programming mode", groupNumber);
        group.phase = Phase::Selecting;
    }
    else if (event == GroupHeadButtonEvent::CONTINUOUS)
    {
        if (learning)
        {
            // End keypad ownership now so a simultaneous hold on the other group
            // still stops Continuous, without letting it claim programming.
            programming.release(ownTarget);
            programming.claim(ProgrammingTarget::PENDING);
            group.phase = Phase::ClosingDose;
            return;
        }
        if (isContinuous)
            appLog("BREW", "Group %d: stopped continuous extraction at %" PRIu32 " pulses", groupNumber, currentPulses);
        else
        {
            interrupted = true;
            if (timed)
                appLog("BREW", "Group %d: canceled extraction at %" PRIu64 " of %" PRIu32 " ms", groupNumber, elapsed, target);
            else
                appLog("BREW", "Group %d: canceled extraction at %" PRIu32 " of %" PRIu32 " pulses", groupNumber, currentPulses, target);
        }

        stop();
    }
    else if (target && (timed ? elapsed : currentPulses) >= target)
    {
        if (timed)
            appLog("BREW", "Group %d: finished at %" PRIu64 " ms; target: %" PRIu32 "; difference: %" PRIu64,
                   groupNumber, elapsed, target, elapsed - target);
        else
            appLog("BREW", "Group %d: finished at %" PRIu32 " pulses; target: %" PRIu32 "; difference: %" PRIu32,
                   groupNumber, currentPulses, target, currentPulses - target);
        outcome = shots::Outcome::Target;
        stop();
    }
}

telemetry::Group GroupHeadStateHandler::snapshot() const
{
    if (group.washing())
        return {uint8_t(group.active), washCycle, 0, 0};
    telemetry::Group status{uint8_t(group.active), 0, 0, timed ? 0 : target};
    if (group.open())
    {
        const auto flow = meter.sample();
        const auto &scale = volumetricsHelper.scale.forGroup(groupNumber);
        const bool usesPulses = !timed && (scale.owns(groupNumber) ? scale.programming() || scale.calibrating()
                                                                 : group.active != GroupHeadButtonEvent::CONTINUOUS);
        status.current = flow.count - baseline.count;
        status.noFlow = usesPulses && FlowMeter::stalled(baseline, flow);
    }
    return status;
}

void GroupHeadStateHandler::abort()
{
    interrupted = true;
    outcome = shots::Outcome::Aborted;
    stop();
}

const shots::LiveShot &GroupHeadStateHandler::liveShot() const { return live; }

void GroupHeadStateHandler::stop()
{
    if (recording) releasedWeight = outputWeight();
    volumetricsHelper.scale.release(groupNumber);
    programming.release(group.phase == Phase::ClosingDose ? ProgrammingTarget::PENDING : ownTarget);
    stopAutoBackflush();
}

void GroupHeadStateHandler::startScaleExtraction(bool isContinuous, uint32_t now)
{
    auto &scale = volumetricsHelper.scale;
    const auto &settings = volumetricsHelper.dose.settings();
    if (!isContinuous && !settings.targets[unsigned(activePreset)] && !scale.armedWeight())
    {
        appLog("NOTICE", "Group %d: dose %u is unset", groupNumber, unsigned(activePreset) + 1);
        return;
    }
    if constexpr (GROUP_ONE_ACTIVE && GROUP_TWO_ACTIVE)
    {
        if (const auto owner = scale.forGroup(groupNumber).activeGroup(); owner != 0)
        {
            appLog("NOTICE", "Group %d: scale in use by group %u", groupNumber, unsigned(owner));
            return;
        }
    }
    if (!scale.begin(groupNumber, event, now, settings.mode == DoseMode::BrewByWeight))
    {
        diagnostics::journal.record(diagnostics::Code::ScaleUnavailable, uint8_t(groupNumber), int32_t(event));
        appLog("SCALE", "Group %d: weight dose unavailable: scale not ready or saving a result", groupNumber);
        return;
    }
    timed = scale.forGroup(groupNumber).programming() && settings.mode == DoseMode::Timed;
    group.active = event;
    // Reserve the button during physical tare. Keep pump and valve off.
    group.phase = Phase::Taring;
}

void GroupHeadStateHandler::startExtraction(Preset preset, Input input, uint32_t now)
{
    const bool isContinuous = event == GroupHeadButtonEvent::CONTINUOUS;
    activePreset = preset;
    const auto &dose = volumetricsHelper.dose;
    const auto &settings = dose.settings();
    if (!isContinuous && !dose.ready())
        return;
    if (input.requiresScale)
        return startScaleExtraction(isContinuous, now);
    timed = settings.mode == DoseMode::Timed;
    const bool learning = programming.keypad() == ownTarget;
    target = isContinuous || learning ? 0 : settings.targets[unsigned(activePreset)];
    if (isContinuous || learning || target != 0)
    {
        group.active = event;
        group.phase = Phase::Pouring;
        if (isContinuous)
            appLog("BREW", "Group %d: start continuous extraction", groupNumber);
        else if (learning)
            appLog("BREW", "Group %d: learning dose", groupNumber);
        else
            appLog("BREW", "Group %d: start extraction targeting %" PRIu32 " %s", groupNumber, target, timed ? "ms" : "pulses");
    }
    else
        appLog("NOTICE", "Group %d: dose %u is unset", groupNumber, unsigned(activePreset) + 1);
}

void GroupHeadStateHandler::startAutoBackflush(uint32_t now)
{
    if (volumetricsHelper.cleaningStorage() != cleaning::Storage::Ready)
        return;
    appLog("BACKFLUSH", "Group %d: starting auto backflush sequence", groupNumber);
    group.phase = Phase::Washing;
    group.active = GroupHeadButtonEvent::AUTO_BACKFLUSH;
    washSettings = volumetricsHelper.cleaning();
    washCycle = 1;
    washSampledAt = now;
    washRemainingMs = washSettings.pumpMs;
    timed = false;
}

void GroupHeadStateHandler::handleAutoBackflush(uint32_t now)
{
    if (event == GroupHeadButtonEvent::CONTINUOUS)
    {
        appLog("BACKFLUSH", "Group %d: auto backflush canceled", groupNumber);
        stopAutoBackflush();
        return;
    }

    // Consume elapsed time between adjacent loop passes. A phase lasting UINT32_MAX ms
    // can finish after the clock wraps past its start without missing the deadline.
    const uint32_t elapsed = now - washSampledAt;
    washSampledAt = now;
    if (elapsed < washRemainingMs)
    {
        washRemainingMs -= elapsed;
        return;
    }
    if (group.phase == Phase::Paused)
    {
        ++washCycle;
        appLog("BACKFLUSH", "Group %d: pause complete, starting extract phase %d", groupNumber, washCycle);
        group.phase = Phase::Washing;
        washRemainingMs = washSettings.pumpMs;
    }
    else if (washCycle == washSettings.cycles)
    {
        appLog("BACKFLUSH", "Group %d: complete after %d cycles", groupNumber, washCycle);
        counters.backflush(groupNumber);
        stopAutoBackflush();
    }
    else
    {
        appLog("BACKFLUSH", "Group %d: extract phase %d complete, starting pause", groupNumber, washCycle);
        group.phase = Phase::Paused;
        washRemainingMs = washSettings.pauseMs;
    }
}

void GroupHeadStateHandler::stopAutoBackflush()
{
    group = {};
    target = 0;
}
