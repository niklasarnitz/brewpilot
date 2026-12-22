#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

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
} // namespace usage
