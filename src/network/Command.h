#pragma once

#include <stdint.h>

namespace network
{
// A setting changed from Home Assistant, applied by the machine loop.
struct Command
{
    enum class Kind : uint8_t { None, Cycles, Mode, Target, Dose };
    Kind kind = Kind::None;
    uint8_t index = 0; // Dose button 0-3 for Target and Dose.
    uint32_t value = 0;
};
} // namespace network
