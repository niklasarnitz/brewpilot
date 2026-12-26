#pragma once

#include "domain/Usage.h"
#include "storage/StoredRecord.h"
#include <array>
#include <cstdint>

namespace usage
{
// On-flash USAGE snapshot. Both variants share the same physical group order.
struct Record
{
    static constexpr uint64_t format = 1;
    uint64_t version;
    Totals totals;
};
static_assert(sizeof(Record) == 224);

// Owned by the machine loop. Reset methods schedule persistence at the next idle pass.
class Counters
{
    Totals totals{};
    uint64_t clock = 0;
    uint64_t savedAt = 0;
    RetryDelay writeRetry;
    uint32_t sampledAt = 0;
    unsigned extractions = 0;
    bool wasFilling = false;
    bool wasTea = false;
    bool wasPumping = false;
    bool resetPending = false;
    bool storageReliable = true;
    std::array<bool, 2> cleaned{};
    StoredRecord record{diagnostics::Setting::Usage};
    bool replaceStored = false; // A full reset came before the snapshot could be read.

    void read(PreferenceHelper &store);
    void mergeStoredUsage(const Totals &stored);
    void clearCleaning(int group);

public:
    void load(PreferenceHelper &store);
    void sample(uint32_t now, bool filling, bool tea, bool pump);
    void groupWear(int group, uint32_t valveMs, uint32_t pulses);
    void extraction(int group, uint8_t button, bool interrupted, uint32_t elapsedMs);
    void backflush(int group);
    void persist(PreferenceHelper &store, bool idle);

    const Totals &values() const;
    bool countsReliable() const;
    bool reset(int group, Group counter);
    bool reset(Machine counter);
    bool resetGroup(int group);
    bool resetCleaning(int group);
    void resetAll();
};
} // namespace usage
