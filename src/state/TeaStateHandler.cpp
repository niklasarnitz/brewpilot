#include "state/TeaStateHandler.h"

#include "Log.h"

TeaStateHandler::TeaStateHandler(const ButtonEventType &event, bool &isExtractingTeaWater, VolumetricsHelper &volumetricsHelper,
                                 ProgrammingTarget &programmingTarget)
    : event(event),
      isExtractingTeaWater(isExtractingTeaWater),
      programmingTarget(programmingTarget),
      volumetricsHelper(volumetricsHelper) {}

void TeaStateHandler::handleState()
{
    if (event == ButtonEventType::BUTTON_HELD && programmingTarget == ProgrammingTarget::NONE)
    {
        isExtractingTeaWater = false;
        programmingTarget = ProgrammingTarget::TEA;
        appLog("TEA", "Entered programming; press Tea to start learning");
        return;
    }

    if (isExtractingTeaWater)
    {
        const auto elapsed = uint32_t(millis() - startTime);
        if (event == ButtonEventType::BUTTON_PRESSED)
        {
            if (programmingTarget == ProgrammingTarget::TEA)
            {
                volumetricsHelper.queueLearnedTea(elapsed);
                programmingTarget = ProgrammingTarget::NONE;
            }

            isExtractingTeaWater = false;
        }

        else if (programmingTarget != ProgrammingTarget::TEA && elapsed >= duration)
        {
            appLog("TEA", "Stop extracting");
            isExtractingTeaWater = false;
        }
    }
    else if ((volumetricsHelper.getTeaWaterSetting() != 0 || programmingTarget == ProgrammingTarget::TEA) &&
             event == ButtonEventType::BUTTON_PRESSED)
    {
        appLog("TEA", "Start extracting");
        duration = volumetricsHelper.getTeaWaterSetting();
        isExtractingTeaWater = true;
        startTime = millis();
    }
}
