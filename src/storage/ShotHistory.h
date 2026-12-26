#pragma once

#include <time.h>
#include <optional>

#include "domain/Shots.h"
#include "storage/PreferenceHelper.h"
#include "storage/RetryDelay.h"

class ShotHistory
{
    shots::Log log{};
    // Cutoff order, including repeated closures on the same group. The first `ready`
    // records have settled but may still be waiting for the startup read.
    struct Pending { shots::Record record; bool settled; };
    std::array<Pending, shots::capacity> pending{};
    unsigned count = 0, ready = 0;
    RetryDelay loadRetry, bootRetry, namespaceRetry;
    uint64_t syncNamespace = 0;
    uint32_t boot = 0; // Zero until reserved. The upper half of every shot ID.
    uint32_t serial = 0;
    bool dropShots(PreferenceHelper &preferences, bool withBoot);
    void reserveBoot(PreferenceHelper &preferences);
    void loadNamespace(PreferenceHelper &preferences);
    void retryMetadata(PreferenceHelper &preferences);
    // Slots that exist but could not be read. They may hold the newest shot.
    uint32_t hiddenSlots = 0;
    void appendReady();
    // Slots not yet in flash, and when to write them.
    std::array<RetryDelay, shots::capacity> unsaved{};

public:
    // Reads the stored shots and numbers this boot, for the journal too.
    void load(PreferenceHelper &preferences);
    // Machine task, at applied valve opening. Zero until the boot has a number.
    shots::Id startShot();
    // The applied valve closure supplies uptime. A wall clock before 2023-11-14 is not a date.
    void submit(shots::Record record, bool awaitingWeight, uint64_t closedAt, time_t now = time(nullptr));
    void abortSettlement(unsigned group);
    // Moves the finished shots into the log in RAM, save() writes them to flash.
    void commit(const std::array<std::optional<int16_t>, 2> &weights);
    // Attempts at most one dirty slot per idle pass.
    void save(PreferenceHelper &preferences, bool writeSlots = true);
    bool storageFault() const;
    uint64_t historyNamespace() const;
    const shots::Log &entries() const;
};
