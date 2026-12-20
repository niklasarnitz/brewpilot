#include "state/GroupHeadStateHandler.h"

#include "Log.h"
#include <algorithm>
#include <inttypes.h>

GroupHeadStateHandler::GroupHeadStateHandler(GroupState &group, const GroupHeadButtonEvent &event,
                                             VolumetricsHelper &volumetricsHelper, ShotHistory &history, int groupNumber)
    : volumetricsHelper(volumetricsHelper), history(history), event(event), group(group), programming(volumetricsHelper.programming),
      ownTarget(groupNumber == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO),
      groupNumber(groupNumber) {}

GroupHeadStateHandler::Input GroupHeadStateHandler::sample() const
{
    // Both panels see the same armed program even if the first group takes the scale this pass.
    return {meter.sample(), volumetricsHelper.scale.required(event, groupNumber)};
}

void GroupHeadStateHandler::outputsApplied()
{
    auto &scale = volumetricsHelper.scale;
    if (group.open() && !shot.group)
    {
        // Exclude interrupts during tare and while the opening frame was pending.
        baseline = meter.sample();
        // A weight dose that aborted during tare opened no record and left its outcome behind.
        outcome = shots::Outcome::Stopped;
        // A calibration or program shot on the other group says nothing about this one.
        const bool ownsScale = scale.owns(groupNumber);
        recording = group.active != GroupHeadButtonEvent::AUTO_BACKFLUSH && !(ownsScale && scale.calibrating());
        shot = {};
        shot.group = uint8_t(groupNumber);
        shot.button = uint8_t(group.active);
        const bool learning = programming.keypad() == ownTarget || (ownsScale && scale.programming());
        shot.flags = (ownsScale ? shots::ByWeight : 0) | (learning ? shots::Programming : 0);
        shot.targetPulses = learning ? 0 : uint16_t(std::min<uint32_t>(targetPulses, UINT16_MAX));
    }
    else if (!group.open() && shot.group)
    {
        const auto flow = meter.sample();
        // Keep the reservation until the closing frame confirms the whole flow interval.
        if (group.phase == Phase::ClosingDose || group.phase == Phase::Settling)
        {
            if (FlowMeter::stalled(baseline, flow))
            {
                outcome = shots::Outcome::Aborted;
                stop();
            }
            else if (group.phase == Phase::ClosingDose)
            {
                const auto dose = group.active;
                stop();
                volumetricsHelper.queueLearnedDose(dose, flow.count - baseline.count);
            }
            else
                scale.confirmClosure(flow.at, flow.count - baseline.count);
        }
        closeShot(flow);
    }
}

void GroupHeadStateHandler::closeShot(FlowMeter::Sample flow)
{
    const auto elapsed = flow.at - baseline.at;
    if (recording && elapsed >= shots::minimumMs)
    {
        shot.durationTenths = uint16_t(std::min<uint32_t>(elapsed / 100, UINT16_MAX));
        shot.pulses = uint16_t(std::min<uint32_t>(flow.count - baseline.count, UINT16_MAX));
        shot.outcome = uint8_t(outcome);
        if (shot.flags & shots::ByWeight)
        {
            shot.targetTenths = volumetricsHelper.scale.lastShotTarget();
            shot.correction = volumetricsHelper.scale.lastShotCorrection();
        }
        history.submit(shot);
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
    auto &scale = volumetricsHelper.scale;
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
    else if (event != GroupHeadButtonEvent::NONE && event != GroupHeadButtonEvent::CONTINUOUS_HELD)
        startExtraction(input, now);
}

void GroupHeadStateHandler::handleScaleDose(FlowMeter::Sample flow, uint32_t now)
{
    using Progress = ScaleControl::Progress;
    auto &scale = volumetricsHelper.scale;
    // Only learning needs pulses. A gap beats a cutoff, but settlement is dry.
    const bool stalled = group.open() && (scale.programming() || scale.calibrating()) && FlowMeter::stalled(baseline, flow);
    const bool cancel = event == GroupHeadButtonEvent::CONTINUOUS && scale.phase() != scale::Phase::Settling;
    if (const auto progress = stalled || cancel ? Progress::Abort : scale.progress(group.active, flow.count - baseline.count, now);
        progress == Progress::Abort)
    {
        if (stalled || !cancel)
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
        if (scale.savingForGroup(groupNumber))
            group.phase = Phase::AwaitingSave;
    }
}

void GroupHeadStateHandler::handleExtraction(FlowMeter::Sample flow)
{
    const auto currentPulses = flow.count - baseline.count;
    const bool isContinuous = group.active == GroupHeadButtonEvent::CONTINUOUS;
    const bool learning = programming.keypad() == ownTarget;
    // An expired gap wins over a late target pulse and over a learning STOP.
    if (!isContinuous && FlowMeter::stalled(baseline, flow))
    {
        outcome = shots::Outcome::Aborted;
        stop();
        appLog("BREW", "Group %d: flow-meter timeout at %" PRIu32 " pulses", groupNumber, currentPulses);
        return;
    }
    if (event == GroupHeadButtonEvent::CONTINUOUS_HELD && isContinuous && programming.keypad() == ProgrammingTarget::NONE)
    {
        stop();
        if (!programming.claim(ownTarget))
            return;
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
        else if (isContinuous)
            appLog("BREW", "Group %d: stopped continuous extraction at %" PRIu32 " pulses", groupNumber, currentPulses);
        else
            appLog("BREW", "Group %d: canceled extraction at %" PRIu32 " of %" PRIu32 " pulses", groupNumber, currentPulses, targetPulses);

        stop();
    }
    else if (!learning && !isContinuous && currentPulses >= targetPulses)
    {
        appLog("BREW", "Group %d: finished at %" PRIu32 " pulses; target: %" PRIu32 "; difference: %" PRIu32,
               groupNumber, currentPulses, targetPulses, currentPulses - targetPulses);
        outcome = shots::Outcome::Target;
        stop();
    }
}

telemetry::Group GroupHeadStateHandler::snapshot() const
{
    if (group.washing())
        return {uint8_t(group.active), uint8_t(autoBackflushCycle / 2 + 1), 0, 0};
    const uint32_t current = group.open() ? meter.sample().count - baseline.count : 0;
    return {uint8_t(group.active), 0, current, programming.keypad() == ownTarget ? 0 : targetPulses};
}

void IRAM_ATTR GroupHeadStateHandler::flowMeterPulseInterrupt()
{
    meter.pulse();
}

void GroupHeadStateHandler::abort()
{
    outcome = shots::Outcome::Aborted;
    stop();
}

void GroupHeadStateHandler::stop()
{
    volumetricsHelper.scale.release(groupNumber);
    programming.release(group.phase == Phase::ClosingDose ? ProgrammingTarget::PENDING : ownTarget);
    stopAutoBackflush();
}

void GroupHeadStateHandler::startExtraction(Input input, uint32_t now)
{
    const bool isContinuous = event == GroupHeadButtonEvent::CONTINUOUS;
    if (!isContinuous && !volumetricsHelper.scale.dosingAllowed())
        return;
    if (input.requiresScale)
    {
        if (!volumetricsHelper.scale.begin(groupNumber, event, now))
        {
            appLog("SCALE", "Group %d: weight dose unavailable: scale not ready, in use or saving a result", groupNumber);
            return;
        }
        targetPulses = 0;
        group.active = event;
        group.phase = Phase::Taring;
        // Reserve the button during physical tare. Keep pump and valve off.
        return;
    }
    targetPulses = isContinuous ? 0 : volumetricsHelper.getFlowMeterSetting(event);

    if (isContinuous || targetPulses != 0 || programming.keypad() == ownTarget)
    {
        group.active = event;
        group.phase = Phase::Pouring;
        if (isContinuous)
            appLog("BREW", "Group %d: start continuous extraction", groupNumber);
        else
            appLog("BREW", "Group %d: start extraction targeting %" PRIu32 " pulses", groupNumber, targetPulses);
    }
}

void GroupHeadStateHandler::startAutoBackflush(uint32_t now)
{
    appLog("BACKFLUSH", "Group %d: starting auto backflush sequence", groupNumber);
    group.phase = Phase::Washing;
    group.active = GroupHeadButtonEvent::AUTO_BACKFLUSH;
    autoBackflushCycle = 0;
    autoBackflushStartTime = now;
    targetPulses = 0;
}

void GroupHeadStateHandler::handleAutoBackflush(uint32_t now)
{
    if (event == GroupHeadButtonEvent::CONTINUOUS)
    {
        appLog("BACKFLUSH", "Group %d: auto backflush canceled", groupNumber);
        stopAutoBackflush();
        return;
    }

    const auto elapsed = now - autoBackflushStartTime;

    int currentCycle = (autoBackflushCycle / 2) + 1;
    if (group.phase == Phase::Washing)
    {
        if (elapsed >= EXTRACT_DURATION_MS)
        {
            if (currentCycle >= volumetricsHelper.backflushCycles())
            {
                appLog("BACKFLUSH", "Group %d: complete after %d cycles", groupNumber, currentCycle);
                stopAutoBackflush();
            }
            else
            {
                appLog("BACKFLUSH", "Group %d: extract phase %d complete, starting pause", groupNumber, currentCycle);
                group.phase = Phase::Paused;
                autoBackflushCycle++;
                autoBackflushStartTime = now;
            }
        }
    }
    else // Pause phase
    {
        if (elapsed >= PAUSE_DURATION_MS)
        {
            appLog("BACKFLUSH", "Group %d: pause complete, starting extract phase %d", groupNumber, currentCycle + 1);
            group.phase = Phase::Washing;
            autoBackflushCycle++;
            autoBackflushStartTime = now;
        }
    }
}

void GroupHeadStateHandler::stopAutoBackflush()
{
    group = {};
    autoBackflushCycle = 0;
    targetPulses = 0;
}
