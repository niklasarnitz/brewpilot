#include "storage/CleaningControl.h"

#include <tuple>

namespace
{
using Read = PreferenceHelper::Read;

auto values(const cleaning::Settings &settings)
{
    return std::tie(settings.pumpMs, settings.pauseMs, settings.cycles, settings.reminderEvery);
}
} // namespace

bool cleaning::Settings::valid() const
{
    return pumpMs != 0 && pumpMs <= maxPhaseMs && pauseMs <= maxPhaseMs && cycles != 0 && cycles <= maxCycles;
}

CleaningControl::CleaningControl(PreferenceHelper &preferences) : preferences(preferences) {}

void CleaningControl::load()
{
    cleaning::Settings stored;
    record.loaded(preferences.readCleaning(stored));
    if (ready())
        current = stored;
}

void CleaningControl::recover()
{
    if (record.readDue())
        load();
}

const cleaning::Settings &CleaningControl::settings() const { return current; }
RecordState CleaningControl::storage() const { return record.state(); }
bool CleaningControl::ready() const { return record.ready(); }

CommandResult CleaningControl::edit(uint8_t mask, const cleaning::Settings &values, bool busy)
{
    if (busy)
        return CommandResult::Busy;
    if (!mask || mask >= (1u << cleaning::fields.size()))
        return CommandResult::Invalid;
    if (!ready())
        return CommandResult::StorageError;
    auto next = current;
    for (unsigned i = 0; i < cleaning::fields.size(); ++i)
        if (mask & (1u << i))
            next.*cleaning::fields[i] = values.*cleaning::fields[i];
    return save(next);
}

CommandResult CleaningControl::save(const cleaning::Settings &next)
{
    if (!next.valid())
        return CommandResult::Invalid;
    if (values(next) == values(current))
        return CommandResult::Ok;
    const bool saved = preferences.writeCleaning(next);
    diagnostics::journal.condition(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Backflush), !saved);
    if (!saved)
    {
        record.uncertain();
        return CommandResult::StorageError;
    }
    current = next;
    record.loaded(Read::Loaded);
    return CommandResult::Ok;
}
