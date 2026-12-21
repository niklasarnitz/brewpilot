#include "storage/VolumetricsHelper.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include "storage/Diagnostics.h"
#include <Arduino.h>
#include <algorithm>
#include <inttypes.h>
#include <tuple>
#include <utility>

namespace
{
using diagnostics::Code;
using diagnostics::Setting;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
constexpr auto backflushContext = uint8_t(Setting::Backflush);

uint16_t requestWeight(const scale::Request &request, unsigned index)
{
    return request[3 + index * 2] | (request[4 + index * 2] << 8);
}

bool validCleaning(const cleaning::Settings &settings)
{
    return settings.pumpMs != 0 && settings.cycles != 0 && settings.cycles <= UINT8_MAX;
}

auto fields(const cleaning::Settings &settings)
{
    return std::tie(settings.pumpMs, settings.pauseMs, settings.cycles, settings.reminderEvery);
}

// Flow-meter calibration needs a flow meter on that group. Group 0 and groups above 2 do not exist.
bool calibratable(unsigned group)
{
    if constexpr (FLOWMETERS_ACTIVE)
    {
        constexpr bool installed[] = {false, GROUP_ONE_ACTIVE, GROUP_TWO_ACTIVE, false};
        return installed[std::min(group, 3u)];
    }
    else
        return false;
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
    calibrationLoadPending.fill(true);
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
    readPendingTeaAndCalibration();
    preferenceHelper.close();

    logDoseSettings();
}

void VolumetricsHelper::readPendingTeaAndCalibration()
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
    for (unsigned i = 0; i < calibrationSlots; ++i)
    {
        if (!calibrationLoadPending[i])
            continue;
        uint32_t perLitre = 0;
        const auto status = preferenceHelper.readULong(perLitreKeys[i], perLitre);
        calibrationLoadPending[i] = status == Read::Unavailable;
        if (status == Read::Loaded || status == Read::Missing)
            pulsesPerLitre[i] = perLitre <= UINT16_MAX ? uint16_t(perLitre) : 0;
        if (status == Read::Unreadable || status == Read::Unavailable || perLitre > UINT16_MAX)
            journal.record(Code::SettingsUnreadable, uint8_t(Setting::CalibrationOne) + i);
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
    const bool retryCalibration = std::any_of(calibrationLoadPending.begin(), calibrationLoadPending.end(),
                                               [](bool pending) { return pending; });
    if ((!retryCleaning && !teaLoadPending && !retryCalibration) || now - settingsLoadAttempt < retryMs)
        return;
    settingsLoadAttempt = now;
    if (preferenceHelper.open())
    {
        if (retryCleaning)
            readCleaningSettings();
        readPendingTeaAndCalibration();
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

void VolumetricsHelper::queueLearnedDose(GroupHeadButtonEvent event, uint64_t value)
{
    if (programming.claim(ProgrammingTarget::PENDING))
        pendingDose = {event, value};
}

void VolumetricsHelper::queueLearnedWeightDose(GroupHeadButtonEvent event, uint32_t value)
{
    pendingDose = {event, value}; // The scale already owns the reservation.
}

void VolumetricsHelper::queueLearnedTea(uint32_t elapsed)
{
    if (elapsed && programming.claim(ProgrammingTarget::PENDING))
        pendingTeaMs = elapsed;
}

bool VolumetricsHelper::saveLearnedDose()
{
    const auto learned = std::exchange(pendingDose, {});
    if (!learned.value || learned.value > UINT32_MAX)
    {
        appLog("NOTICE", "Learned dose is zero or out of range; previous dose kept");
        return false;
    }

    // The reservation prevents mode changes from invalidating the result's unit.
    const auto &settings = dose.settings();
    auto values = settings.targets;
    const auto value = uint32_t(learned.value);
    values[unsigned(learned.button)] = value;
    const bool timed = settings.mode == DoseMode::Timed;
    const auto result = timed ? dose.setTargets(DoseMode::Timed, values) : commitPulseDoses(values);
    appLog("BREW", "Dose %u: %" PRIu32 " %s; %s", unsigned(learned.button) + 1, value,
           timed ? "ms" : "pulses", result == 0 ? "saved" : "save not confirmed");
    return result == 0;
}

void VolumetricsHelper::saveLearnedSettings()
{
    if (const auto learned = scale.learned(); learned.pulses && learned.dose == GroupHeadButtonEvent::CONTINUOUS)
    {
        const int group = learned.group;
        const bool saved = preferenceHelper.setULong(perLitreKeys[group - 1], learned.pulses);
        if (saved)
        {
            pulsesPerLitre[group - 1] = uint16_t(learned.pulses);
            calibrationLoadPending[group - 1] = false;
        }
        appLog("BREW", "Group %d: %" PRIu32 " pulses per litre %s", group, learned.pulses, saved ? "saved" : "NOT saved");
        scale.finishSession(saved);
    }
    else if (pendingDose.button != GroupHeadButtonEvent::NONE)
    {
        const bool saved = saveLearnedDose();
        if (learned.group)
            scale.finishSession(saved);
    }
    if (pendingTeaMs && !scale.activeGroup())
    {
        const bool saved = writeTeaWaterSetting(pendingTeaMs);
        appLog("TEA", "Tea duration %ssaved; left programming", saved ? "" : "NOT ");
        pendingTeaMs = 0;
    }
    if (!pendingTeaMs)
        programming.release(ProgrammingTarget::PENDING);
}

bool VolumetricsHelper::writeFlowMeterSetting(GroupHeadButtonEvent event, uint32_t value)
{
    return setDose(unsigned(event), value, false) == 0;
}

uint8_t VolumetricsHelper::commitPulseDoses(const DoseValues &values)
{
    const bool changed = values != dose.settings().targets;
    const auto result = dose.setTargets(DoseMode::Volumetric, values);
    if (result == 0 && changed)
        logDoseSettings();
    return result;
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
    return settings.mode == DoseMode::Volumetric && unsigned(key) < settings.targets.size() ? settings.targets[unsigned(key)] : 0;
}

uint32_t VolumetricsHelper::getTeaWaterSetting() const
{
    return pendingTeaMs ? pendingTeaMs : teaWaterMilliseconds;
}

uint8_t VolumetricsHelper::saveDoses(const doses::Request &request, bool busy)
{
    DoseValues values{};
    const unsigned width = request[0] == 3 ? 4 : 2;
    for (unsigned i = 0; i < 4; ++i)
    {
        for (unsigned byte = 0; byte < width; ++byte)
            values[i] |= uint32_t(request[2 + width * i + byte]) << (8 * byte);
        // A blank slot may stay blank, but never clear a saved or unreadable dose.
        if (!values[i] && getFlowMeterSetting(GroupHeadButtonEvent(i)))
            return 3;
    }
    if (values == DoseValues{})
        return 3;
    if (busy)
        return 1;
    return commitPulseDoses(values);
}

uint8_t VolumetricsHelper::setDose(unsigned index, uint32_t pulses, bool busy)
{
    if (index >= 4 || !pulses)
        return 3;
    if (busy)
        return 1;
    auto values = dose.settings().targets;
    values[index] = pulses;
    return commitPulseDoses(values);
}

void VolumetricsHelper::configureScale(const scale::Request &request, bool busy, bool blockSession)
{
    if (!request[1])
        return;
    scaleRequestId = request[1];
    scaleResult = request[0] == 2 ? programByWeight(request, blockSession) : saveScaleTargets(request, busy);
}

uint8_t VolumetricsHelper::saveScaleTargets(const scale::Request &request, bool busy)
{
    using scale::Result;
    if (request[0] != 1 || request[2] > uint8_t(DoseMode::BrewByWeight))
        return uint8_t(Result::Invalid);
    DoseValues targets{};
    for (unsigned i = 0; i < targets.size(); ++i)
    {
        targets[i] = requestWeight(request, i);
        if (targets[i] && !validDoseWeight(targets[i]))
            return uint8_t(Result::Invalid);
    }
    if (busy || scale.activeGroup())
        return uint8_t(Result::Busy);
    if (!dose.ready())
        return uint8_t(Result::StorageError);
    const auto mode = dose.settings().mode;
    if (DoseMode(request[2]) != mode)
        return uint8_t(Result::Invalid); // The legacy packet cannot confirm a destructive mode change.
    if (mode == DoseMode::Volumetric)
        return uint8_t(targets == DoseValues{} ? Result::Ok : Result::Invalid);
    return dose.setTargets(DoseMode::BrewByWeight, targets);
}

uint8_t VolumetricsHelper::programByWeight(const scale::Request &request, bool blockSession)
{
    using scale::Program;
    using scale::Result;
    constexpr unsigned commandByte = 2;
    constexpr Program commands[]{Program::Idle, Program::Open, Program::Armed};
    const auto operation = request[commandByte];
    if (operation >= std::size(commands))
        return uint8_t(Result::Invalid);
    const Program program = commands[operation];
    const uint16_t weight = requestWeight(request, 0);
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

scale::Status VolumetricsHelper::scaleStatus() const
{
    const auto &settings = dose.settings();
    const bool byWeight = settings.mode == DoseMode::BrewByWeight;
    const auto reading = scale.reading(scaleEnabled());
    const auto reportedResult = !scaleRequestId && !dose.ready() ? uint8_t(scale::Result::StorageError) : scaleResult;
    scale::Status bytes{2, scaleRequestId, reportedResult, uint8_t(settings.mode), uint8_t(reading.link), uint8_t(reading.program)};
    if (byWeight)
    {
        for (unsigned i = 0; i < settings.targets.size(); ++i)
        {
            bytes[6 + 2 * i] = uint8_t(settings.targets[i]);
            bytes[7 + 2 * i] = uint8_t(settings.targets[i] >> 8);
        }
    }
    if (reading.link == scale::Link::Ready)
    {
        const uint32_t weight = reading.tenths;
        for (unsigned i = 0; i < 4; ++i)
            bytes[14 + i] = uint8_t(weight >> (8 * i));
    }
    return bytes;
}

void VolumetricsHelper::configureDoses(const doses::Request &request, bool busy)
{
    if (!request[1])
        return;
    doseRequestId = request[1];
    const int group = request[3];
    if (request[0] == 1 || request[0] == 3)
        doseResult = saveDoses(request, busy);
    else if (request[0] != 2 || request[2] > 1 ||
             (request[2] && !calibratable(group)))
        doseResult = 3;
    else if (request[2] && busy)
        doseResult = 1;
    else
        doseResult = scale.calibrate(request[2], group);
}

doses::Status VolumetricsHelper::doseStatus() const
{
    doses::Status bytes{1, doseRequestId, doseResult, uint8_t(scale.calibrationState()), uint8_t(scale.calibrationTarget())};
    for (unsigned i = 0; i < 6; ++i)
    {
        const uint32_t value = i < 4 ? getFlowMeterSetting(GroupHeadButtonEvent(i)) : pulsesPerLitre[i - 4];
        bytes[5 + 2 * i] = uint8_t(value);
        bytes[6 + 2 * i] = uint8_t(value >> 8);
        if (i < 4 && value > UINT16_MAX)
        {
            bytes[0] = 2;
            bytes[17 + 2 * i] = uint8_t(value >> 16);
            bytes[18 + 2 * i] = uint8_t(value >> 24);
        }
    }
    return bytes;
}
