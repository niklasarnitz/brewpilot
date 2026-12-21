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
constexpr int64_t retryMicros = 5000000;
}

void ShotHistory::load(PreferenceHelper &preferences)
{
    if (!preferences.open())
    {
        journal.condition(Code::HistoryUnreadable, 0, true);
        retryLoadAt = esp_timer_get_time() + retryMicros;
        return;
    }
    using Read = PreferenceHelper::Read;
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
    {
        shots::Record record;
        const auto status = preferences.readShot(slot, record);
        if (status == Read::Missing)
            continue;
        const uint32_t bit = uint32_t(1) << slot;
        if (status == Read::Loaded)
        {
            log.records[slot] = record;
            unreadableSlots &= ~bit;
        }
        else
        {
            if (!(unreadableSlots & bit))
                appLog("SHOT", "Invalid or unreadable record in slot %u", slot);
            unreadableSlots |= bit;
        }
    }
    if (!epoch && !retryIdentityAt)
        reserveIdentity(preferences);
    if (!syncNamespace && !retryNamespaceAt)
        loadNamespace(preferences);
    uint32_t boot = 0;
    const auto status = preferences.readULong(PreferenceKey::BootCount, boot);
    const bool bootUnreadable = status == Read::Unreadable || status == Read::Unavailable;
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::ShotBoot), bootUnreadable);
    if (bootUnreadable)
        boot = log.records[shots::newest(log) % shots::capacity].boot;
    log.boot = uint16_t(boot + 1);
    preferences.close();
    journal.condition(Code::HistoryUnreadable, 0, unreadableSlots != 0, int32_t(unreadableSlots));
    if (unreadableSlots)
    {
        // The hidden record may own the newest sequence. Don't allocate sequences
        // or overwrite slots until all records can be accounted for.
        retryLoadAt = esp_timer_get_time() + retryMicros;
        return;
    }
    retryLoadAt = 0;
    if (status != Read::Unreadable)
        preferences.setULong(PreferenceKey::BootCount, log.boot);
}

void ShotHistory::reserveIdentity(PreferenceHelper &preferences)
{
    uint32_t highestStoredEpoch = 0;
    for (const auto &record : log.records)
        highestStoredEpoch = std::max(highestStoredEpoch, uint32_t(record.id >> 32));
    using Read = PreferenceHelper::Read;
    const auto status = preferences.reserveShotEpoch(epoch, highestStoredEpoch, unreadableSlots != 0);
    const bool saved = status == Read::Loaded;
    if (saved)
        serial = 0;
    constexpr auto context = uint8_t(diagnostics::Setting::ShotIdentity);
    journal.condition(Code::SettingsUnreadable, context, status == Read::Unreadable);
    journal.condition(Code::SettingsWrite, context, status == Read::Unavailable);
    retryIdentityAt = saved ? 0 : esp_timer_get_time() + retryMicros;
}

void ShotHistory::loadNamespace(PreferenceHelper &preferences)
{
    using Read = PreferenceHelper::Read;
    const auto status = preferences.loadHistoryNamespace(syncNamespace, epoch != 0);
    constexpr auto context = uint8_t(diagnostics::Setting::ShotNamespace);
    journal.condition(Code::SettingsUnreadable, context, status == Read::Unreadable);
    journal.condition(Code::SettingsWrite, context, status == Read::Unavailable);
    retryNamespaceAt = syncNamespace ? 0 : esp_timer_get_time() + retryMicros;
}

shots::Id ShotHistory::startShot()
{
    if (!epoch || serial == shotsPerEpoch)
        return 0;
    return (shots::Id(epoch) << 32) | ++serial;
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

bool ShotHistory::commit(const std::array<std::optional<int16_t>, 2> &weights)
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
    return !retryLoadAt && appendReady();
}

bool ShotHistory::appendReady()
{
    unsigned i = 0;
    for (; i < ready; ++i)
    {
        auto &record = pending[i].record;
        if (!record.id)
            record.id = startShot();
        if (!record.id)
            break;
        record.boot = log.boot;
        record.seq = shots::newest(log) + 1;
        log.records[record.seq % shots::capacity] = record;
        saveAt[record.seq % shots::capacity] = -1;
        appLog("SHOT", "Group %d: shot %" PRIu32 " recorded, %u.%u s, %u pulses", record.group, record.seq,
               record.durationTenths / 10, record.durationTenths % 10, record.pulses);
    }
    if (!i)
        return false;
    std::move(pending.begin() + i, pending.begin() + count, pending.begin());
    count -= i;
    ready -= i;
    return true;
}

void ShotHistory::retryMetadata(PreferenceHelper &preferences, int64_t now)
{
    const bool reserve = (retryIdentityAt || serial == shotsPerEpoch) && now >= retryIdentityAt;
    const bool reloadNamespace = retryNamespaceAt && now >= retryNamespaceAt;
    if (!reserve && !reloadNamespace)
        return;
    if (preferences.open())
    {
        if (reserve) reserveIdentity(preferences);
        if (reloadNamespace) loadNamespace(preferences);
        preferences.close();
    }
    else
    {
        if (reserve) retryIdentityAt = now + retryMicros;
        if (reloadNamespace) retryNamespaceAt = now + retryMicros;
    }
}

bool ShotHistory::save(PreferenceHelper &preferences, bool writeSlots)
{
    const auto now = esp_timer_get_time();
    retryMetadata(preferences, now);
    const bool recovering = retryLoadAt != 0;
    if (recovering)
    {
        if (now < retryLoadAt)
            return false;
        load(preferences);
        if (retryLoadAt)
            return false;
    }
    const bool committed = appendReady();
    const bool changed = recovering || committed;
    if (!writeSlots)
        return changed;
    // Start at the oldest slot, including across ring wrap. Even a failed attempt
    // consumes this pass's write budget, but its backoff won't block later shots.
    const auto newest = shots::newest(log);
    for (unsigned i = 1; i <= shots::capacity; ++i)
    {
        const unsigned slot = (newest % shots::capacity + i) % shots::capacity;
        if (!saveAt[slot] || now < saveAt[slot])
            continue;
        const auto &record = log.records[slot];
        const bool saved = preferences.writeShot(slot, shots::encodeStored(record));
        journal.condition(Code::HistoryWrite, uint8_t(slot), !saved);
        saveAt[slot] = saved ? 0 : now + retryMicros;
        appLog("SHOT", "Shot %" PRIu32 " %s", record.seq, saved ? "saved" : "NOT saved");
        break;
    }
    return changed;
}

bool ShotHistory::storageFault() const { return retryLoadAt != 0 || retryIdentityAt != 0 || retryNamespaceAt != 0; }

uint64_t ShotHistory::historyNamespace() const { return syncNamespace; }

const shots::Log &ShotHistory::entries() const { return log; }
