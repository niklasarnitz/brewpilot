#pragma once

#include <stdint.h>

#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/VolumetricsHelper.h"

class TeaStateHandler
{
private:
    const ButtonEventType &event;
    bool &isExtractingTeaWater;
    ProgrammingTarget &programmingTarget;

    VolumetricsHelper &volumetricsHelper;

    uint32_t startTime = 0;
    uint32_t duration = 0;

public:
    TeaStateHandler(const ButtonEventType &event, bool &isExtractingTeaWater, VolumetricsHelper &volumetricsHelper,
                    ProgrammingTarget &programmingTarget);

    void handleState();
};
