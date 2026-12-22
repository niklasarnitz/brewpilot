#include "storage/UsageCounters.h"

#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "storage/Diagnostics.h"
#include "storage/PreferenceHelper.h"

namespace usage
{
namespace
{
constexpr uint64_t format = 1;
static_assert(uint8_t(GroupHeadButtonEvent::LEFT_SINGLE_ESPRESSO) == uint8_t(Group::LeftSingle) &&
              uint8_t(GroupHeadButtonEvent::LEFT_DOUBLE_ESPRESSO) == uint8_t(Group::LeftDouble) &&
              uint8_t(GroupHeadButtonEvent::RIGHT_SINGLE_ESPRESSO) == uint8_t(Group::RightSingle) &&
              uint8_t(GroupHeadButtonEvent::RIGHT_DOUBLE_ESPRESSO) == uint8_t(Group::RightDouble) &&
              uint8_t(GroupHeadButtonEvent::CONTINUOUS) == uint8_t(Group::Continuous));
constexpr auto context = uint8_t(diagnostics::Setting::Usage);
constexpr uint64_t batchMs = 300000;
constexpr unsigned batchSize = 10;
constexpr uint32_t qualifyingMs = 5000;

bool installed(int group)
{
    return unsigned(group) - 1 < groupCount;
}
} // namespace

void Counters::load(PreferenceHelper &store)
{
    *this = {};
    read(store);
}

void Counters::mergeStoredUsage(const Totals &stored)
{
    for (size_t group = 0; group < totals.groups.size(); ++group)
        for (size_t n = 0; n < totals.groups[group].size(); ++n)
            totals.groups[group][n] += stored.groups[group][n];
    for (size_t n = 0; n < totals.machine.size(); ++n)
        totals.machine[n] += stored.machine[n];
}

void Counters::read(PreferenceHelper &store)
{
    Record stored{};
    using Read = PreferenceHelper::Read;
    auto result = store.readUsage(stored);
    if (result == Read::Loaded && stored.version != format)
        result = Read::Unreadable;
    record.loaded(result);
    storageReliable = record.ready();
    if (result != Read::Loaded)
        return;
    // While the namespace was unavailable, the loop still collected usage in RAM.
    if (!replaceStored)
        mergeStoredUsage(stored.totals);
    for (size_t group = 0; group < totals.sinceCleaning.size(); ++group)
        if (!cleaned[group])
            totals.sinceCleaning[group] += stored.totals.sinceCleaning[group];
}

bool Counters::writable() const
{
    return record.ready() || (replaceStored && record.state() == RecordState::Unreadable);
}

void Counters::sample(uint32_t now, bool filling, bool tea, bool pump)
{
    const uint32_t elapsed = now - sampledAt;
    sampledAt = now;
    clock += elapsed;
    auto &machine = totals.machine;
    machine[size_t(Machine::UptimeMs)] += elapsed;
    machine[size_t(Machine::PumpMs)] += wasPumping ? elapsed : 0;
    machine[size_t(Machine::FillMs)] += wasFilling ? elapsed : 0;
    if (filling && !wasFilling)
        ++machine[size_t(Machine::Fills)];
    if (tea && !wasTea)
        ++machine[size_t(Machine::Tea)];
    wasFilling = filling;
    wasTea = tea;
    wasPumping = pump;
}

void Counters::groupWear(int group, uint32_t valveMs, uint32_t pulses)
{
    auto &values = totals.groups[group - 1];
    values[size_t(Group::ValveMs)] += valveMs;
    values[size_t(Group::Pulses)] += pulses;
}

void Counters::extraction(int group, uint8_t button, bool interrupted, uint32_t elapsedMs)
{
    auto &values = totals.groups[group - 1];
    ++values[button];
    ++values[size_t(Group::Extractions)];
    if (interrupted)
        ++values[size_t(Group::Interrupted)];
    if (elapsedMs >= qualifyingMs)
        ++totals.sinceCleaning[group - 1];
    if (extractions < batchSize)
        ++extractions;
}

void Counters::backflush(int group)
{
    ++totals.groups[group - 1][size_t(Group::Backflushes)];
    clearCleaning(group);
}

void Counters::clearCleaning(int group)
{
    totals.sinceCleaning[group - 1] = 0;
    cleaned[group - 1] = true; // Never bring back the pre-wash count during a delayed load.
    resetPending = true;
}

void Counters::persist(PreferenceHelper &store, bool idle)
{
    if (!idle)
        return;
    if (record.readDue())
        read(store);
    if (!writable() || (writeRetry.pending() && !writeRetry.due()))
        return;
    // Uptime itself changes while powered, so no separate dirty flag is needed for time batches.
    if (!resetPending && extractions < batchSize && clock - savedAt < batchMs)
        return;
    const bool saved = store.writeUsage({format, totals});
    storageReliable = saved;
    diagnostics::journal.condition(diagnostics::Code::SettingsWrite, context, !saved);
    if (!saved)
    {
        writeRetry.start();
        return;
    }
    writeRetry.clear();
    replaceStored = false;
    record.loaded(PreferenceHelper::Read::Loaded);
    savedAt = clock;
    extractions = 0;
    resetPending = false;
}

const Totals &Counters::values() const { return totals; }

bool Counters::countsReliable() const { return storageReliable; }

bool Counters::reset(int group, Group counter)
{
    if (!writable() || !installed(group) || counter >= Group::Count)
        return false;
    totals.groups[group - 1][size_t(counter)] = 0;
    resetPending = true;
    return true;
}

bool Counters::reset(Machine counter)
{
    if (!writable() || counter >= Machine::Count)
        return false;
    totals.machine[size_t(counter)] = 0;
    resetPending = true;
    return true;
}

bool Counters::resetGroup(int group)
{
    if (!writable() || !installed(group))
        return false;
    totals.groups[group - 1] = {};
    resetPending = true;
    return true;
}

bool Counters::resetCleaning(int group)
{
    if (!writable() || !installed(group))
        return false;
    clearCleaning(group);
    return true;
}

void Counters::resetAll()
{
    totals.groups = {};
    totals.machine = {};
    // An unavailable snapshot still supplies its cleaning counts once it can be read.
    replaceStored = !record.ready();
    resetPending = true;
}
} // namespace usage
