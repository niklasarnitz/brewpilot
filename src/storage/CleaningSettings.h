#pragma once

#include <array>
#include <cstdint>

namespace cleaning
{
struct Settings
{
    uint32_t pumpMs = 10000;
    uint32_t pauseMs = 5000;
    uint32_t cycles = 5; // The active cycle fits in one telemetry byte.
    uint32_t reminderEvery = 100; // Zero disables the warning, not counting.
};

inline constexpr std::array fields{&Settings::pumpMs, &Settings::pauseMs, &Settings::cycles, &Settings::reminderEvery};
enum class Storage : uint8_t { Ready, Unreadable, Unavailable };
enum class Result : uint8_t { Saved, Busy, StorageError, Invalid };

struct Status
{
    uint32_t reminderEvery;
    std::array<uint64_t, 2> sinceCleaning;
    std::array<bool, 2> reminder;
    bool concurrentBrewing;
    bool countsReliable; // No unresolved storage fault; normal writes are still batched.
};
} // namespace cleaning
