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

    VolumetricsHelper &volumetricsHelper;

    uint32_t startTime = 0;
    uint32_t duration = 0;

public:
    TeaStateHandler(const ButtonEventType &event, State &state, VolumetricsHelper &volumetricsHelper);

    void stop();
    void handleState(uint32_t now);
};
