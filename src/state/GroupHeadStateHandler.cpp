#include "state/GroupHeadStateHandler.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include <algorithm>
#include <inttypes.h>

GroupHeadStateHandler::GroupHeadStateHandler(bool &isExtracting, GroupHeadButtonEvent &activeButton,
                                             const GroupHeadButtonEvent &event, VolumetricsHelper &volumetricsHelper,
                                             ShotHistory &history, ProgrammingTarget &programmingTarget, int groupNumber)
    : volumetricsHelper(volumetricsHelper), history(history), event(event), isExtracting(isExtracting), programmingTarget(programmingTarget),
      ownTarget(groupNumber == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO),
      activeButton(activeButton), groupNumber(groupNumber) {}

void GroupHeadStateHandler::handleState()
{
    update();
    auto &scale = volumetricsHelper.scale;
    const uint32_t now = millis();
    if (isExtracting && !wasExtracting && !shot.group)
    {
        // The first time water flows in this operation: start a shot record.
        openedAt = now;
        // A weight dose that aborted during tare opened no record and left its outcome behind.
        outcome = shots::Outcome::Stopped;
        // A calibration or program shot on the other group says nothing about this one.
        const bool ownsScale = scale.owns(groupNumber);
        recording = activeButton != GroupHeadButtonEvent::AUTO_BACKFLUSH && !(ownsScale && scale.calibrating());
        shot = {};
        shot.group = uint8_t(groupNumber);
        shot.button = uint8_t(activeButton);
        const bool programming = programmingTarget == ownTarget || (ownsScale && scale.programming());
        shot.flags = (ownsScale ? shots::ByWeight : 0) | (programming ? shots::Programming : 0);
        shot.targetPulses = programming ? 0 : uint16_t(std::min<uint32_t>(targetPulses, UINT16_MAX));
    }
    if (!isExtracting && wasExtracting)
    {
        shot.durationTenths = uint16_t(std::min<uint32_t>((now - openedAt) / 100, UINT16_MAX));
        shot.pulses = uint16_t(std::min<uint32_t>(pulseCounter.load() - pulsesAtStart, UINT16_MAX));
    }
    if (activeButton == GroupHeadButtonEvent::NONE && shot.group)
    {
        if (recording && shot.durationTenths * 100u >= shots::minimumMs)
        {
            shot.outcome = uint8_t(outcome);
            if (shot.flags & shots::ByWeight)
            {
                shot.targetTenths = scale.lastShotTarget();
                shot.correction = scale.lastShotCorrection();
            }
            history.submit(shot);
        }
        shot = {};
        outcome = shots::Outcome::Stopped;
    }
    // A stop between passes, such as abort(), still closes this shot on the next pass.
    wasExtracting = isExtracting;
}

void GroupHeadStateHandler::update()
{
    auto &scale = volumetricsHelper.scale;
    if (event == GroupHeadButtonEvent::CONTINUOUS && programmingTarget == ownTarget &&
        !isExtracting)
    {
        stop();
        appLog("BREW", "Group %d: programming selection canceled", groupNumber);
        return;
    }

    // Handle auto backflush mode
    if (isAutoBackflushing)
    {
        handleAutoBackflush();
        return; // Auto backflush takes priority over normal operations
    }

    const uint32_t totalPulses = pulseCounter.load();
    if (scale.owns(groupNumber))
    {
        handleScaleDose(totalPulses);
        return;
    }

    // An active extraction handles this pass even if it reaches its stop condition.
    if (isExtracting)
        handleExtraction(totalPulses - pulsesAtStart);
    else if (event == GroupHeadButtonEvent::AUTO_BACKFLUSH)
    {
        // Once the scale releases its group, a learned result can still be waiting for flash.
        if (programmingTarget == ProgrammingTarget::NONE && !scale.savingForGroup(groupNumber))
            startAutoBackflush();
    }
    else if (event != GroupHeadButtonEvent::NONE && event != GroupHeadButtonEvent::CONTINUOUS_HELD)
        startExtraction(totalPulses);
}

void GroupHeadStateHandler::handleScaleDose(uint32_t totalPulses)
{
    using Progress = ScaleControl::Progress;
    auto &scale = volumetricsHelper.scale;
    const bool cancel = event == GroupHeadButtonEvent::CONTINUOUS && scale.phase() != scale::Phase::Settling;
    if (const auto progress = cancel ? Progress::Abort : scale.progress(activeButton, totalPulses - pulsesAtStart);
        progress == Progress::Abort)
    {
        if (!cancel)
            outcome = shots::Outcome::Aborted;
        stop();
        appLog("SCALE", "Group %d: weight dose canceled", groupNumber);
    }
    else if (progress == Progress::Running && !isExtracting)
    {
        pulsesAtStart = totalPulses;
        isExtracting = true;
    }
    else if (progress == Progress::Settling)
        isExtracting = false;
    else if (progress == Progress::Reached)
    {
        outcome = shots::Outcome::Target;
        stop();
    }
}

void GroupHeadStateHandler::handleExtraction(uint32_t currentPulses)
{
    const bool isContinuous = activeButton == GroupHeadButtonEvent::CONTINUOUS;
    const bool learning = programmingTarget == ownTarget;
    bool noPulse = false;
    if constexpr (FLOWMETERS_ACTIVE)
    {
        // Backflush and weight doses never get here; continuous shots are exempt below.
        const uint32_t now = millis();
        if (currentPulses != lastPulseCount)
        {
            lastPulseCount = currentPulses;
            lastPulseAt = now;
        }
        noPulse = !isContinuous && uint32_t(now - lastPulseAt) >= machineConfig.noPulseLimitMs;
    }
    if (event == GroupHeadButtonEvent::CONTINUOUS_HELD && isContinuous && programmingTarget == ProgrammingTarget::NONE)
    {
        stop();
        if (volumetricsHelper.scale.reservesProgramming() || volumetricsHelper.hasPendingDose())
            return;
        appLog("BREW", "Group %d: entered programming mode", groupNumber);
        programmingTarget = ownTarget;
    }
    // A stale learning shot must abort without learning, even if STOP arrives on this pass.
    else if (event == GroupHeadButtonEvent::CONTINUOUS && !(learning && noPulse))
    {
        isExtracting = false;
        if (learning)
        {
            // Written to flash by the loop after the valve has closed.
            volumetricsHelper.queueLearnedDose(activeButton, currentPulses);
            appLog("BREW", "Group %d: left programming mode", groupNumber);
        }
        else if (isContinuous)
            appLog("BREW", "Group %d: stopped continuous extraction at %" PRIu32 " pulses", groupNumber, currentPulses);
        else
            appLog("BREW", "Group %d: canceled extraction at %" PRIu32 " of %" PRIu32 " pulses", groupNumber, currentPulses, targetPulses);

        stop();
    }
    else if (!learning && !isContinuous && currentPulses >= targetPulses)
    {
        isExtracting = false;
        appLog("BREW", "Group %d: finished at %" PRIu32 " pulses; target: %" PRIu32 "; difference: %" PRIu32,
               groupNumber, currentPulses, targetPulses, currentPulses - targetPulses);
        outcome = shots::Outcome::Target;
        stop();
    }
    else if (noPulse)
    {
        // A dead flow meter or an empty tank. A learning shot saves nothing.
        appLog("BREW", "Group %d: no flow-meter pulse for %u s at %" PRIu32 " pulses; stopped", groupNumber,
               unsigned(machineConfig.noPulseLimitMs / 1000), currentPulses);
        abort();
    }
}

telemetry::Group GroupHeadStateHandler::snapshot() const
{
    if (isAutoBackflushing)
        return {uint8_t(activeButton), uint8_t(autoBackflushCycle / 2 + 1), 0, 0};
    const uint32_t current = isExtracting ? pulseCounter.load() - pulsesAtStart : 0;
    return {uint8_t(activeButton), 0, current, programmingTarget == ownTarget ? 0 : targetPulses};
}

void IRAM_ATTR GroupHeadStateHandler::flowMeterPulseInterrupt()
{
    pulseCounter.fetch_add(1);
}

void GroupHeadStateHandler::abort()
{
    outcome = shots::Outcome::Aborted;
    stop();
}

void GroupHeadStateHandler::stop()
{
    volumetricsHelper.scale.release(groupNumber);
    stopAutoBackflush();
    if (programmingTarget == ownTarget)
        programmingTarget = ProgrammingTarget::NONE;
}

void GroupHeadStateHandler::startExtraction(uint32_t totalPulses)
{
    const bool isContinuous = event == GroupHeadButtonEvent::CONTINUOUS;
    if (!isContinuous && !volumetricsHelper.scale.dosingAllowed())
        return;
    if (auto &scale = volumetricsHelper.scale; scale.required(event, groupNumber))
    {
        if (!scale.begin(groupNumber, event))
        {
            appLog("SCALE", "Group %d: weight dose unavailable: scale not ready, in use or saving a result", groupNumber);
            return;
        }
        targetPulses = 0;
        activeButton = event;
        // Reserve the button during physical tare. Keep pump and valve off.
        return;
    }
    targetPulses = isContinuous ? 0 : volumetricsHelper.getFlowMeterSetting(event);

    if (isContinuous || targetPulses != 0 || programmingTarget == ownTarget)
    {
        pulsesAtStart = totalPulses;
        lastPulseCount = 0;
        lastPulseAt = millis();
        activeButton = event;
        isExtracting = true;
        if (isContinuous)
            appLog("BREW", "Group %d: start continuous extraction", groupNumber);
        else
            appLog("BREW", "Group %d: start extraction targeting %" PRIu32 " pulses", groupNumber, targetPulses);
    }
}

void GroupHeadStateHandler::startAutoBackflush()
{
    appLog("BACKFLUSH", "Group %d: starting auto backflush sequence", groupNumber);
    isAutoBackflushing = true;
    activeButton = GroupHeadButtonEvent::AUTO_BACKFLUSH;
    autoBackflushCycle = 0;
    autoBackflushStartTime = millis();
    isExtracting = true; // Start with extraction
    targetPulses = 0;
}

void GroupHeadStateHandler::handleAutoBackflush()
{
    if (event == GroupHeadButtonEvent::CONTINUOUS)
    {
        appLog("BACKFLUSH", "Group %d: auto backflush canceled", groupNumber);
        stopAutoBackflush();
        return;
    }

    const auto elapsed = uint32_t(millis() - autoBackflushStartTime);
    int cyclePosition = autoBackflushCycle % 2; // 0 = extract, 1 = pause

    int currentCycle = (autoBackflushCycle / 2) + 1;
    if (cyclePosition == 0) // Extract phase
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
                isExtracting = false;
                autoBackflushCycle++;
                autoBackflushStartTime = millis();
            }
        }
    }
    else // Pause phase
    {
        if (elapsed >= PAUSE_DURATION_MS)
        {
            appLog("BACKFLUSH", "Group %d: pause complete, starting extract phase %d", groupNumber, currentCycle + 1);
            isExtracting = true;
            autoBackflushCycle++;
            autoBackflushStartTime = millis();
        }
    }
}

void GroupHeadStateHandler::stopAutoBackflush()
{
    activeButton = GroupHeadButtonEvent::NONE;
    isAutoBackflushing = false;
    autoBackflushCycle = 0;
    isExtracting = false;
    targetPulses = 0;
}
