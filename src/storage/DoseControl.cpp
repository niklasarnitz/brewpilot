#include "storage/DoseControl.h"

#include "Log.h"
#include "domain/Scale.h"
#include <Arduino.h>
#include <algorithm>
#include <inttypes.h>
#include <utility>

namespace
{
using Read = PreferenceHelper::Read;
using DoseWrite = PreferenceHelper::DoseWrite;
} // namespace

DoseControl::DoseControl(PreferenceHelper &preferences, const Programming &reservation, ScaleControl &scale)
    : preferences(preferences), reservation(reservation), scale(scale) {}

const DoseSettings &DoseControl::settings() const { return doses; }

bool DoseControl::ready() const { return record.ready(); }

RecordState DoseControl::storage() const { return record.state(); }

uint32_t DoseControl::editRevision() const { return (revision << 2) | uint8_t(storage()); }

DoseIntent DoseControl::intent() const { return {revision, scale.armedWeight(), doses.mode, ready()}; }

ScaleControl::WeightDose DoseControl::weightDose(unsigned group, Preset preset) const
{
    const auto target = uint16_t(doses.targets[unsigned(preset)]);
    return {target, doses.corrections[group][unsigned(preset)].offsetTenths(target)};
}

void DoseControl::load()
{
    scale.cancelCorrection(); // Never settle against settings whose durable state was unknown.
    DoseSettings next;
    record.loaded(preferences.readDoseSettings(next));
    if (ready())
        applySettings(next);
    else
        appLog("BREW", "Dose settings unreadable; automatic dosing disabled");
}

void DoseControl::recover()
{
    if (record.readDue())
        load();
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

void DoseControl::recordCorrection(const ScaleControl::Correction &correction)
{
    const auto &[group, preset, settled, cutoff] = correction;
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

CommandResult DoseControl::commit(DoseSettings next)
{
    const bool repair = storage() == RecordState::Unreadable;
    for (unsigned i = 0; i < next.targets.size(); ++i)
        if (!next.targets[i])
            next.weighed[i] = {};
    if (!repair && next.sameEditable(doses))
        return CommandResult::Ok;
    next.keepCorrections(doses, repair);
    const auto write = preferences.writeDoseSettings(next, repair ? nullptr : &doses, repair);
    if (write == DoseWrite::Uncertain)
    {
        // Keep the last readback but block presets and partial edits pending an idle reload.
        record.uncertain();
        scale.cancelCorrection();
    }
    if (write != DoseWrite::Saved)
        return CommandResult::StorageError;
    applySettings(next);
    record.loaded(Read::Loaded);
    correctionWriteAt = millis();
    return CommandResult::Ok;
}

bool DoseControl::editBlocked(bool busy) const { return busy || scale.anyActive() || reservation.busy(); }

CommandResult DoseControl::setMode(DoseMode value, bool busy)
{
    if (value > DoseMode::Timed)
        return CommandResult::Invalid;
    if (!ready())
        return CommandResult::StorageError;
    if (value == doses.mode)
        return CommandResult::Ok;
    if (editBlocked(busy))
        return CommandResult::Busy;
    auto next = doses;
    next.mode = value;
    next.targets = {};
    return commit(next);
}

CommandResult DoseControl::repair(const DoseSettings &next, bool busy)
{
    if (!DoseSettings::validTargets(next.mode, next.targets))
        return CommandResult::Invalid;
    for (const auto &name : next.names)
    {
        const auto end = std::find(name.begin(), name.end(), '\0');
        if (!DoseSettings::validName({name.data(), size_t(end - name.begin())}) ||
            std::any_of(end, name.end(), [](char c) { return c != '\0'; }))
            return CommandResult::Invalid;
    }
    if (editBlocked(busy))
        return CommandResult::Busy;
    if (storage() != RecordState::Unreadable)
        return CommandResult::StorageError;
    return commit(next);
}

CommandResult DoseControl::setTargets(DoseMode mode, const DoseValues &values, bool busy)
{
    if (editBlocked(busy))
        return CommandResult::Busy;
    if (!ready())
        return CommandResult::StorageError;
    if (doses.mode != mode || !DoseSettings::validTargets(mode, values))
        return CommandResult::Invalid;
    auto next = doses;
    next.targets = values;
    return commit(next);
}

CommandResult DoseControl::updateTarget(Preset preset, DoseMode mode, uint32_t value, const WeighedDose &weighed)
{
    if (!ready())
        return CommandResult::StorageError;
    if (doses.mode != mode)
        return CommandResult::Invalid;
    auto next = doses;
    next.targets[unsigned(preset)] = value;
    next.weighed[unsigned(preset)] = weighed;
    return commit(next);
}

CommandResult DoseControl::setTarget(Preset preset, DoseMode mode, uint32_t value, bool busy)
{
    if (!isPreset(preset) || !value || (mode == DoseMode::BrewByWeight && !validDoseWeight(value)))
        return CommandResult::Invalid;
    return editBlocked(busy) ? CommandResult::Busy : updateTarget(preset, mode, value, doses.weighed[unsigned(preset)]);
}

CommandResult DoseControl::clearTarget(Preset preset, bool busy)
{
    if (!isPreset(preset))
        return CommandResult::Invalid;
    return editBlocked(busy) ? CommandResult::Busy : updateTarget(preset, doses.mode, 0, {});
}

CommandResult DoseControl::saveLearnedTarget(const LearnedTarget &learned)
{
    const auto &[preset, mode, value, weighed] = learned;
    if (!isPreset(preset) || !value || value > UINT32_MAX || mode == DoseMode::BrewByWeight)
        return CommandResult::Invalid;
    return updateTarget(preset, mode, uint32_t(value), weighed);
}

CommandResult DoseControl::teach(scale::Program program, uint16_t weight, bool busy)
{
    using scale::Program;
    const bool arm = program == Program::Armed;
    if (arm && !validDoseWeight(weight))
        return CommandResult::Invalid;
    if (program != Program::Idle && busy)
        return CommandResult::Busy;
    if (arm && !ready())
        return CommandResult::StorageError;
    if (arm && doses.mode == DoseMode::BrewByWeight)
        return CommandResult::Invalid;
    return scale.program(program, weight);
}

void DoseControl::queueLearnedTarget(Preset preset, uint64_t value, const WeighedDose &weighed)
{
    learnedTarget = {preset, doses.mode, value, weighed};
}

std::optional<CommandResult> DoseControl::persistLearnedTarget()
{
    const auto learned = std::exchange(learnedTarget, std::nullopt);
    if (!learned)
        return std::nullopt;
    const auto result = saveLearnedTarget(*learned);
    appLog("BREW", "Dose %u: %" PRIu64 " %s; %s", unsigned(learned->preset) + 1, learned->value,
           learned->mode == DoseMode::Timed ? "ms" : "pulses", result == CommandResult::Ok ? "saved" : "save not confirmed");
    return result;
}

CommandResult DoseControl::setName(Preset preset, std::string_view name, bool busy)
{
    if (!isPreset(preset) || !DoseSettings::validName(name))
        return CommandResult::Invalid;
    if (editBlocked(busy))
        return CommandResult::Busy;
    if (!ready())
        return CommandResult::StorageError;
    auto next = doses;
    auto &slot = next.names[unsigned(preset)];
    slot = {};
    std::copy(name.begin(), name.end(), slot.begin());
    return commit(next);
}
