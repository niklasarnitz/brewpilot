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
        shots::Bytes bytes{};
        shots::Record record;
        const auto status = preferences.readShot(slot, bytes);
        if (status == Read::Missing)
            continue;
        const uint32_t bit = uint32_t(1) << slot;
        if (status == Read::Loaded && shots::decode(bytes, slot, record))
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
    uint32_t boot = 0;
    const auto status = preferences.readULong(PreferenceKey::BootCount, boot);
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::ShotBoot), status == Read::Unreadable);
    if (status == Read::Unreadable)
        boot = log.records[shots::newest(log) % shots::capacity].boot;
    log.boot = uint16_t(boot + 1);
    preferences.close();
    journal.condition(Code::HistoryUnreadable, 0, unreadableSlots != 0, int32_t(unreadableSlots));
    if (unreadableSlots)
    {
        // The hidden record may own the newest synced sequence. Don't allocate
        // IDs or overwrite slots until all records can be accounted for.
        retryLoadAt = esp_timer_get_time() + retryMicros;
        return;
    }
    retryLoadAt = 0;
    if (status != Read::Unreadable)
        preferences.setULong(PreferenceKey::BootCount, log.boot);
    if (ready)
        appendReady();
}

void ShotHistory::submit(shots::Record record, time_t now)
{
    record.uptime = uint32_t(esp_timer_get_time() / 1000000);
    record.unixTime = now > 1700000000 ? uint32_t(now) : 0;
    if (count == pending.size())
    {
        // A prolonged outage retains the same window as the flash log.
        std::move(pending.begin() + 1, pending.end(), pending.begin());
        --count;
        if (ready)
            --ready;
    }
    pending[count++] = {record, false};
}

void ShotHistory::abortSettlement(unsigned group)
{
    for (unsigned i = ready; i < count; ++i)
        if (pending[i].record.group == group && !pending[i].settled)
            pending[i].record.outcome = uint8_t(shots::Outcome::Aborted);
}

bool ShotHistory::commit(int16_t weight)
{
    return commit({weight, weight});
}

bool ShotHistory::commit(const std::array<std::optional<int16_t>, 2> &weights)
{
    // Freeze a group's reading while an earlier closure or startup delays assigning its sequence.
    for (unsigned i = ready; i < count; ++i)
    {
        auto &[record, settled] = pending[i];
        if (settled) continue;
        if (record.flags & shots::ByWeight)
        {
            const auto &weight = weights[record.group - 1];
            if (!weight) continue;
            record.weight = *weight;
        }
        else
            record.weight = shots::unknownWeight;
        settled = true;
    }
    while (ready < count && pending[ready].settled) ++ready;
    if (!ready || retryLoadAt)
        return false;
    appendReady();
    return true;
}

void ShotHistory::appendReady()
{
    for (unsigned i = 0; i < ready; ++i)
    {
        auto &record = pending[i].record;
        record.boot = log.boot;
        record.seq = shots::newest(log) + 1;
        log.records[record.seq % shots::capacity] = record;
        saveAt[record.seq % shots::capacity] = -1;
        appLog("SHOT", "Group %d: shot %" PRIu32 " recorded, %u.%u s, %u pulses", record.group, record.seq,
               record.durationTenths / 10, record.durationTenths % 10, record.pulses);
    }
    std::move(pending.begin() + ready, pending.begin() + count, pending.begin());
    count -= ready;
    ready = 0;
}

bool ShotHistory::save(PreferenceHelper &preferences)
{
    const auto now = esp_timer_get_time();
    const bool recovering = retryLoadAt != 0;
    if (recovering)
    {
        if (now < retryLoadAt)
            return false;
        load(preferences);
        if (retryLoadAt)
            return false;
    }
    // Start at the oldest slot, including across ring wrap. Even a failed attempt
    // consumes this pass's write budget, but its backoff won't block later shots.
    const auto newest = shots::newest(log);
    for (unsigned i = 1; i <= shots::capacity; ++i)
    {
        const unsigned slot = (newest % shots::capacity + i) % shots::capacity;
        if (!saveAt[slot] || now < saveAt[slot])
            continue;
        const auto &record = log.records[slot];
        const bool saved = preferences.writeShot(slot, shots::encode(record));
        journal.condition(Code::HistoryWrite, uint8_t(slot), !saved);
        saveAt[slot] = saved ? 0 : now + retryMicros;
        appLog("SHOT", "Shot %" PRIu32 " %s", record.seq, saved ? "saved" : "NOT saved");
        break;
    }
    return recovering;
}

bool ShotHistory::storageFault() const { return retryLoadAt != 0; }

const shots::Log &ShotHistory::entries() const { return log; }
