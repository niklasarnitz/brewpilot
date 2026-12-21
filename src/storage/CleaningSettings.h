#pragma once

#include <array>
#include <cstdint>

namespace cleaning
{
struct Settings
{
    uint32_t pumpMs = 10000;
    uint32_t pauseMs = 5000;
    uint32_t cycles = 5; // Limited by the existing 8-bit cycle telemetry.
    uint32_t reminderEvery = 100; // Zero disables the warning, not counting.
};

struct Status
{
    uint32_t reminderEvery;
    std::array<uint64_t, 2> sinceCleaning;
    std::array<bool, 2> reminder;
    bool concurrentBrewing;
    bool countsReliable; // No unresolved storage fault; normal writes are still batched.
};
} // namespace cleaning
