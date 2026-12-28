#include "storage/ScaleAssignments.h"

#include <tuple>

namespace
{
using Read = PreferenceHelper::Read;
using WriteResult = PreferenceHelper::WriteResult;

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

bool ScaleAssignments::save(const Pair &next, PreferenceHelper &preferences)
{
    const auto write = next.primary ? preferences.writeScaleIdentity(*next.primary, next.secondary)
                                    : preferences.removeScaleIdentity();
    if (write != WriteResult::Saved)
    {
        Pair stored;
        if (write == WriteResult::Uncertain && (readPair(preferences, stored) == Read::Unavailable || !(stored == pair)))
            record.uncertain();
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Scale));
        return false;
    }
    pair = next;
    return true;
}
