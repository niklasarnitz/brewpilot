#pragma once

#include "ble/Doses.h"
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
    static constexpr std::array perLitreKeys{PreferenceKey::PulsesPerLitreGroupOne, PreferenceKey::PulsesPerLitreGroupTwo};
    static constexpr auto calibrationSlots = perLitreKeys.size();

    uint32_t teaWaterMilliseconds = 0;

    cleaning::Settings cleaningSettings{};
    PreferenceHelper::Read cleaningRead = PreferenceHelper::Read::Missing;
    uint32_t settingsLoadAttempt = 0;
    bool teaLoadPending = false;
    std::array<bool, calibrationSlots> calibrationLoadPending{};
    PreferenceHelper &preferenceHelper;
    // The keypad or scale reservation protects this dose through its flash write.
    struct LearnedDose
    {
        GroupHeadButtonEvent button = GroupHeadButtonEvent::NONE;
        uint64_t value = 0;
    };
    LearnedDose pendingDose;
    uint32_t pendingTeaMs = 0;
    uint16_t pulsesPerLitre[calibrationSlots]{};
    uint8_t doseRequestId = 0;
    uint8_t doseResult = 0;
    uint8_t scaleRequestId = 0;
    uint8_t scaleResult = 0;

    uint8_t commitPulseDoses(const DoseValues &values);
    uint8_t saveDoses(const doses::Request &request, bool busy);
    uint8_t saveScaleTargets(const scale::Request &request, bool busy);
    uint8_t programByWeight(const scale::Request &request, bool blockSession);
    bool saveLearnedDose();
    void readCleaningSettings();
    cleaning::Result saveCleaningSettings(const cleaning::Settings &settings);
    void readPendingTeaAndCalibration();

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

    bool writeFlowMeterSetting(GroupHeadButtonEvent event, uint32_t value);
    void queueLearnedDose(GroupHeadButtonEvent event, uint64_t value);
    void queueLearnedWeightDose(GroupHeadButtonEvent event, uint32_t value);
    void queueLearnedTea(uint32_t elapsed);
    // Learned settings wait in RAM until all water outputs are off.
    void saveLearnedSettings();

    void configureDoses(const doses::Request &request, bool busy);
    // Saves the dose of button 0-3 alone, whatever the other three hold; returns the BLE result code.
    uint8_t setDose(unsigned index, uint32_t pulses, bool busy);
    doses::Status doseStatus() const;

    void configureScale(const scale::Request &request, bool busy, bool blockSession = false);
    scale::Status scaleStatus() const;
    bool scaleEnabled() const;

    bool writeTeaWaterSetting(uint32_t value);

    uint32_t getFlowMeterSetting(GroupHeadButtonEvent key) const;

    uint32_t getTeaWaterSetting() const;
};
