#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

class PreferenceHelper;

namespace usage
{
enum class Group : uint8_t
{
    LeftSingle, LeftDouble, RightSingle, RightDouble, Continuous,
    Extractions, Interrupted, Backflushes, ValveMs, Pulses, Count
};
enum class Machine : uint8_t { Tea, Fills, FillMs, PumpMs, UptimeMs, Count };

struct Totals
{
    std::array<std::array<uint64_t, size_t(Group::Count)>, 2> groups;
    std::array<uint64_t, size_t(Machine::Count)> machine;
    std::array<uint64_t, 2> sinceCleaning;
};

// On-flash USAGE snapshot. Both variants share the same physical group order.
struct Record
{
    uint64_t version;
    Totals totals;
};
static_assert(sizeof(Record) == 224);

// Owned by the machine loop. Reset methods schedule persistence at the next idle pass.
class Counters
{
    enum class LoadState { Ready, Retry, Blocked };
    Totals totals{};
    uint64_t clock = 0;
    uint64_t savedAt = 0;
    uint64_t retryAt = 0;
    uint32_t sampledAt = 0;
    unsigned extractions = 0;
    bool wasFilling = false;
    bool wasTea = false;
    bool wasPumping = false;
    bool resetPending = false;
    bool discardStoredUsage = false;
    bool storageReliable = true;
    std::array<bool, 2> cleaned{};
    LoadState loadState = LoadState::Ready;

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
