#pragma once

#include <algorithm>
#include <array>
#include <stdint.h>

// The last shots, kept in flash and read over BLE (docs/firmware.md).
namespace shots
{
constexpr unsigned capacity = 20;
constexpr unsigned perRead = 8;
constexpr unsigned recordSize = 30;
constexpr unsigned headerSize = 8;
// Shorter extractions are flushes, not shots.
constexpr uint32_t minimumMs = 5000;
constexpr int16_t unknownWeight = INT16_MIN;

enum class Outcome : uint8_t { Target, Stopped, Aborted };
enum Flags : uint8_t { ByWeight = 1, Programming = 2 };

struct Record
{
    uint32_t seq = 0; // Zero marks an empty slot.
    uint32_t unixTime = 0;
    uint16_t boot = 0;
    uint32_t uptime = 0;
    uint8_t group = 0, button = 0, outcome = 0, flags = 0;
    // The duration in tenths of a second and the target weight in tenths of a gram.
    uint16_t durationTenths = 0, pulses = 0, targetPulses = 0, targetTenths = 0;
    int16_t weight = unknownWeight, correction = 0;
};

using Bytes = std::array<uint8_t, recordSize>;
using Page = std::array<uint8_t, headerSize + perRead * recordSize>;

// Slot seq % capacity holds each shot.
struct Log
{
    uint16_t boot = 0;
    std::array<Record, capacity> records{};
};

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

inline Bytes encode(const Record &r)
{
    Bytes bytes{};
    uint8_t *out = bytes.data();
    put(out, r.seq);
    put(out, r.unixTime);
    put(out, r.boot);
    put(out, r.uptime);
    for (uint8_t value : {r.group, r.button, r.outcome, r.flags})
        put(out, value);
    for (uint16_t value : {r.durationTenths, r.pulses, r.targetPulses, r.targetTenths})
        put(out, value);
    put(out, r.weight);
    put(out, r.correction);
    return bytes;
}

// Rejects an empty record and one stored in another slot.
inline bool decode(const Bytes &bytes, unsigned slot, Record &r)
{
    const uint8_t *in = bytes.data();
    r.seq = get<uint32_t>(in);
    r.unixTime = get<uint32_t>(in);
    r.boot = get<uint16_t>(in);
    r.uptime = get<uint32_t>(in);
    r.group = get<uint8_t>(in);
    r.button = get<uint8_t>(in);
    r.outcome = get<uint8_t>(in);
    r.flags = get<uint8_t>(in);
    r.durationTenths = get<uint16_t>(in);
    r.pulses = get<uint16_t>(in);
    r.targetPulses = get<uint16_t>(in);
    r.targetTenths = get<uint16_t>(in);
    r.weight = get<int16_t>(in);
    r.correction = get<int16_t>(in);
    return r.seq && r.seq % capacity == slot;
}

// The seq of the latest shot, 0 for an empty log.
inline uint32_t newest(const Log &log)
{
    uint32_t seq = 0;
    for (const auto &record : log.records)
        seq = std::max(seq, record.seq);
    return seq;
}

// The header followed by the oldest records after cursor; length receives the used size.
inline Page page(const Log &log, uint32_t cursor, unsigned &length)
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
    // A cursor at or past the newest shot gets the header alone; cursor + 1 would wrap at 0xFFFFFFFF.
    for (uint32_t seq = cursor >= oldest ? cursor + 1 : oldest; cursor < last && seq <= last && count < perRead; ++seq)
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
