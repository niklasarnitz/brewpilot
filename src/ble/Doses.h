#pragma once

#include <stdint.h>
// Flow-meter calibration sessions.

namespace doses
{
enum class Calibration : uint8_t { Idle, Armed, Running, Settling, Saved, Failed };
// The bowl holds 200 g when the valve closes; 1 g counts as 1 ml.
constexpr int calibrationTenths = 2000;
} // namespace doses
