#pragma once

#include "ble/Backflush.h"
#include <stdint.h>

#include "input/ButtonEvents.h"
#include "state/ScaleControl.h"
#include "storage/PreferenceHelper.h"
#include "storage/VolumetricSettings.h"

class VolumetricsHelper
{
private:
    VolumetricSettings volumetricSettings{};

    uint8_t cycles = backflush::defaultCount;
    bool cyclesStored = false;
    PreferenceHelper &preferenceHelper;
    GroupHeadButtonEvent pendingDose = GroupHeadButtonEvent::NONE;
    uint32_t pendingPulses = 0;
    uint32_t pendingTeaMs = 0;

    void logVolumetricSettings() const;

public:
    ScaleControl scale;
    explicit VolumetricsHelper(PreferenceHelper &preferenceHelper);

    void setup();

    uint8_t backflushCycles() const;
    backflush::Result saveBackflushCycles(uint8_t count, bool busy);
    void processBackflushSetting(backflush::Mailbox &mailbox, bool busy);

    bool writeFlowMeterSetting(GroupHeadButtonEvent event, uint32_t value);
    void queueLearnedDose(GroupHeadButtonEvent event, uint32_t pulses);
    void queueLearnedTea(uint32_t elapsed);
    void saveLearnedDose();

    bool writeTeaWaterSetting(uint32_t value);

    uint32_t getFlowMeterSetting(GroupHeadButtonEvent key) const;

    uint32_t getTeaWaterSetting() const;
};
