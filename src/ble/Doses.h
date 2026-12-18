#pragma once

#include <array>
#include <stdint.h>

// Dose targets and flow-meter calibration over BLE (docs/firmware.md).
namespace doses
{
// [1, id, 4 x u16 pulses] sets the shared doses; [2, id, command, group] arms or cancels calibration.
using Request = std::array<uint8_t, 10>;
using Status = std::array<uint8_t, 17>;
constexpr uint16_t maxPulses = 9999;
enum class Calibration : uint8_t { Idle, Armed, Running, Settling, Saved, Failed };
// The bowl holds 200 g when the valve closes; 1 g counts as 1 ml.
constexpr int calibrationTenths = 2000;
constexpr uint32_t armedTimeoutMs = 120000;
} // namespace doses
