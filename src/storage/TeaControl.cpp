#include "storage/TeaControl.h"

#include "Log.h"

using Read = PreferenceHelper::Read;

TeaControl::TeaControl(PreferenceHelper &preferences) : preferences(preferences) {}

void TeaControl::load()
{
    uint32_t stored = 0;
    record.loaded(preferences.readULong(PreferenceKey::TeaWaterMilliseconds, stored));
    if (record.ready())
        savedMs = stored;
}

void TeaControl::recover()
{
    if (record.readDue())
        load();
}

uint32_t TeaControl::duration() const { return learnedMs ? learnedMs : savedMs; }

CommandResult TeaControl::setDuration(uint32_t milliseconds, bool busy)
{
    if (!milliseconds)
        return CommandResult::Invalid;
    if (busy)
        return CommandResult::Busy;
    if (!preferences.setULong(PreferenceKey::TeaWaterMilliseconds, milliseconds))
        return CommandResult::StorageError;
    savedMs = milliseconds;
    record.loaded(Read::Loaded);
    return CommandResult::Ok;
}

void TeaControl::queueLearned(uint32_t milliseconds) { learnedMs = milliseconds; }
bool TeaControl::learnedPending() const { return learnedMs != 0; }

void TeaControl::persistLearned()
{
    const bool saved = setDuration(learnedMs, false) == CommandResult::Ok;
    appLog("TEA", "Tea duration %ssaved; left programming", saved ? "" : "NOT ");
    learnedMs = 0;
}
