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
static_assert(sizeof(Record) == 208);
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
    Record record{};
    using Read = PreferenceHelper::Read;
    const auto result = store.readUsage(&record, sizeof(record));
    if (result == Read::Missing)
        return;
    if (result == Read::Loaded && record.version == format)
        totals = record.totals;
    else
    {
        writeBlocked = true;
        diagnostics::journal.record(diagnostics::Code::SettingsUnreadable, context);
    }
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
    // Uptime itself changes while powered, so no separate dirty flag is needed for time batches.
    if (!idle || writeBlocked || clock < retryAt)
        return;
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
    savedAt = clock;
    extractions = 0;
    resetPending = false;
}

const Totals &Counters::values() const { return totals; }

bool Counters::reset(int group, Group counter)
{
    if (!installed(group) || counter >= Group::Count)
        return false;
    totals.groups[group - 1][size_t(counter)] = 0;
    resetPending = true;
    return true;
}

bool Counters::reset(Machine counter)
{
    if (counter >= Machine::Count)
        return false;
    totals.machine[size_t(counter)] = 0;
    resetPending = true;
    return true;
}

bool Counters::resetGroup(int group)
{
    if (!installed(group))
        return false;
    totals.groups[group - 1] = {};
    resetPending = true;
    return true;
}

void Counters::resetAll()
{
    totals = {};
    writeBlocked = false;
    resetPending = true;
}
} // namespace usage
