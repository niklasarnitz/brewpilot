#pragma once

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
} // namespace cleaning
