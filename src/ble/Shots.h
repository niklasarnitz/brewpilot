#pragma once

#include <algorithm>
#include <array>
#include <stdint.h>
#include <type_traits>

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
using Id = uint64_t; // Zero means no stable ID is available.

enum class Outcome : uint8_t { Target, Stopped, Aborted };
constexpr uint8_t ByWeight = 1;
constexpr uint8_t Programming = 2;

struct Record
{
    uint32_t seq = 0; // Zero marks an empty slot.
    uint32_t unixTime = 0;
    uint16_t boot = 0;
    uint32_t uptime = 0;
    uint8_t group = 0;
    uint8_t button = 0;
    uint8_t outcome = 0;
    uint8_t flags = 0;
    // The duration in tenths of a second and the target weight in tenths of a gram.
    uint16_t durationTenths = 0;
    uint16_t pulses = 0;
    uint16_t targetPulses = 0;
    uint16_t targetTenths = 0;
    int16_t weight = unknownWeight;
    int16_t correction = 0;
    Id id = 0;
};

using Bytes = std::array<uint8_t, recordSize>;
using StoredBytes = std::array<uint8_t, recordSize + sizeof(Id)>;
using Page = std::array<uint8_t, headerSize + perRead * recordSize>;

// Slot seq % capacity holds each shot.
struct Log
{
    uint16_t boot = 0;
    std::array<Record, capacity> records{};
};

template <typename T> void put(uint8_t *&out, T value)
{
    using Bits = std::make_unsigned_t<T>;
    for (unsigned i = 0; i < sizeof(T); ++i)
        *out++ = uint8_t(Bits(value) >> (8 * i));
}

template <typename T> T get(const uint8_t *&in)
{
    std::make_unsigned_t<T> value = 0;
    for (unsigned i = 0; i < sizeof(T); ++i)
        value |= std::make_unsigned_t<T>(*in++) << (8 * i);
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
    r.id = r.seq; // Imported IDs have a zero epoch and cannot collide with new shots.
    return r.seq && r.seq % capacity == slot;
}

// NVS replaces the legacy summary and its ID together. Keep the 30-byte wire format unchanged.
inline StoredBytes encodeStored(const Record &record)
{
    StoredBytes bytes{};
    const auto legacy = encode(record);
    auto *out = std::copy(legacy.begin(), legacy.end(), bytes.begin());
    put(out, record.id);
    return bytes;
}

inline bool decodeStored(const StoredBytes &bytes, size_t length, unsigned slot, Record &record)
{
    Bytes legacy{};
    std::copy_n(bytes.begin(), legacy.size(), legacy.begin());
    if (!decode(legacy, slot, record))
        return false;
    if (length == recordSize)
        return true;
    if (length != bytes.size())
        return false;
    const auto *in = bytes.data() + recordSize;
    record.id = get<Id>(in);
    return (record.id >> 32) != 0 && uint32_t(record.id) != 0;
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
    // Widen the cursor and iterator so a page ending at UINT32_MAX can terminate.
    const auto first = std::max<uint64_t>(uint64_t(cursor) + 1, oldest);
    for (auto seq = first; seq <= last && count < perRead; ++seq)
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
