#include "storage/ScaleAssignments.h"

#include <tuple>

namespace
{
using Read = PreferenceHelper::Read;

Read readPair(PreferenceHelper &preferences, ScaleAssignments::Pair &stored)
{
    scale::Identity primary{};
    const auto read = preferences.readScaleIdentity(primary, stored.secondary);
    if (read == Read::Loaded)
        stored.primary = primary;
    return read;
}
} // namespace

bool ScaleAssignments::Pair::operator==(const Pair &other) const
{
    return std::tie(primary, secondary) == std::tie(other.primary, other.secondary);
}

const ScaleAssignments::Pair &ScaleAssignments::current() const { return pair; }
bool ScaleAssignments::ready() const { return record.ready(); }
bool ScaleAssignments::readDue() const { return record.readDue(); }

bool ScaleAssignments::load(PreferenceHelper &preferences)
{
    Pair stored;
    record.loaded(readPair(preferences, stored));
    // A missing record also replaces the pair: an unconfirmed removal may have reached flash.
    if (!ready() || stored == pair)
        return false;
    pair = stored;
    return true;
}

CommandResult ScaleAssignments::edit(const Pair &next, bool blocked, PreferenceHelper &preferences)
{
    if (ready() && next == pair)
        return CommandResult::Ok;
    if (blocked)
        return CommandResult::Busy;
    if (!ready())
        return CommandResult::StorageError; // An edit cannot replace or remove an assignment we could not read.
    bool attempted = false;
    if (!(next.primary ? preferences.writeScaleIdentity(*next.primary, next.secondary, &attempted)
                       : preferences.removeScaleIdentity(&attempted)))
    {
        Pair stored;
        if (attempted && (readPair(preferences, stored) == Read::Unavailable || !(stored == pair)))
            record.uncertain();
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Scale));
        return CommandResult::StorageError;
    }
    pair = next;
    return CommandResult::Ok;
}
