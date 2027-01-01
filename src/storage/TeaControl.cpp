#include "storage/TeaControl.h"

#include "Log.h"

using Read = PreferenceHelper::Read;
using WriteResult = PreferenceHelper::WriteResult;

TeaControl::TeaControl(PreferenceHelper &preferences) : preferences(preferences) {}

void TeaControl::load()
{
    uint32_t stored = 0;
    record.loaded(preferences.readTeaDuration(stored));
    if (record.ready())
    {
        savedMs = stored;
        writeUncertain = false;
    }
}

void TeaControl::recover()
{
    if (record.readDue())
        load();
}

uint32_t TeaControl::duration() const
{
    if (learnedMs)
        return learnedMs;
    return writeUncertain ? 0 : savedMs;
}

bool TeaControl::canProgram() const { return !writeUncertain; }

CommandResult TeaControl::setDuration(uint32_t milliseconds, bool busy)
{
    if (!milliseconds)
        return CommandResult::Invalid;
    if (busy)
        return CommandResult::Busy;
    if (!canProgram())
        return CommandResult::StorageError;
    const auto write = preferences.writeTeaDuration(milliseconds);
    if (write != WriteResult::Saved)
    {
        uint32_t stored = 0;
        if (write == WriteResult::Uncertain &&
            (preferences.readTeaDuration(stored) == Read::Unavailable || stored != savedMs))
        {
            writeUncertain = true;
            record.uncertain();
        }
        return CommandResult::StorageError;
    }
    savedMs = milliseconds;
    record.loaded(Read::Loaded);
    return CommandResult::Ok;
}

void TeaControl::queueLearned(uint32_t milliseconds) { learnedMs = milliseconds; }
bool TeaControl::learnedPending() const { return learnedMs != 0; }

void TeaControl::persistLearned()
{
    const bool saved = setDuration(learnedMs, false) == CommandResult::Ok;
    appLog("HOT WATER", "Duration %ssaved; left programming", saved ? "" : "NOT ");
    learnedMs = 0;
}
