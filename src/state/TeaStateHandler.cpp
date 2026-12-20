#include "state/TeaStateHandler.h"

#include "Log.h"

TeaStateHandler::TeaStateHandler(const ButtonEventType &event, State &state, VolumetricsHelper &volumetricsHelper)
    : event(event),
      isExtractingTeaWater(state.isExtractingTeaWater),
      volumetricsHelper(volumetricsHelper) {}

void TeaStateHandler::stop()
{
    isExtractingTeaWater = false;
    volumetricsHelper.programming.release(ProgrammingTarget::TEA);
}

void TeaStateHandler::handleState(uint32_t now)
{
    auto &programming = volumetricsHelper.programming;
    if (event == ButtonEventType::BUTTON_HELD && programming.claim(ProgrammingTarget::TEA))
    {
        isExtractingTeaWater = false;
        appLog("TEA", "Entered programming; press Tea to start learning");
        return;
    }

    const bool learning = programming.keypad() == ProgrammingTarget::TEA;
    if (isExtractingTeaWater)
    {
        const auto elapsed = now - startTime;
        if (event == ButtonEventType::BUTTON_PRESSED)
        {
            stop();
            if (learning)
                volumetricsHelper.queueLearnedTea(elapsed);
        }

        else if (!learning && elapsed >= duration)
        {
            appLog("TEA", "Stop extracting");
            isExtractingTeaWater = false;
        }
    }
    else if ((volumetricsHelper.getTeaWaterSetting() != 0 || learning) &&
             event == ButtonEventType::BUTTON_PRESSED)
    {
        appLog("TEA", "Start extracting");
        duration = volumetricsHelper.getTeaWaterSetting();
        isExtractingTeaWater = true;
        startTime = now;
    }
}
