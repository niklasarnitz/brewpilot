#pragma once

#include "ble/Backflush.h"
#include "ble/Doses.h"
#include "network/Command.h"
#include <stdint.h>

#include "input/ButtonEvents.h"
#include "state/ScaleControl.h"
#include "storage/PreferenceHelper.h"
#include "storage/ShotHistory.h"
#include "storage/VolumetricSettings.h"

class VolumetricsHelper
{
private:
    VolumetricSettings volumetricSettings{};

    uint8_t cycles = backflush::defaultCount;
    bool cyclesStored = false;
    PreferenceHelper &preferenceHelper;
    // Doses learned on the keypad or by weight, by button, until the next flash write.
    struct LearnedDose
    {
        bool queued = false;
        uint32_t pulses = 0;
    };
    LearnedDose learnedDoses[unsigned(GroupHeadButtonEvent::NONE) + 1]{};
    uint32_t pendingTeaMs = 0;
    uint16_t pulsesPerLitre[2]{};
    uint8_t doseRequestId = 0, doseResult = 0;

    uint8_t saveDoses(const doses::Request &request, bool busy);
    void saveSettings();

    void logVolumetricSettings() const;

public:
    ScaleControl scale;
    ShotHistory history;
    explicit VolumetricsHelper(PreferenceHelper &preferenceHelper);

    void setup();

    uint8_t backflushCycles() const;
    backflush::Result saveBackflushCycles(uint8_t count, bool busy);
    void processBackflushSetting(backflush::Mailbox &mailbox, bool busy);

    bool writeFlowMeterSetting(GroupHeadButtonEvent event, uint32_t value);
    void queueLearnedDose(GroupHeadButtonEvent event, uint32_t pulses);
    void queueLearnedTea(uint32_t elapsed);
    // Writes learned doses, tea durations, calibrations and finished shots after the outputs have been
    // applied. While a group valve is open they wait in RAM, because a flash write delays flow-meter pulses.
    void saveLearnedDose(bool groupValveOpen);

    void configureDoses(const doses::Request &request, bool busy);
    doses::Status doseStatus() const;
    // A Home Assistant change, applied like the matching BLE write.
    void apply(const network::Command &command, bool busy);

    bool writeTeaWaterSetting(uint32_t value);

    uint32_t getFlowMeterSetting(GroupHeadButtonEvent key) const;

    uint32_t getTeaWaterSetting() const;
};
