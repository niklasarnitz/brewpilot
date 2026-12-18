#pragma once

#include "ble/Shots.h"
#include "storage/PreferenceHelper.h"

namespace shots
{
Bytes encode(const Record &record);
// Rejects an empty record and one stored in another slot.
bool decode(const Bytes &bytes, unsigned slot, Record &record);
uint32_t newest(const Log &log);
// The header followed by the oldest records after cursor; length receives the used size.
Page page(const Log &log, uint32_t cursor, unsigned &length);
} // namespace shots

class ShotHistory
{
    shots::Log log{};
    // One finished shot per group, waiting for its weight to settle.
    std::array<shots::Record, 2> pending{};
    uint32_t lastMillis = 0, wraps = 0, unixNow = 0;

public:
    void load(PreferenceHelper &preferences);
    // Call once per loop with the wall clock, or 0 while it is unknown.
    void tick(uint32_t unixTime);
    uint32_t uptime() const;
    // Stamps the record with the time of the shot's end.
    void submit(shots::Record record);
    bool waiting(int group) const;
    void commit(int group, int16_t weight, PreferenceHelper &preferences);
    const shots::Log &entries() const;
};
