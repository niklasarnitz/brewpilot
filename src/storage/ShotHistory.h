#pragma once

#include <time.h>
#include <optional>

#include "ble/Shots.h"
#include "storage/PreferenceHelper.h"

class ShotHistory
{
    shots::Log log{};
    // Cutoff order, including repeated closures on the same group. The first `ready`
    // records have settled but may still be waiting for the startup read.
    struct Pending { shots::Record record; bool settled; };
    std::array<Pending, shots::capacity> pending{};
    unsigned count = 0, ready = 0;
    int64_t retryLoadAt = 0;
    // A slot known to exist stays suspect until it reads successfully, even if NVS drops it.
    uint32_t unreadableSlots = 0;
    void appendReady();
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
    bool commit(const std::array<std::optional<int16_t>, 2> &weights);
    // Attempts at most one dirty record per idle pass. True if a startup retry restored the log for publication.
    bool save(PreferenceHelper &preferences);
    bool storageFault() const;
    const shots::Log &entries() const;
};
