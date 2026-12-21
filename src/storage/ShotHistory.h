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
    int64_t retryIdentityAt = 0;
    int64_t retryNamespaceAt = 0;
    uint64_t syncNamespace = 0;
    uint32_t epoch = 0;
    uint32_t serial = 0;
    void reserveIdentity(PreferenceHelper &preferences);
    void loadNamespace(PreferenceHelper &preferences);
    void retryMetadata(PreferenceHelper &preferences, int64_t now);
    // A slot known to exist stays suspect until it reads successfully, even if NVS drops it.
    uint32_t unreadableSlots = 0;
    bool appendReady();
    // Zero is clean, -1 is newly committed, otherwise a retry deadline in esp_timer microseconds.
    std::array<int64_t, shots::capacity> saveAt{};

public:
    static constexpr uint32_t shotsPerEpoch = UINT16_MAX;
    // Reads the stored shots and counts this boot.
    void load(PreferenceHelper &preferences);
    // Machine task, at applied valve opening. Zero when no range has been reserved.
    shots::Id startShot();
    // Stamps the record with the time of the shot's end. SNTP sets the wall clock once Wi-Fi connects; a
    // time before 2023-11-14 is seconds since boot, not a date.
    void submit(shots::Record record, time_t now = time(nullptr));
    void abortSettlement(unsigned group);
    // Moves the finished shots into the log in RAM, save() writes them to flash. True when the log changed.
    bool commit(const std::array<std::optional<int16_t>, 2> &weights);
    // Attempts at most one dirty slot per idle pass. True if recovery changed the published log.
    bool save(PreferenceHelper &preferences, bool writeSlots = true);
    bool storageFault() const;
    uint64_t historyNamespace() const;
    const shots::Log &entries() const;
};
