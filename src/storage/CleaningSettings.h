#pragma once

#include <array>
#include <cstdint>

namespace cleaning
{
inline constexpr uint32_t maxPhaseMs = 20000; // Pump time and pause each.
inline constexpr uint32_t maxCycles = 10;

struct Settings
{
    uint32_t pumpMs = 10000;
    uint32_t pauseMs = 5000;
    uint32_t cycles = 5;
    uint32_t reminderEvery = 50; // Zero disables the warning, not counting.

    bool valid() const;
};

inline constexpr std::array fields{&Settings::pumpMs, &Settings::pauseMs, &Settings::cycles, &Settings::reminderEvery};

struct Status
{
    uint32_t reminderEvery;
    std::array<uint64_t, 2> sinceCleaning;
    std::array<bool, 2> reminder;
    bool concurrentBrewing;
    bool countsReliable; // No unresolved storage fault; normal writes are still batched.
};
} // namespace cleaning
