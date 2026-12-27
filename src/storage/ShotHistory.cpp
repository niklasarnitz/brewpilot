#include "storage/ShotHistory.h"

#include "Log.h"
#include "storage/Diagnostics.h"
#include <algorithm>
#include <esp_timer.h>
#include <inttypes.h>

namespace
{
using diagnostics::Code;
using diagnostics::journal;
}

void ShotHistory::load(PreferenceHelper &preferences)
{
    if (!preferences.open())
    {
        journal.condition(Code::HistoryUnreadable, 0, true);
        loadRetry.start();
        return;
    }
    using Read = PreferenceHelper::Read;
    hiddenSlots = 0;
    uint32_t droppedSlots = 0;
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
    {
        shots::Record record;
        auto status = preferences.readShot(slot, record);
        if (status == Read::Unreadable)
        {
            status = preferences.dropShot(slot);
            if (status == Read::Missing)
                droppedSlots |= uint32_t(1) << slot;
        }
        if (status == Read::Loaded)
            log.records[slot] = record;
        else if (status == Read::Unavailable)
            hiddenSlots |= uint32_t(1) << slot;
    }
    // One entry for all of them. One each could push everything else out of the journal.
    if (droppedSlots)
        journal.record(Code::HistoryUnreadable, diagnostics::droppedShots, int32_t(droppedSlots));
    if (!boot && !bootRetry.pending())
        reserveBoot(preferences);
    if (!syncNamespace && !namespaceRetry.pending())
        loadNamespace(preferences);
    preferences.close();
    journal.lastingCondition(Code::HistoryUnreadable, 0, hiddenSlots != 0, int32_t(hiddenSlots));
    if (hiddenSlots)
    {
        // The hidden record may own the newest sequence. Don't allocate sequences
        // or overwrite slots until all records can be accounted for.
        loadRetry.start();
        return;
    }
    loadRetry.clear();
}

bool ShotHistory::dropShots(PreferenceHelper &preferences, bool withBoot)
{
    // Without their numbering, stored shots would collide with new ones. The app keeps its own copies.
    if (!preferences.dropShots(withBoot))
        return false;
    appLog("SHOT", "Removed stored shots with unreadable numbering");
    const auto setting = withBoot ? diagnostics::Setting::ShotIdentity : diagnostics::Setting::ShotNamespace;
    journal.record(Code::SettingsUnreadable, uint8_t(setting), diagnostics::dropped);
    log = {};
    unsaved = {};
    syncNamespace = 0;
    return true;
}

void ShotHistory::reserveBoot(PreferenceHelper &preferences)
{
    // A late journal read can raise the boot number. Published shot IDs cannot be renumbered.
    if (journal.awaitingBaseline())
    {
        bootRetry.start();
        return;
    }
    uint32_t highestStored = 0;
    for (const auto &record : log.records)
        highestStored = std::max(highestStored, uint32_t(record.id >> 32));
    using Read = PreferenceHelper::Read;
    const auto reserve = [&] {
        return preferences.reserveBoot(boot, journal.entries().boot, highestStored, hiddenSlots != 0);
    };
    auto status = reserve();
    const bool dropped = status == Read::Unreadable && dropShots(preferences, true);
    if (dropped)
    {
        highestStored = 0;
        status = reserve();
    }
    const bool saved = status == Read::Loaded;
    constexpr auto context = uint8_t(diagnostics::Setting::ShotIdentity);
    journal.condition(Code::SettingsUnreadable, context, status == Read::Unreadable);
    journal.condition(Code::SettingsWrite, context, status == Read::Unavailable);
    if (saved)
    {
        journal.setBoot(boot);
        bootRetry.clear();
    }
    else
        bootRetry.start();
    if (dropped)
        loadNamespace(preferences); // The old one went with the shots.
}

void ShotHistory::loadNamespace(PreferenceHelper &preferences)
{
    using Read = PreferenceHelper::Read;
    const auto earlierShots = [this] {
        return std::any_of(log.records.begin(), log.records.end(), [this](const shots::Record &record) {
            return record.id && uint32_t(record.id >> 32) != boot;
        });
    };
    const auto read = [&] {
        return preferences.loadHistoryNamespace(syncNamespace, boot != 0, earlierShots(), hiddenSlots != 0);
    };
    auto status = read();
    if (status == Read::Unreadable && dropShots(preferences, false))
        status = read();
    constexpr auto context = uint8_t(diagnostics::Setting::ShotNamespace);
    journal.condition(Code::SettingsUnreadable, context, status == Read::Unreadable);
    journal.condition(Code::SettingsWrite, context, status == Read::Unavailable);
    if (syncNamespace)
        namespaceRetry.clear();
    else
        namespaceRetry.start();
}

shots::Id ShotHistory::startShot()
{
    if (!boot)
        return 0;
    return (shots::Id(boot) << 32) | ++serial;
}

void ShotHistory::submit(shots::Record record, bool awaitingWeight, uint64_t closedAt, time_t now)
{
    const auto closedUptime = int64_t(closedAt / 1000);
    record.uptime = uint32_t(closedUptime);
    const auto closedWallTime = int64_t(now) - (esp_timer_get_time() / 1000000 - closedUptime);
    record.unixTime = closedWallTime > 1700000000 ? uint32_t(closedWallTime) : 0;
    if (count == pending.size())
    {
        // A prolonged outage retains the same window as the flash log.
        std::move(pending.begin() + 1, pending.end(), pending.begin());
        --count;
        if (ready)
            --ready;
    }
    pending[count++] = {record, !awaitingWeight};
}

void ShotHistory::abortSettlement(unsigned group)
{
    for (unsigned i = ready; i < count; ++i)
        if (pending[i].record.group == group && !pending[i].settled)
        {
            pending[i].record.outcome = uint8_t(shots::Outcome::Aborted);
            pending[i].settled = true;
        }
}

void ShotHistory::commit(const std::array<std::optional<int16_t>, 2> &weights)
{
    // Freeze a group's reading while an earlier closure or startup delays assigning its sequence.
    for (unsigned i = ready; i < count; ++i)
    {
        auto &[record, settled] = pending[i];
        if (settled) continue;
        const auto &weight = weights[record.group - 1];
        if (!weight.has_value()) continue;
        record.weight = *weight;
        settled = true;
    }
    while (ready < count && pending[ready].settled) ++ready;
    if (!loadRetry.pending())
        appendReady();
}

void ShotHistory::appendReady()
{
    unsigned i = 0;
    for (; i < ready; ++i)
    {
        auto &record = pending[i].record;
        if (!record.id)
            record.id = startShot();
        if (!record.id)
            break;
        record.boot = uint16_t(record.id >> 32);
        record.seq = shots::newest(log) + 1;
        log.records[record.seq % shots::capacity] = record;
        unsaved[record.seq % shots::capacity].start(0);
        appLog("SHOT", "Group %d: shot %" PRIu32 " recorded, %u.%u s, %u pulses", record.group, record.seq,
               record.durationTenths / 10, record.durationTenths % 10, record.pulses);
    }
    std::move(pending.begin() + i, pending.begin() + count, pending.begin());
    count -= i;
    ready -= i;
}

void ShotHistory::retryMetadata(PreferenceHelper &preferences)
{
    const bool reserve = bootRetry.due();
    const bool reloadNamespace = namespaceRetry.due();
    if (!reserve && !reloadNamespace)
        return;
    if (preferences.open())
    {
        if (reserve) reserveBoot(preferences);
        if (reloadNamespace) loadNamespace(preferences);
        preferences.close();
    }
    else
    {
        if (reserve) bootRetry.start();
        if (reloadNamespace) namespaceRetry.start();
    }
}

void ShotHistory::save(PreferenceHelper &preferences, bool writeSlots)
{
    retryMetadata(preferences);
    if (loadRetry.due())
        load(preferences);
    if (loadRetry.pending())
        return;
    appendReady();
    if (!writeSlots)
        return;
    // Start at the oldest slot, including across ring wrap. Even a failed attempt
    // consumes this pass's write budget, but its backoff won't block later shots.
    const auto newest = shots::newest(log);
    for (unsigned i = 1; i <= shots::capacity; ++i)
    {
        const unsigned slot = (newest % shots::capacity + i) % shots::capacity;
        if (!unsaved[slot].due())
            continue;
        const auto &record = log.records[slot];
        const bool saved = preferences.writeShot(slot, shots::encodeStored(record));
        journal.condition(Code::HistoryWrite, uint8_t(slot), !saved);
        if (saved)
            unsaved[slot].clear();
        else
            unsaved[slot].start();
        appLog("SHOT", "Shot %" PRIu32 " %s", record.seq, saved ? "saved" : "NOT saved");
        break;
    }
}

bool ShotHistory::storageFault() const { return loadRetry.pending() || bootRetry.pending() || namespaceRetry.pending(); }

uint64_t ShotHistory::historyNamespace() const { return syncNamespace; }

const shots::Log &ShotHistory::entries() const { return log; }
