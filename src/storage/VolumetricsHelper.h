#pragma once

#include <array>
#include <stdint.h>

#include "input/ButtonEvents.h"
#include "state/ScaleControl.h"
#include "storage/CleaningSettings.h"
#include "storage/DoseControl.h"
#include "storage/PreferenceHelper.h"

class VolumetricsHelper
{
private:
    uint32_t teaWaterMilliseconds = 0;

    cleaning::Settings cleaningSettings{};
    PreferenceHelper::Read cleaningRead = PreferenceHelper::Read::Missing;
    uint32_t settingsLoadAttempt = 0;
    bool teaLoadPending = false;
    PreferenceHelper &preferenceHelper;
    uint32_t pendingTeaMs = 0;

    void readCleaningSettings();
    cleaning::Result saveCleaningSettings(const cleaning::Settings &settings);
    void readPendingTea();

    void logDoseSettings() const;

public:
    Programming programming;
    ScaleControl scale{programming};
    DoseControl dose{preferenceHelper, programming, scale};
    explicit VolumetricsHelper(PreferenceHelper &preferenceHelper);

    void setup();
    void recoverSettings(); // Call only when idle.

    const cleaning::Settings &cleaning() const;
    cleaning::Storage cleaningStorage() const;
    cleaning::Result editCleaning(uint8_t mask, const cleaning::Settings &values, bool busy);
    cleaning::Result repairCleaning(const cleaning::Settings &settings, bool busy);

    void queueLearnedDose(Preset preset, uint64_t value);
    void queueLearnedTea(uint32_t elapsed);
    // Learned settings wait in RAM until all water outputs are off.
    void saveLearnedSettings();

    bool scaleEnabled() const;
    uint8_t teach(scale::Program command, uint16_t weight, bool blocked);
    scale::Activity activity(bool updatingFirmware) const;

    bool writeTeaWaterSetting(uint32_t value);

    uint32_t getFlowMeterSetting(GroupHeadButtonEvent key) const;

    uint32_t getTeaWaterSetting() const;
};
