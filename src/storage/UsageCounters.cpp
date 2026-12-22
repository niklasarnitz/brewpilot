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
constexpr uint64_t retryMs = 5000;
constexpr unsigned batchSize = 10;
constexpr uint32_t qualifyingMs = 5000;

bool installed(int group)
{
    return unsigned(group) - firstGroup < groupCount;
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
    Record record{};
    using Read = PreferenceHelper::Read;
    if (const auto result = store.readUsage(record); result == Read::Loaded && record.version == format)
    {
        // While the namespace was unavailable, the loop still collected usage in RAM.
        if (!discardStoredUsage)
            mergeStoredUsage(record.totals);
        for (size_t group = 0; group < totals.sinceCleaning.size(); ++group)
            if (!cleaned[group])
                totals.sinceCleaning[group] += record.totals.sinceCleaning[group];
    }
    else if (result != Read::Missing)
    {
        storageReliable = false;
        loadState = result == Read::Unavailable ? LoadState::Retry : LoadState::Blocked;
        if (loadState == LoadState::Retry)
            retryAt = clock + retryMs;
        diagnostics::journal.condition(diagnostics::Code::SettingsUnreadable, context, true);
        if (loadState == LoadState::Retry || !discardStoredUsage)
            return;
        // A full usage reset already authorized replacing an unreadable snapshot.
        loadState = LoadState::Ready;
        return; // Keep the fault active until the replacement saves.
    }
    loadState = LoadState::Ready;
    storageReliable = true;
    diagnostics::journal.condition(diagnostics::Code::SettingsUnreadable, context, false);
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
    if (!idle || clock < retryAt)
        return;
    if (loadState == LoadState::Retry)
        read(store);
    if (loadState != LoadState::Ready)
        return;
    // Uptime itself changes while powered, so no separate dirty flag is needed for time batches.
    if (!resetPending && extractions < batchSize && clock - savedAt < batchMs)
        return;
    const Record record{format, totals};
    const bool saved = store.writeUsage(record);
    storageReliable = saved;
    diagnostics::journal.condition(diagnostics::Code::SettingsWrite, context, !saved);
    if (!saved)
    {
        retryAt = clock + retryMs;
        return;
    }
    diagnostics::journal.condition(diagnostics::Code::SettingsUnreadable, context, false);
    savedAt = clock;
    extractions = 0;
    resetPending = false;
}

const Totals &Counters::values() const { return totals; }

bool Counters::countsReliable() const { return storageReliable; }

bool Counters::reset(int group, Group counter)
{
    if (loadState != LoadState::Ready || !installed(group) || counter >= Group::Count)
        return false;
    totals.groups[group - 1][size_t(counter)] = 0;
    resetPending = true;
    return true;
}

bool Counters::reset(Machine counter)
{
    if (loadState != LoadState::Ready || counter >= Machine::Count)
        return false;
    totals.machine[size_t(counter)] = 0;
    resetPending = true;
    return true;
}

bool Counters::resetGroup(int group)
{
    if (loadState != LoadState::Ready || !installed(group))
        return false;
    totals.groups[group - 1] = {};
    resetPending = true;
    return true;
}

bool Counters::resetCleaning(int group)
{
    if (loadState != LoadState::Ready || !installed(group))
        return false;
    clearCleaning(group);
    return true;
}

void Counters::resetAll()
{
    totals.groups = {};
    totals.machine = {};
    if (loadState == LoadState::Retry)
        discardStoredUsage = true; // Recover the cleaning counts only.
    else
        loadState = LoadState::Ready;
    resetPending = true;
}
} // namespace usage
