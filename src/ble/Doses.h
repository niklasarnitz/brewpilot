#pragma once

#include <array>
#include <stdint.h>

// Dose targets and flow-meter calibration over BLE (docs/firmware.md).
namespace doses
{
// Command 1 sets four u16 doses, 2 controls calibration, 3 sets four u32 doses.
using Request = std::array<uint8_t, 18>;
using Status = std::array<uint8_t, 25>;
constexpr unsigned requestSize(uint8_t command) { return command == 3 ? 18 : command == 2 ? 4 : 10; }
constexpr unsigned statusSize(const Status &status) { return status[0] == 2 ? 25 : 17; }

// Status v2 appends the high words, keeping both calibration fields in place.
inline uint32_t pulses(const Status &status, unsigned i)
{
    const unsigned offset = 5 + 2 * i;
    return status[offset] | (status[offset + 1] << 8) | (uint32_t(status[offset + 12]) << 16) |
           (uint32_t(status[offset + 13]) << 24);
}

enum class Calibration : uint8_t { Idle, Armed, Running, Settling, Saved, Failed };
// The bowl holds 200 g when the valve closes; 1 g counts as 1 ml.
constexpr int calibrationTenths = 2000;
} // namespace doses
