#include "storage/VolumetricsHelper.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include <algorithm>
#include <inttypes.h>
#include <utility>

namespace
{
// Where a dose button's pulse target is kept, in RAM and in NVS.
struct DoseSlot
{
    uint32_t VolumetricSettings::*setting;
    PreferenceKey key;
};

// Only the four dose buttons have a slot; every other event gets {nullptr, INVALID}.
DoseSlot doseSlot(GroupHeadButtonEvent event)
{
    switch (event)
    {
    case GroupHeadButtonEvent::LEFT_SINGLE_ESPRESSO:
        return {&VolumetricSettings::leftSingleEspressoPulses, PreferenceKey::FlowMeterPulsesLeftSingleEspresso};
    case GroupHeadButtonEvent::RIGHT_SINGLE_ESPRESSO:
        return {&VolumetricSettings::rightSingleEspressoPulses, PreferenceKey::FlowMeterPulsesRightSingleEspresso};
    case GroupHeadButtonEvent::LEFT_DOUBLE_ESPRESSO:
        return {&VolumetricSettings::leftDoubleEspressoPulses, PreferenceKey::FlowMeterPulsesLeftDoubleEspresso};
    case GroupHeadButtonEvent::RIGHT_DOUBLE_ESPRESSO:
        return {&VolumetricSettings::rightDoubleEspressoPulses, PreferenceKey::FlowMeterPulsesRightDoubleEspresso};
    case GroupHeadButtonEvent::CONTINUOUS:
    case GroupHeadButtonEvent::CONTINUOUS_HELD:
    case GroupHeadButtonEvent::AUTO_BACKFLUSH:
    case GroupHeadButtonEvent::NONE:
        break;
    }

    return {nullptr, PreferenceKey::INVALID};
}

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
    appLog("NVS", "Left Single Espresso: %" PRIu32 " pulses", volumetricSettings.leftSingleEspressoPulses);
    appLog("NVS", "Left Double Espresso: %" PRIu32 " pulses", volumetricSettings.leftDoubleEspressoPulses);
    appLog("NVS", "Right Single Espresso: %" PRIu32 " pulses", volumetricSettings.rightSingleEspressoPulses);
    appLog("NVS", "Right Double Espresso: %" PRIu32 " pulses", volumetricSettings.rightDoubleEspressoPulses);
    appLog("NVS", "Tea Water: %" PRIu32 " ms", volumetricSettings.teaWaterMilliseconds);
}

VolumetricsHelper::VolumetricsHelper(PreferenceHelper &preferenceHelper)
    : preferenceHelper(preferenceHelper) {}

void VolumetricsHelper::setup()
{
    if (!preferenceHelper.open())
        return;

    scale.load(preferenceHelper);
    volumetricSettings.leftSingleEspressoPulses = preferenceHelper.getULong(PreferenceKey::FlowMeterPulsesLeftSingleEspresso);
    volumetricSettings.leftDoubleEspressoPulses = preferenceHelper.getULong(PreferenceKey::FlowMeterPulsesLeftDoubleEspresso);
    volumetricSettings.rightSingleEspressoPulses = preferenceHelper.getULong(PreferenceKey::FlowMeterPulsesRightSingleEspresso);
    volumetricSettings.rightDoubleEspressoPulses = preferenceHelper.getULong(PreferenceKey::FlowMeterPulsesRightDoubleEspresso);
    volumetricSettings.teaWaterMilliseconds = preferenceHelper.getULong(PreferenceKey::TeaWaterMilliseconds);
    const auto stored = preferenceHelper.getULong(PreferenceKey::BackflushCycles);
    cyclesStored = backflush::valid(stored);
    cycles = cyclesStored ? uint8_t(stored) : backflush::defaultCount;
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto perLitre = preferenceHelper.getULong(perLitreKeys[i]);
        pulsesPerLitre[i] = perLitre <= UINT16_MAX ? uint16_t(perLitre) : 0;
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
    learnedDoses[unsigned(event)] = {true, pulses};
}

void VolumetricsHelper::queueLearnedTea(uint32_t elapsed)
{
    if (elapsed) pendingTeaMs = elapsed;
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
    if (pendingTeaMs && !scale.owns(1) && !scale.owns(2))
    {
        const bool saved = writeTeaWaterSetting(pendingTeaMs);
        appLog("TEA", "Tea duration %ssaved; left programming", saved ? "" : "NOT ");
        pendingTeaMs = 0;
    }
    for (unsigned slot = 0; slot < unsigned(GroupHeadButtonEvent::NONE); ++slot)
    {
        const auto learned = std::exchange(learnedDoses[slot], {});
        if (!learned.queued)
            continue;
        const bool saved = writeFlowMeterSetting(GroupHeadButtonEvent(slot), learned.pulses);
        appLog("BREW", "%s", saved ? "Dose saved" : "Dose NOT saved; previous setting retained");
    }
}

bool VolumetricsHelper::writeFlowMeterSetting(GroupHeadButtonEvent event, uint32_t value)
{
    const DoseSlot slot = doseSlot(event);
    if (value == 0 || slot.setting == nullptr || !preferenceHelper.setULong(slot.key, value))
        return false;

    volumetricSettings.*slot.setting = value;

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
    const DoseSlot slot = doseSlot(key);
    return slot.setting == nullptr ? 0 : volumetricSettings.*slot.setting;
}

uint32_t VolumetricsHelper::getTeaWaterSetting() const
{
    return pendingTeaMs ? pendingTeaMs : volumetricSettings.teaWaterMilliseconds;
}

uint8_t VolumetricsHelper::saveDoses(const doses::Request &request, bool busy)
{
    uint16_t values[4];
    for (unsigned i = 0; i < 4; ++i)
    {
        values[i] = request[2 + 2 * i] | (request[3 + 2 * i] << 8);
        if (values[i] < doses::minPulses || values[i] > doses::maxPulses)
            return 3;
    }
    if (busy)
        return 1;
    for (unsigned i = 0; i < 4; ++i)
        if (values[i] != getFlowMeterSetting(GroupHeadButtonEvent(i)) &&
            !writeFlowMeterSetting(GroupHeadButtonEvent(i), values[i]))
            return 2;
    return 0;
}

uint8_t VolumetricsHelper::setDose(unsigned index, uint32_t pulses, bool busy)
{
    if (index >= 4 || pulses < doses::minPulses || pulses > doses::maxPulses)
        return 3;
    if (busy)
        return 1;
    const auto button = GroupHeadButtonEvent(index);
    return pulses == getFlowMeterSetting(button) || writeFlowMeterSetting(button, pulses) ? 0 : 2;
}

void VolumetricsHelper::configureDoses(const doses::Request &request, bool busy)
{
    if (!request[1])
        return;
    doseRequestId = request[1];
    const int group = request[3];
    if (request[0] == 1)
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
        const uint16_t clamped = value > UINT16_MAX ? UINT16_MAX : uint16_t(value);
        bytes[5 + 2 * i] = uint8_t(clamped);
        bytes[6 + 2 * i] = uint8_t(clamped >> 8);
    }
    return bytes;
}
