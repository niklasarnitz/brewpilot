#pragma once

#include <array>
#include <stdint.h>

namespace network
{
// A setting changed from Home Assistant, applied by the machine loop.
struct Command
{
    enum class Kind : uint8_t {
        None, Cycles, Target, Dose, Cleaning, ResetAll, ResetGroup, ResetGroupCounter,
        ResetMachineCounter, ResetCleaning, ClearDiagnostics, DoseName, TimedDose, ProgramWeight, Calibrate, AssignScale,
        ConfirmMode, MachineName, TeaTime, ClearTarget, CancelArm
    };
    Kind kind = Kind::None;
    uint8_t index = 0;
    uint32_t value = 0;
    std::array<char, 32> text{};
};
} // namespace network
