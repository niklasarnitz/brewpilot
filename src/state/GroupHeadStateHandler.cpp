#include "state/GroupHeadStateHandler.h"

#include "Log.h"
#include <inttypes.h>

GroupHeadStateHandler::GroupHeadStateHandler(bool &isExtracting, GroupHeadButtonEvent &activeButton,
                                             const GroupHeadButtonEvent &event, VolumetricsHelper &volumetricsHelper,
                                             ProgrammingTarget &programmingTarget, int groupNumber)
    : volumetricsHelper(volumetricsHelper), event(event), isExtracting(isExtracting), programmingTarget(programmingTarget),
      ownTarget(groupNumber == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO),
      activeButton(activeButton), groupNumber(groupNumber) {}

void GroupHeadStateHandler::handleState()
{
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
    const uint32_t currentPulses = totalPulses - pulsesAtStart;

    auto &scale = volumetricsHelper.scale;
    if (scale.owns(groupNumber))
    {
        const auto progress = event == GroupHeadButtonEvent::CONTINUOUS ? ScaleControl::Progress::Abort :
                              scale.progress(activeButton, currentPulses);
        if (progress == ScaleControl::Progress::Abort)
        {
            stop();
            appLog("SCALE", "Group %d: weight dose canceled", groupNumber);
        }
        else if (progress == ScaleControl::Progress::Running && !isExtracting)
        {
            pulsesAtStart = totalPulses;
            isExtracting = true;
        }
        else if (progress == ScaleControl::Progress::Settling)
            isExtracting = false;
        else if (progress == ScaleControl::Progress::Reached)
        {
            if (scale.learnedPulses())
                volumetricsHelper.queueLearnedDose(activeButton, scale.learnedPulses());
            stop();
        }
        return;
    }

    // Check for auto backflush activation
    if (event == GroupHeadButtonEvent::AUTO_BACKFLUSH && programmingTarget == ProgrammingTarget::NONE)
    {
        startAutoBackflush();
        return;
    }

    // Normal extraction handling
    if (isExtracting)
    {
        const bool isContinuous = activeButton == GroupHeadButtonEvent::CONTINUOUS;
        if (event == GroupHeadButtonEvent::CONTINUOUS_HELD && isContinuous && programmingTarget == ProgrammingTarget::NONE)
        {
            stop();
            appLog("BREW", "Group %d: entered programming mode", groupNumber);
            programmingTarget = ownTarget;
        }
        else if (event == GroupHeadButtonEvent::CONTINUOUS)
        {
            isExtracting = false;

            if (programmingTarget == ownTarget)
            {
                // Written to flash by the loop after the valve has closed.
                volumetricsHelper.queueLearnedDose(activeButton, currentPulses);
                appLog("BREW", "Group %d: left programming mode", groupNumber);
            }
            else
            {
                if (isContinuous)
                    appLog("BREW", "Group %d: stopped continuous extraction at %" PRIu32 " pulses", groupNumber, currentPulses);
                else
                    appLog("BREW", "Group %d: canceled extraction at %" PRIu32 " of %" PRIu32 " pulses", groupNumber, currentPulses, targetPulses);
            }

            stop();
        }
        else if (programmingTarget != ownTarget && !isContinuous && currentPulses >= targetPulses)
        {
            isExtracting = false;

            appLog("BREW", "Group %d: finished at %" PRIu32 " pulses; target: %" PRIu32 "; difference: %" PRIu32,
                   groupNumber, currentPulses, targetPulses, currentPulses - targetPulses);

            stop();
        }
    }
    else if (event != GroupHeadButtonEvent::NONE && event != GroupHeadButtonEvent::CONTINUOUS_HELD && event != GroupHeadButtonEvent::AUTO_BACKFLUSH)
    {
        startExtraction(totalPulses);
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
    auto &scale = volumetricsHelper.scale;
    if (scale.required(event))
    {
        if (!scale.begin(groupNumber))
        {
            appLog("SCALE", "Group %d: weight dose unavailable: scale not ready or in use", groupNumber);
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
