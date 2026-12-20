#pragma once

#include "ble/Backflush.h"
#include "ble/Doses.h"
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
    // Doses learned on the keypad, by button, until the next flash write.
    struct LearnedDose
    {
        bool queued = false;
        uint32_t pulses = 0;
    };
    LearnedDose learnedDoses[unsigned(GroupHeadButtonEvent::NONE) + 1]{};
    uint32_t pendingTeaMs = 0;
    uint16_t pulsesPerLitre[2]{};
    uint8_t doseRequestId = 0, doseResult = 0;

    bool commitDoses(const DoseValues &values);
    uint8_t saveDoses(const doses::Request &request, bool busy);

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
    bool hasPendingDose() const;
    void queueLearnedTea(uint32_t elapsed);
    // Writes learned doses, tea durations and calibrations to flash. Call only while no group valve is open:
    // until then they wait in RAM, because a flash write delays flow-meter pulses.
    void saveLearnedSettings();

    void configureDoses(const doses::Request &request, bool busy);
    // Saves the dose of button 0-3 alone, whatever the other three hold; returns the BLE result code.
    uint8_t setDose(unsigned index, uint32_t pulses, bool busy);
    doses::Status doseStatus() const;

    bool writeTeaWaterSetting(uint32_t value);

    uint32_t getFlowMeterSetting(GroupHeadButtonEvent key) const;

    uint32_t getTeaWaterSetting() const;
};
