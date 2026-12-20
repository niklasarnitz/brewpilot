#include "storage/ShotHistory.h"

#include "Log.h"
#include <esp_timer.h>
#include <inttypes.h>
#include <utility>

void ShotHistory::load(PreferenceHelper &preferences)
{
    if (!preferences.open())
        return;
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
    {
        shots::Bytes bytes{};
        shots::Record record;
        if (preferences.readShot(slot, bytes) && shots::decode(bytes, slot, record))
            log.records[slot] = record;
    }
    log.boot = uint16_t(preferences.getULong(PreferenceKey::BootCount) + 1);
    preferences.close();
    preferences.setULong(PreferenceKey::BootCount, log.boot);
}

void ShotHistory::submit(shots::Record record, time_t now)
{
    record.boot = log.boot;
    record.uptime = uint32_t(esp_timer_get_time() / 1000000);
    record.unixTime = now > 1700000000 ? uint32_t(now) : 0;
    lastClosed = record.group - 1;
    pending[lastClosed] = record;
}

void ShotHistory::abortSettlement(unsigned group)
{
    pending[group - 1].outcome = uint8_t(shots::Outcome::Aborted);
}

bool ShotHistory::commit(int16_t weight)
{
    bool changed = false;
    // If both valves closed while a weight was settling, commit in cutoff order.
    for (unsigned index : {1u - lastClosed, lastClosed})
    {
        auto &waiting = pending[index];
        if (!waiting.group)
            continue;
        auto record = std::exchange(waiting, {});
        changed = true;
        record.seq = shots::newest(log) + 1;
        // Only a weight shot owns the scale, so any other reading belongs to another drink.
        record.weight = record.flags & shots::ByWeight ? weight : shots::unknownWeight;
        log.records[record.seq % shots::capacity] = record;
        saveAt[record.seq % shots::capacity] = -1;
        appLog("SHOT", "Group %d: shot %" PRIu32 " recorded, %u.%u s, %u pulses", record.group, record.seq,
               record.durationTenths / 10, record.durationTenths % 10, record.pulses);
    }
    return changed;
}

void ShotHistory::save(PreferenceHelper &preferences)
{
    constexpr int64_t retryMicros = 5000000;
    const auto now = esp_timer_get_time();
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
    {
        if (!saveAt[slot] || now < saveAt[slot])
            continue;
        const auto &record = log.records[slot];
        const bool saved = preferences.writeShot(slot, shots::encode(record));
        saveAt[slot] = saved ? 0 : now + retryMicros;
        appLog("SHOT", "Shot %" PRIu32 " %s", record.seq, saved ? "saved" : "NOT saved");
    }
}

const shots::Log &ShotHistory::entries() const { return log; }
