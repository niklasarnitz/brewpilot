#include "storage/DoseControl.h"

#include "Log.h"
#include "ble/Scale.h"
#include "state/ScaleControl.h"
#include "storage/Diagnostics.h"
#include <Arduino.h>
#include <algorithm>

namespace
{
using diagnostics::Code;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
using DoseWrite = PreferenceHelper::DoseWrite;
using scale::Result;
} // namespace

DoseControl::DoseControl(PreferenceHelper &preferences, const Programming &reservation, ScaleControl &scale)
    : preferences(preferences), reservation(reservation), scale(scale) {}

const DoseSettings &DoseControl::settings() const { return doses; }

bool DoseControl::ready() const { return settingsRead == Read::Loaded; }

DoseControl::StorageState DoseControl::storageState() const
{
    if (ready()) return StorageState::Loaded;
    if (settingsRead == Read::Unreadable) return StorageState::Unreadable;
    return StorageState::Unavailable;
}

DoseIntent DoseControl::intent() const { return {revision, scale.armedWeight(), doses.mode, ready()}; }

void DoseControl::storageUnavailable()
{
    settingsRead = Read::Unavailable;
    settingsLoadAttempt = millis();
    journal.record(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Doses));
}

void DoseControl::load()
{
    scale.cancelCorrection(); // Never settle against settings whose durable state was unknown.
    DoseSettings next;
    settingsRead = preferences.readDoseSettings(next);
    if (ready())
        applySettings(next);
    else
    {
        journal.record(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Doses));
        appLog("BREW", "Dose settings unreadable; automatic dosing disabled");
    }
}

void DoseControl::recover()
{
    constexpr uint32_t retryMs = 5000;
    const uint32_t now = millis();
    if (settingsRead != Read::Unavailable || now - settingsLoadAttempt < retryMs)
        return;
    settingsLoadAttempt = now;
    if (preferences.open())
    {
        load();
        preferences.close();
    }
}

void DoseControl::applySettings(const DoseSettings &next)
{
    if (const bool modeChanged = next.mode != doses.mode; modeChanged || next.targets != doses.targets)
    {
        ++revision;
        if (modeChanged || next.mode == DoseMode::BrewByWeight)
        {
            std::array<bool, 4> changed{};
            for (unsigned i = 0; i < changed.size(); ++i)
                changed[i] = modeChanged || next.targets[i] != doses.targets[i];
            scale.invalidateCorrection(changed);
        }
    }
    doses = next;
    correctionDirty = false;
}

void DoseControl::recordCorrection(unsigned group, unsigned dose, int32_t settled, uint16_t cutoff)
{
    doses.corrections[group][dose].record(settled, cutoff);
    correctionDirty = true;
}

void DoseControl::persistCorrection()
{
    if (!correctionDirty || !ready())
        return;
    const uint32_t now = millis();
    constexpr uint32_t correctionWriteIntervalMs = 60000;
    if (correctionWriteAt.has_value() && now - *correctionWriteAt < correctionWriteIntervalMs)
        return;
    correctionWriteAt = now;
    // A failed learning write leaves live offsets usable and retries at the same idle rate.
    correctionDirty = !preferences.writeDoseCorrection(doses);
}

uint8_t DoseControl::commit(DoseSettings next)
{
    const bool repair = settingsRead == Read::Unreadable;
    if (!repair && next == doses)
        return uint8_t(Result::Ok);
    if (repair || next.mode != doses.mode)
        next.corrections = {};
    else
    {
        next.corrections = doses.corrections;
        for (unsigned i = 0; i < next.targets.size(); ++i)
            if (next.targets[i] != doses.targets[i])
                next.corrections[0][i] = next.corrections[1][i] = {};
    }
    const auto write = preferences.writeDoseSettings(next, repair ? nullptr : &doses, repair);
    if (write == DoseWrite::Uncertain)
    {
        // Keep the last readback but block presets and partial edits pending an idle reload.
        settingsRead = Read::Unavailable;
        settingsLoadAttempt = millis();
        scale.cancelCorrection();
    }
    if (write != DoseWrite::Saved)
        return uint8_t(Result::StorageError);
    applySettings(next);
    settingsRead = Read::Loaded;
    correctionWriteAt = millis();
    return uint8_t(Result::Ok);
}

uint8_t DoseControl::setMode(DoseMode value, bool confirmed, bool busy)
{
    if (value > DoseMode::Timed)
        return uint8_t(Result::Invalid);
    if (!ready())
        return uint8_t(Result::StorageError);
    if (value == doses.mode)
        return uint8_t(Result::Ok);
    if (!confirmed)
        return uint8_t(Result::Invalid);
    if (busy || scale.activeGroup() || reservation.busy())
        return uint8_t(Result::Busy);
    auto next = doses;
    next.mode = value;
    next.targets = {};
    return commit(next);
}

uint8_t DoseControl::repair(const DoseSettings &next, bool confirmed, bool busy)
{
    if (!confirmed || next.mode > DoseMode::Timed)
        return uint8_t(Result::Invalid);
    if (next.mode == DoseMode::BrewByWeight && std::any_of(next.targets.begin(), next.targets.end(), [](uint32_t weight) {
        return weight != 0 && !validDoseWeight(weight);
    }))
        return uint8_t(Result::Invalid);
    for (const auto &name : next.names)
        if (std::any_of(std::find(name.begin(), name.end(), '\0'), name.end(), [](char c) { return c != '\0'; }))
            return uint8_t(Result::Invalid);
    if (busy || scale.activeGroup() || reservation.busy())
        return uint8_t(Result::Busy);
    if (settingsRead != Read::Unreadable)
        return uint8_t(Result::StorageError);
    return commit(next);
}

uint8_t DoseControl::setWeightTarget(unsigned index, uint16_t tenths, bool busy)
{
    if (index >= doses.targets.size() || !validDoseWeight(tenths))
        return uint8_t(Result::Invalid);
    if (busy || scale.activeGroup())
        return uint8_t(Result::Busy);
    auto values = doses.targets;
    values[index] = tenths;
    return setTargets(DoseMode::BrewByWeight, values);
}

uint8_t DoseControl::setTargets(DoseMode mode, const DoseValues &values)
{
    if (!ready())
        return uint8_t(Result::StorageError);
    if (doses.mode != mode)
        return uint8_t(Result::Invalid);
    auto next = doses;
    next.targets = values;
    return commit(next);
}

uint8_t DoseControl::setName(unsigned index, std::string_view name, bool busy)
{
    if (index >= doses.names.size() || name.size() > doses.names.front().size() || name.find('\0') != std::string_view::npos)
        return uint8_t(Result::Invalid);
    if (busy || scale.activeGroup() || reservation.busy())
        return uint8_t(Result::Busy);
    if (!ready())
        return uint8_t(Result::StorageError);
    auto next = doses;
    auto &slot = next.names[index];
    slot = {};
    std::copy(name.begin(), name.end(), slot.begin());
    return commit(next);
}

bool validDoseWeight(uint32_t tenths)
{
    return tenths >= scale::minTarget && tenths <= scale::maxTarget;
}
