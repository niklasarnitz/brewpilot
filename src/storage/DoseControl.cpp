#include "storage/DoseControl.h"

#include "Log.h"
#include "domain/Scale.h"
#include "state/ScaleControl.h"
#include "storage/Diagnostics.h"
#include <Arduino.h>
#include <algorithm>
#include <inttypes.h>
#include <utility>

namespace
{
using diagnostics::Code;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
using DoseWrite = PreferenceHelper::DoseWrite;
} // namespace

DoseControl::DoseControl(PreferenceHelper &preferences, const Programming &reservation, ScaleControl &scale)
    : preferences(preferences), reservation(reservation), scale(scale) {}

const DoseSettings &DoseControl::settings() const { return doses; }

bool DoseControl::ready() const { return stored == StorageState::Loaded; }

DoseControl::StorageState DoseControl::storageState() const { return stored; }

uint32_t DoseControl::editRevision() const { return (revision << 2) | uint8_t(stored); }

DoseIntent DoseControl::intent() const { return {revision, scale.armedWeight(), doses.mode, ready()}; }

void DoseControl::storageUnavailable()
{
    stored = StorageState::Unavailable;
    settingsLoadAttempt = millis();
    journal.record(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Doses));
}

void DoseControl::load()
{
    scale.cancelCorrection(); // Never settle against settings whose durable state was unknown.
    DoseSettings next;
    const auto read = preferences.readDoseSettings(next);
    stored = read == Read::Loaded ? StorageState::Loaded :
             read == Read::Unreadable ? StorageState::Unreadable : StorageState::Unavailable;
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
    if (stored != StorageState::Unavailable || now - settingsLoadAttempt < retryMs)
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

void DoseControl::recordCorrection(unsigned group, Preset preset, int32_t settled, uint16_t cutoff)
{
    doses.corrections[group][unsigned(preset)].record(settled, cutoff);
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

DoseControl::Result DoseControl::commit(DoseSettings next)
{
    const bool repair = stored == StorageState::Unreadable;
    if (!repair && next == doses)
        return Ok;
    preserveCorrections(doses, next, repair);
    const auto write = preferences.writeDoseSettings(next, repair ? nullptr : &doses, repair);
    if (write == DoseWrite::Uncertain)
    {
        // Keep the last readback but block presets and partial edits pending an idle reload.
        stored = StorageState::Unavailable;
        settingsLoadAttempt = millis();
        scale.cancelCorrection();
    }
    if (write != DoseWrite::Saved)
        return StorageError;
    applySettings(next);
    stored = StorageState::Loaded;
    correctionWriteAt = millis();
    return Ok;
}

bool DoseControl::editBlocked(bool busy) const { return busy || scale.anyActive() || reservation.busy(); }

DoseControl::Result DoseControl::setMode(DoseMode value, bool confirmed, bool busy)
{
    if (value > DoseMode::Timed)
        return Invalid;
    if (!ready())
        return StorageError;
    if (value == doses.mode)
        return Ok;
    if (!confirmed)
        return Invalid;
    if (editBlocked(busy))
        return Busy;
    auto next = doses;
    next.mode = value;
    next.targets = {};
    return commit(next);
}

DoseControl::Result DoseControl::repair(const DoseSettings &next, bool confirmed, bool busy)
{
    if (!confirmed || !validTargets(next.mode, next.targets))
        return Invalid;
    for (const auto &name : next.names)
    {
        const auto end = std::find(name.begin(), name.end(), '\0');
        if (!DoseSettings::validName({name.data(), size_t(end - name.begin())}) ||
            std::any_of(end, name.end(), [](char c) { return c != '\0'; }))
            return Invalid;
    }
    if (editBlocked(busy))
        return Busy;
    if (stored != StorageState::Unreadable)
        return StorageError;
    return commit(next);
}

DoseControl::Result DoseControl::setTargets(DoseMode mode, const DoseValues &values, bool busy)
{
    if (editBlocked(busy))
        return Busy;
    if (!ready())
        return StorageError;
    if (doses.mode != mode || !validTargets(mode, values))
        return Invalid;
    auto next = doses;
    next.targets = values;
    return commit(next);
}

DoseControl::Result DoseControl::updateTarget(Preset preset, DoseMode mode, uint32_t value)
{
    if (!ready())
        return StorageError;
    if (doses.mode != mode)
        return Invalid;
    auto next = doses;
    next.targets[unsigned(preset)] = value;
    return commit(next);
}

DoseControl::Result DoseControl::setTarget(Preset preset, DoseMode mode, uint32_t value, bool busy)
{
    if (!isPreset(preset) || !value || (mode == DoseMode::BrewByWeight && !validDoseWeight(value)))
        return Invalid;
    return editBlocked(busy) ? Busy : updateTarget(preset, mode, value);
}

DoseControl::Result DoseControl::clearTarget(Preset preset, bool busy)
{
    if (!isPreset(preset))
        return Invalid;
    return editBlocked(busy) ? Busy : updateTarget(preset, doses.mode, 0);
}

DoseControl::Result DoseControl::saveLearnedTarget(Preset preset, DoseMode mode, uint64_t value)
{
    if (!isPreset(preset) || !value || value > UINT32_MAX || mode == DoseMode::BrewByWeight)
        return Invalid;
    return updateTarget(preset, mode, uint32_t(value));
}

void DoseControl::queueLearnedTarget(Preset preset, uint64_t value)
{
    learnedTarget = {preset, doses.mode, value};
}

std::optional<DoseControl::Result> DoseControl::persistLearnedTarget()
{
    const auto learned = std::exchange(learnedTarget, std::nullopt);
    if (!learned)
        return std::nullopt;
    const auto result = saveLearnedTarget(learned->preset, learned->mode, learned->value);
    appLog("BREW", "Dose %u: %" PRIu64 " %s; %s", unsigned(learned->preset) + 1, learned->value,
           learned->mode == DoseMode::Timed ? "ms" : "pulses", result == Ok ? "saved" : "save not confirmed");
    return result;
}

DoseControl::Result DoseControl::setName(Preset preset, std::string_view name, bool busy)
{
    if (!isPreset(preset) || !DoseSettings::validName(name))
        return Invalid;
    if (editBlocked(busy))
        return Busy;
    if (!ready())
        return StorageError;
    auto next = doses;
    auto &slot = next.names[unsigned(preset)];
    slot = {};
    std::copy(name.begin(), name.end(), slot.begin());
    return commit(next);
}
