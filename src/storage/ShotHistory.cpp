#include "storage/ShotHistory.h"

#include "Log.h"
#include <Arduino.h>
#include <algorithm>
#include <inttypes.h>

namespace shots
{
namespace
{
template <typename T> void put(uint8_t *&out, T value)
{
    for (unsigned i = 0; i < sizeof(T); ++i)
        *out++ = uint8_t(uint32_t(value) >> (8 * i));
}

template <typename T> T get(const uint8_t *&in)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < sizeof(T); ++i)
        value |= uint32_t(*in++) << (8 * i);
    return T(value);
}
} // namespace

Bytes encode(const Record &r)
{
    Bytes bytes{};
    uint8_t *out = bytes.data();
    put(out, r.seq);
    put(out, r.unixTime);
    put(out, r.boot);
    put(out, r.uptime);
    for (uint8_t value : {r.group, r.button, r.outcome, r.flags})
        put(out, value);
    for (uint16_t value : {r.tenths, r.pulses, r.targetPulses, r.targetTenths})
        put(out, value);
    put(out, r.weight);
    put(out, r.correction);
    return bytes;
}

bool decode(const Bytes &bytes, unsigned slot, Record &r)
{
    const uint8_t *in = bytes.data();
    r.seq = get<uint32_t>(in);
    r.unixTime = get<uint32_t>(in);
    r.boot = get<uint16_t>(in);
    r.uptime = get<uint32_t>(in);
    for (uint8_t *value : {&r.group, &r.button, &r.outcome, &r.flags})
        *value = get<uint8_t>(in);
    for (uint16_t *value : {&r.tenths, &r.pulses, &r.targetPulses, &r.targetTenths})
        *value = get<uint16_t>(in);
    r.weight = get<int16_t>(in);
    r.correction = get<int16_t>(in);
    return r.seq && r.seq % capacity == slot;
}

uint32_t newest(const Log &log)
{
    uint32_t seq = 0;
    for (const auto &record : log.records)
        seq = record.seq > seq ? record.seq : seq;
    return seq;
}

Page page(const Log &log, uint32_t cursor, unsigned &length)
{
    Page bytes{};
    const uint32_t last = newest(log);
    uint8_t *out = bytes.data();
    put(out, uint8_t(1));
    put(out, log.boot);
    put(out, last);
    uint8_t &count = *out++;
    // Every stored seq lies within the last `capacity` numbers.
    const uint32_t oldest = last > capacity ? last - capacity + 1 : 1;
    for (uint32_t seq = cursor >= oldest ? cursor + 1 : oldest; seq <= last && count < perRead; ++seq)
    {
        const auto &record = log.records[seq % capacity];
        if (record.seq != seq)
            continue;
        const auto encoded = encode(record);
        out = std::copy(encoded.begin(), encoded.end(), out);
        ++count;
    }
    length = unsigned(out - bytes.data());
    return bytes;
}
} // namespace shots

void ShotHistory::load(PreferenceHelper &preferences)
{
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
    {
        shots::Bytes bytes{};
        shots::Record record;
        if (preferences.readShot(slot, bytes) && shots::decode(bytes, slot, record))
            log.records[slot] = record;
    }
    log.boot = uint16_t(preferences.getULong(PreferenceKey::BootCount) + 1);
}

void ShotHistory::tick(time_t unixTime)
{
    const uint32_t now = millis();
    wraps += now < lastMillis;
    lastMillis = now;
    unixNow = unixTime > 1700000000 ? uint32_t(unixTime) : 0;
}

uint32_t ShotHistory::uptime() const
{
    return uint32_t(((uint64_t(wraps) << 32) | lastMillis) / 1000);
}

void ShotHistory::submit(shots::Record record)
{
    tick(unixNow);
    record.boot = log.boot;
    record.uptime = uptime();
    record.unixTime = unixNow;
    pending[record.group - 1] = record;
}

bool ShotHistory::waiting(int group) const { return pending[group - 1].group != 0; }

void ShotHistory::commit(int group, int16_t weight)
{
    auto record = pending[group - 1];
    pending[group - 1] = {};
    record.seq = shots::newest(log) + 1;
    // Only a weight shot owns the scale, so any other reading belongs to another drink.
    record.weight = record.flags & shots::ByWeight ? weight : shots::unknownWeight;
    log.records[record.seq % shots::capacity] = record;
    unsaved[record.seq % shots::capacity] = true;
    appLog("SHOT", "Group %d: shot %" PRIu32 " recorded, %u.%u s, %u pulses", group, record.seq,
           record.tenths / 10, record.tenths % 10, record.pulses);
}

void ShotHistory::save(PreferenceHelper &preferences)
{
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
    {
        if (!unsaved[slot])
            continue;
        unsaved[slot] = false;
        const auto &record = log.records[slot];
        const bool saved = preferences.writeShot(slot, shots::encode(record));
        appLog("SHOT", "Shot %" PRIu32 " %s", record.seq, saved ? "saved" : "NOT saved");
    }
}

const shots::Log &ShotHistory::entries() const { return log; }
