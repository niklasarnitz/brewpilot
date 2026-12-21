#include "storage/VolumetricsHelper.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include "input/Preset.h"
#include "storage/Diagnostics.h"
#include <Arduino.h>
#include <inttypes.h>
#include <tuple>

namespace
{
using diagnostics::Code;
using diagnostics::Setting;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
constexpr auto backflushContext = uint8_t(Setting::Backflush);

bool validCleaning(const cleaning::Settings &settings)
{
    return settings.pumpMs != 0 && settings.cycles != 0 && settings.cycles <= UINT8_MAX;
}

auto fields(const cleaning::Settings &settings)
{
    return std::tie(settings.pumpMs, settings.pauseMs, settings.cycles, settings.reminderEvery);
}

} // namespace

void VolumetricsHelper::logDoseSettings() const
{
    if (const auto &settings = dose.settings(); settings.mode != DoseMode::BrewByWeight)
    {
        constexpr const char *labels[]{"Left Single Espresso", "Left Double Espresso", "Right Single Espresso", "Right Double Espresso"};
        const bool timed = settings.mode == DoseMode::Timed;
        appLog("NVS", "%s Settings:", timed ? "Timed" : "Volumetric");
        for (unsigned i = 0; i < settings.targets.size(); ++i)
            appLog("NVS", "%s: %" PRIu32 " %s", labels[i], settings.targets[i], timed ? "ms" : "pulses");
    }
    appLog("NVS", "Tea Water: %" PRIu32 " ms", teaWaterMilliseconds);
}

VolumetricsHelper::VolumetricsHelper(PreferenceHelper &preferenceHelper)
    : preferenceHelper(preferenceHelper) {}

void VolumetricsHelper::setup()
{
    scale.loadSelection(preferenceHelper);
    teaLoadPending = true;
    scale.beginCalibrationRead();
    settingsLoadAttempt = millis();
    if (!preferenceHelper.open())
    {
        cleaningRead = Read::Unavailable;
        journal.condition(Code::SettingsUnreadable, backflushContext, true);
        dose.storageUnavailable();
        return;
    }

    dose.load();
    readCleaningSettings();
    readPendingTea();
    scale.readCalibration(preferenceHelper);
    preferenceHelper.close();

    logDoseSettings();
}

void VolumetricsHelper::readPendingTea()
{
    if (teaLoadPending)
    {
        uint32_t stored = 0;
        const auto status = preferenceHelper.readULong(PreferenceKey::TeaWaterMilliseconds, stored);
        teaLoadPending = status == Read::Unavailable;
        if (status == Read::Loaded || status == Read::Missing)
            teaWaterMilliseconds = stored;
        else
            journal.record(Code::SettingsUnreadable, uint8_t(Setting::Tea));
    }
}

void VolumetricsHelper::readCleaningSettings()
{
    cleaning::Settings settings;
    cleaningRead = preferenceHelper.readCleaning(settings);
    if (cleaningRead == Read::Loaded && !validCleaning(settings))
        cleaningRead = Read::Unreadable;
    if (cleaningStorage() == cleaning::Storage::Ready)
        cleaningSettings = settings;
    journal.condition(Code::SettingsUnreadable, backflushContext, cleaningStorage() != cleaning::Storage::Ready);
}

void VolumetricsHelper::recoverSettings()
{
    constexpr uint32_t retryMs = 5000;
    const uint32_t now = millis();
    const bool retryCleaning = cleaningRead == Read::Unavailable;
    if ((!retryCleaning && !teaLoadPending && !scale.calibrationReadPending()) || now - settingsLoadAttempt < retryMs)
        return;
    settingsLoadAttempt = now;
    if (preferenceHelper.open())
    {
        if (retryCleaning)
            readCleaningSettings();
        readPendingTea();
        scale.readCalibration(preferenceHelper);
        preferenceHelper.close();
    }
}

const cleaning::Settings &VolumetricsHelper::cleaning() const { return cleaningSettings; }

cleaning::Storage VolumetricsHelper::cleaningStorage() const
{
    using cleaning::Storage;
    if (cleaningRead == Read::Unavailable)
        return Storage::Unavailable;
    return cleaningRead == Read::Unreadable ? Storage::Unreadable : Storage::Ready;
}

cleaning::Result VolumetricsHelper::editCleaning(uint8_t mask, const cleaning::Settings &values, bool busy)
{
    using cleaning::Result;
    if (busy)
        return Result::Busy;
    if (!mask || mask >= (1u << cleaning::fields.size()))
        return Result::Invalid;
    if (cleaningStorage() != cleaning::Storage::Ready)
        return Result::StorageError;
    auto settings = cleaningSettings;
    for (unsigned i = 0; i < cleaning::fields.size(); ++i)
        if (mask & (1u << i))
            settings.*cleaning::fields[i] = values.*cleaning::fields[i];
    return saveCleaningSettings(settings);
}

cleaning::Result VolumetricsHelper::repairCleaning(const cleaning::Settings &settings, bool busy)
{
    using cleaning::Result;
    if (busy)
        return Result::Busy;
    if (cleaningRead != Read::Unreadable)
        return cleaningRead == Read::Unavailable ? Result::StorageError : Result::Invalid;
    return saveCleaningSettings(settings);
}

cleaning::Result VolumetricsHelper::saveCleaningSettings(const cleaning::Settings &settings)
{
    using cleaning::Result;
    if (!validCleaning(settings))
        return Result::Invalid;
    if (cleaningRead == Read::Loaded && fields(settings) == fields(cleaningSettings))
        return Result::Saved;

    const bool saved = preferenceHelper.writeCleaning(settings);
    journal.condition(Code::SettingsWrite, backflushContext, !saved);
    if (!saved)
    {
        // The replacement may have reached flash. Re-read before merging another edit.
        cleaningRead = Read::Unavailable;
        settingsLoadAttempt = millis();
        return Result::StorageError;
    }
    cleaningSettings = settings;
    cleaningRead = Read::Loaded;
    journal.condition(Code::SettingsUnreadable, backflushContext, false);
    return Result::Saved;
}

void VolumetricsHelper::queueLearnedDose(Preset preset, uint64_t value)
{
    if (programming.claim(ProgrammingTarget::PENDING))
        dose.queueLearnedTarget(preset, value);
}

void VolumetricsHelper::queueLearnedTea(uint32_t elapsed)
{
    if (elapsed && programming.claim(ProgrammingTarget::PENDING))
        pendingTeaMs = elapsed;
}

void VolumetricsHelper::saveLearnedSettings()
{
    if (const auto learned = scale.learned(); learned.pulses && learned.preset == Preset::None)
        scale.saveCalibration(preferenceHelper, learned);
    else if (const auto result = dose.persistLearnedTarget(); result && learned.group)
        scale.finishSession(*result == DoseControl::Ok);
    if (pendingTeaMs && !scale.anyActive())
    {
        const bool saved = writeTeaWaterSetting(pendingTeaMs);
        appLog("TEA", "Tea duration %ssaved; left programming", saved ? "" : "NOT ");
        pendingTeaMs = 0;
    }
    if (!pendingTeaMs)
        programming.release(ProgrammingTarget::PENDING);
}

bool VolumetricsHelper::writeTeaWaterSetting(uint32_t value)
{
    if (value == 0 || !preferenceHelper.setULong(PreferenceKey::TeaWaterMilliseconds, value))
        return false;

    teaWaterMilliseconds = value;
    teaLoadPending = false;

    logDoseSettings();
    return true;
}

uint32_t VolumetricsHelper::getFlowMeterSetting(GroupHeadButtonEvent key) const
{
    const auto &settings = dose.settings();
    const auto preset = presetFor(key);
    return settings.mode == DoseMode::Volumetric && isPreset(preset) ? settings.targets[unsigned(preset)] : 0;
}

uint32_t VolumetricsHelper::getTeaWaterSetting() const
{
    return pendingTeaMs ? pendingTeaMs : teaWaterMilliseconds;
}

uint8_t VolumetricsHelper::teach(scale::Program program, uint16_t weight, bool blockSession)
{
    using scale::Program;
    using scale::Result;
    const bool arm = program == Program::Armed;
    if (arm && !validDoseWeight(weight))
        return uint8_t(Result::Invalid);
    if (program != Program::Idle && blockSession)
        return uint8_t(Result::Busy);
    if (arm && !dose.ready())
        return uint8_t(Result::StorageError);
    if (arm && dose.settings().mode == DoseMode::BrewByWeight)
        return uint8_t(Result::Invalid);
    return scale.program(program, weight);
}

bool VolumetricsHelper::scaleEnabled() const
{
    return dose.settings().mode == DoseMode::BrewByWeight || scale.enabled();
}

scale::Activity VolumetricsHelper::activity(bool updatingFirmware) const
{
    scale::Activity result{scale.teachingState(), uint8_t(scale.calibrationState()), uint8_t(scale.calibrationTarget()),
                           scale.calibrationValues(), {}};
    const uint32_t now = millis();
    for (int group = firstGroup; group < int(firstGroup + groupCount); ++group)
        result.groups[group - 1] = scale.observe(group, now, scaleEnabled() && !updatingFirmware);
    return result;
}
