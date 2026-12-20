#pragma once

#include <time.h>

#include "ble/Shots.h"
#include "storage/PreferenceHelper.h"

class ShotHistory
{
    shots::Log log{};
    // One finished shot per group, waiting for its weight to settle.
    std::array<shots::Record, 2> pending{};
    unsigned lastClosed = 0;
    // Zero is clean, -1 is newly committed, otherwise a retry deadline in esp_timer microseconds.
    std::array<int64_t, shots::capacity> saveAt{};

public:
    // Reads the stored shots and counts this boot.
    void load(PreferenceHelper &preferences);
    // Stamps the record with the time of the shot's end. SNTP sets the wall clock once Wi-Fi connects; a
    // time before 2023-11-14 is seconds since boot, not a date.
    void submit(shots::Record record, time_t now = time(nullptr));
    void abortSettlement(unsigned group);
    // Moves the finished shots into the log in RAM, save() writes them to flash. True when the log changed.
    bool commit(int16_t weight);
    // Call with group valves closed. Failed slots remain pending until saved or overwritten.
    void save(PreferenceHelper &preferences);
    const shots::Log &entries() const;
};
