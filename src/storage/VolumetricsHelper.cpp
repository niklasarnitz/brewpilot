#include "storage/VolumetricsHelper.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include "storage/Diagnostics.h"
#include <algorithm>
#include <inttypes.h>
#include <utility>

namespace
{
using diagnostics::Code;
using diagnostics::Setting;
using diagnostics::journal;
constexpr PreferenceKey perLitreKeys[2] = {PreferenceKey::PulsesPerLitreGroupOne, PreferenceKey::PulsesPerLitreGroupTwo};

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

void VolumetricsHelper::logVolumetricSettings() const
{
    appLog("NVS", "Volumetric Settings:");
    appLog("NVS", "Left Single Espresso: %" PRIu32 " pulses", volumetricSettings.pulses[0]);
    appLog("NVS", "Left Double Espresso: %" PRIu32 " pulses", volumetricSettings.pulses[1]);
    appLog("NVS", "Right Single Espresso: %" PRIu32 " pulses", volumetricSettings.pulses[2]);
    appLog("NVS", "Right Double Espresso: %" PRIu32 " pulses", volumetricSettings.pulses[3]);
    appLog("NVS", "Tea Water: %" PRIu32 " ms", volumetricSettings.teaWaterMilliseconds);
}

VolumetricsHelper::VolumetricsHelper(PreferenceHelper &preferenceHelper)
    : preferenceHelper(preferenceHelper) {}

void VolumetricsHelper::setup()
{
    if (!preferenceHelper.open())
    {
        scale.storageError();
        volumetricSettings.dosesReadable = false;
        journal.record(Code::SettingsUnreadable, uint8_t(Setting::Doses));
        return;
    }

    scale.load(preferenceHelper);
    volumetricSettings.dosesReadable = preferenceHelper.readDoses(volumetricSettings.pulses);
    if (!volumetricSettings.dosesReadable)
        journal.record(Code::SettingsUnreadable, uint8_t(Setting::Doses));
    using Read = PreferenceHelper::Read;
    uint32_t stored = 0;
    if (preferenceHelper.readULong(PreferenceKey::TeaWaterMilliseconds, stored) != Read::Unreadable)
        volumetricSettings.teaWaterMilliseconds = stored;
    else
        journal.record(Code::SettingsUnreadable, uint8_t(Setting::Tea));
    stored = 0;
    const auto cyclesRead = preferenceHelper.readULong(PreferenceKey::BackflushCycles, stored);
    if (cyclesRead != Read::Unreadable)
    {
        cyclesStored = backflush::valid(stored);
        cycles = cyclesStored ? uint8_t(stored) : backflush::defaultCount;
    }
    if (cyclesRead == Read::Unreadable || (cyclesRead == Read::Loaded && !cyclesStored))
        journal.record(Code::SettingsUnreadable, uint8_t(Setting::Backflush));
    for (unsigned i = 0; i < 2; ++i)
    {
        uint32_t perLitre = 0;
        if (preferenceHelper.readULong(perLitreKeys[i], perLitre) != Read::Unreadable)
            pulsesPerLitre[i] = perLitre <= UINT16_MAX ? uint16_t(perLitre) : 0;
        else
            journal.record(Code::SettingsUnreadable, uint8_t(Setting::CalibrationOne) + i);
        if (perLitre > UINT16_MAX)
            journal.record(Code::SettingsUnreadable, uint8_t(Setting::CalibrationOne) + i);
    }

    preferenceHelper.close();

    logVolumetricSettings();
}

uint8_t VolumetricsHelper::backflushCycles() const
{
    return cycles;
}

void VolumetricsHelper::processBackflushSetting(backflush::Mailbox &mailbox, bool busy)
{
    using backflush::Result;
    const auto request = mailbox.take();
    if (!request.pending)
        return;

    if (request.valid && request.id == mailbox.read().id)
        return; // Retransmission: keep the previous outcome, including failures.
    const auto result = request.valid ? saveBackflushCycles(request.count, busy) : Result::Invalid;
    mailbox.publish({1, request.id, cycles, result});
}

backflush::Result VolumetricsHelper::saveBackflushCycles(uint8_t count, bool busy)
{
    using backflush::Result;
    if (busy)
        return Result::Busy;
    if (!cyclesStored || count != cycles)
    {
        if (!preferenceHelper.setULong(PreferenceKey::BackflushCycles, count))
            return Result::StorageError;
        cycles = count;
        cyclesStored = true;
    }
    return Result::Saved;
}

void VolumetricsHelper::queueLearnedDose(GroupHeadButtonEvent event, uint32_t pulses)
{
    if (programming.claim(ProgrammingTarget::PENDING))
        pendingDose = {event, pulses};
}

void VolumetricsHelper::queueLearnedTea(uint32_t elapsed)
{
    if (elapsed && programming.claim(ProgrammingTarget::PENDING))
        pendingTeaMs = elapsed;
}

void VolumetricsHelper::saveLearnedSettings()
{
    if (const auto learned = scale.learned(); learned.pulses && learned.dose == GroupHeadButtonEvent::CONTINUOUS)
    {
        const int group = learned.group;
        const bool saved = preferenceHelper.setULong(perLitreKeys[group - 1], learned.pulses);
        if (saved)
            pulsesPerLitre[group - 1] = uint16_t(learned.pulses);
        appLog("BREW", "Group %d: %" PRIu32 " pulses per litre %s", group, learned.pulses, saved ? "saved" : "NOT saved");
        scale.finishSession(saved);
    }
    else if (learned.pulses)
    {
        const bool saved = writeFlowMeterSetting(learned.dose, learned.pulses);
        appLog("BREW", "%s", saved ? "Dose saved" : "Dose NOT saved; previous setting retained");
        scale.finishSession(saved);
    }
    if (pendingTeaMs && !scale.activeGroup())
    {
        const bool saved = writeTeaWaterSetting(pendingTeaMs);
        appLog("TEA", "Tea duration %ssaved; left programming", saved ? "" : "NOT ");
        pendingTeaMs = 0;
    }
    if (pendingDose.button != GroupHeadButtonEvent::NONE)
    {
        const auto learned = std::exchange(pendingDose, {});
        const bool saved = writeFlowMeterSetting(learned.button, learned.pulses);
        appLog("BREW", "%s", saved ? "Dose saved" : "Dose NOT saved; previous setting retained");
    }
    if (!pendingTeaMs)
        programming.release(ProgrammingTarget::PENDING);
}

bool VolumetricsHelper::writeFlowMeterSetting(GroupHeadButtonEvent event, uint32_t value)
{
    auto values = volumetricSettings.pulses;
    // A partial update must never replace unreadable siblings with RAM defaults.
    if (!volumetricSettings.dosesReadable || !value || unsigned(event) >= values.size())
        return false;
    values[unsigned(event)] = value;
    return commitDoses(values);
}

uint32_t VolumetricsHelper::pulseDoseRevision() const { return doseRevision; }
bool VolumetricsHelper::doseStorageFault() const { return !volumetricSettings.dosesReadable; }

bool VolumetricsHelper::commitDoses(const DoseValues &values)
{
    if (values == volumetricSettings.pulses && volumetricSettings.dosesReadable)
        return true;
    if (!preferenceHelper.writeDoses(values))
        return false;
    volumetricSettings.pulses = values;
    volumetricSettings.dosesReadable = true;
    ++doseRevision; // BLE, MQTT and learned doses all become live here.
    logVolumetricSettings();
    return true;
}

bool VolumetricsHelper::writeTeaWaterSetting(uint32_t value)
{
    if (value == 0 || !preferenceHelper.setULong(PreferenceKey::TeaWaterMilliseconds, value))
        return false;

    volumetricSettings.teaWaterMilliseconds = value;

    logVolumetricSettings();
    return true;
}

uint32_t VolumetricsHelper::getFlowMeterSetting(GroupHeadButtonEvent key) const
{
    return unsigned(key) < volumetricSettings.pulses.size() ? volumetricSettings.pulses[unsigned(key)] : 0;
}

uint32_t VolumetricsHelper::getTeaWaterSetting() const
{
    return pendingTeaMs ? pendingTeaMs : volumetricSettings.teaWaterMilliseconds;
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
        if (!values[i] && (!volumetricSettings.dosesReadable || volumetricSettings.pulses[i]))
            return 3;
    }
    if (values == DoseValues{})
        return 3;
    if (busy)
        return 1;
    return commitDoses(values) ? 0 : 2;
}

uint8_t VolumetricsHelper::setDose(unsigned index, uint32_t pulses, bool busy)
{
    if (index >= 4 || !pulses)
        return 3;
    if (busy)
        return 1;
    return writeFlowMeterSetting(GroupHeadButtonEvent(index), pulses) ? 0 : 2;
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
