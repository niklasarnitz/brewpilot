#include "storage/CleaningControl.h"

#include <tuple>

namespace
{
using Read = PreferenceHelper::Read;

bool valid(const cleaning::Settings &settings)
{
    return settings.pumpMs != 0 && settings.cycles != 0 && settings.cycles <= UINT8_MAX;
}

auto values(const cleaning::Settings &settings)
{
    return std::tie(settings.pumpMs, settings.pauseMs, settings.cycles, settings.reminderEvery);
}
} // namespace

CleaningControl::CleaningControl(PreferenceHelper &preferences) : preferences(preferences) {}

void CleaningControl::load()
{
    cleaning::Settings stored;
    auto read = preferences.readCleaning(stored);
    if (read == Read::Loaded && !valid(stored))
        read = Read::Unreadable;
    record.loaded(read);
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

CommandResult CleaningControl::repair(const cleaning::Settings &next, bool busy)
{
    if (busy)
        return CommandResult::Busy;
    if (storage() != RecordState::Unreadable)
        return ready() ? CommandResult::Invalid : CommandResult::StorageError;
    return save(next);
}

CommandResult CleaningControl::save(const cleaning::Settings &next)
{
    if (!valid(next))
        return CommandResult::Invalid;
    if (ready() && values(next) == values(current))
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
