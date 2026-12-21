#include "storage/UsageCounters.h"

#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "storage/Diagnostics.h"
#include "storage/PreferenceHelper.h"

namespace usage
{
namespace
{
// Physical group order is stable across builds. One NVS replacement commits all scopes.
struct Record
{
    uint64_t version;
    Totals totals;
};
constexpr uint64_t format = 1;
static_assert(sizeof(Record) == 224);
static_assert(uint8_t(GroupHeadButtonEvent::LEFT_SINGLE_ESPRESSO) == uint8_t(Group::LeftSingle) &&
              uint8_t(GroupHeadButtonEvent::LEFT_DOUBLE_ESPRESSO) == uint8_t(Group::LeftDouble) &&
              uint8_t(GroupHeadButtonEvent::RIGHT_SINGLE_ESPRESSO) == uint8_t(Group::RightSingle) &&
              uint8_t(GroupHeadButtonEvent::RIGHT_DOUBLE_ESPRESSO) == uint8_t(Group::RightDouble) &&
              uint8_t(GroupHeadButtonEvent::CONTINUOUS) == uint8_t(Group::Continuous));
constexpr auto context = uint8_t(diagnostics::Setting::Usage);
constexpr uint64_t batchMs = 300000, retryMs = 5000;
constexpr unsigned batchSize = 10;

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

void Counters::read(PreferenceHelper &store)
{
    Record record{};
    using Read = PreferenceHelper::Read;
    const auto result = store.readUsage(&record, sizeof(record));
    if (result == Read::Loaded && record.version == format)
    {
        // While the namespace was unavailable, the loop still collected usage in RAM.
        for (size_t group = 0; group < totals.groups.size(); ++group)
            for (size_t n = 0; n < totals.groups[group].size(); ++n)
                totals.groups[group][n] += record.totals.groups[group][n];
        for (size_t n = 0; n < totals.machine.size(); ++n)
            totals.machine[n] += record.totals.machine[n];
        totals.sinceCleaning = record.totals.sinceCleaning;
    }
    else if (result != Read::Missing)
    {
        loadState = result == Read::Unavailable ? LoadState::Retry : LoadState::Blocked;
        if (loadState == LoadState::Retry)
            retryAt = clock + retryMs;
        diagnostics::journal.condition(diagnostics::Code::SettingsUnreadable, context, true);
        return;
    }
    loadState = LoadState::Ready;
    diagnostics::journal.condition(diagnostics::Code::SettingsUnreadable, context, false);
}

void Counters::sample(uint32_t now, bool filling, bool tea, uint32_t pumpMs)
{
    const uint32_t elapsed = now - sampledAt;
    sampledAt = now;
    clock += elapsed;
    auto &machine = totals.machine;
    machine[size_t(Machine::UptimeMs)] += elapsed;
    machine[size_t(Machine::PumpMs)] += pumpMs;
    machine[size_t(Machine::FillMs)] += wasFilling ? elapsed : 0;
    machine[size_t(Machine::Fills)] += filling && !wasFilling;
    machine[size_t(Machine::Tea)] += tea && !wasTea;
    wasFilling = filling;
    wasTea = tea;
}

void Counters::groupWear(int group, uint32_t valveMs, uint32_t pulses)
{
    auto &values = totals.groups[group - 1];
    values[size_t(Group::ValveMs)] += valveMs;
    values[size_t(Group::Pulses)] += pulses;
}

void Counters::extraction(int group, uint8_t button, bool interrupted)
{
    auto &values = totals.groups[group - 1];
    ++values[button];
    ++values[size_t(Group::Extractions)];
    values[size_t(Group::Interrupted)] += interrupted;
    if (extractions < batchSize)
        ++extractions;
}

void Counters::backflush(int group)
{
    ++totals.groups[group - 1][size_t(Group::Backflushes)];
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
    const bool saved = store.writeUsage(&record, sizeof(record));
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

void Counters::resetAll()
{
    totals.groups = {};
    totals.machine = {};
    loadState = LoadState::Ready;
    resetPending = true;
}
} // namespace usage
