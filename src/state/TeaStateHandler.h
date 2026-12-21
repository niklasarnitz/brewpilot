#pragma once

#include <stdint.h>

#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/VolumetricsHelper.h"

class TeaStateHandler
{
private:
    const ButtonEvent &buttons;
    bool &isExtractingTeaWater;

    VolumetricsHelper &volumetricsHelper;

    bool wasReleased = true;
    bool stopOnly = false;
    uint32_t previousSetting = 0;
    uint32_t lastSample = 0;
    uint32_t duration = 0;
    uint64_t elapsed = 0;

public:
    TeaStateHandler(const ButtonEvent &buttons, State &state, VolumetricsHelper &volumetricsHelper);

    void stop();
    void handleState(uint32_t now);
};
