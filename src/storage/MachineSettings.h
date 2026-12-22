#pragma once

#include "input/ButtonEvents.h"
#include "state/ScaleControl.h"
#include "storage/CleaningControl.h"
#include "storage/DoseControl.h"
#include "storage/PreferenceHelper.h"
#include "storage/TeaControl.h"

// The settings a user can edit or teach, and the reservation their keypad and scale sessions share.
class MachineSettings
{
    PreferenceHelper &preferences;

    void logDoses() const;

public:
    explicit MachineSettings(PreferenceHelper &preferences);

    Programming programming;
    ScaleControl scale;
    DoseControl dose;
    CleaningControl cleaning;
    TeaControl tea;

    void setup();
    // Rereads records that were unavailable and saves learned corrections. Call only when idle.
    void maintain();

    void queueLearnedDose(Preset preset, uint64_t value);
    void queueLearnedTea(uint32_t elapsed);
    // Learned settings wait in RAM until all water outputs are off.
    void saveLearned();

    // Whether anything needs a connected scale.
    bool scaleEnabled() const;
};
