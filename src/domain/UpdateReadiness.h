#pragma once

#include <cstdint>

// Whether the machine's physical state allows a firmware update. Computed by StateHandler.
enum class UpdateReadiness : uint8_t
{
    Blocked,  // Something runs, or the last probe reading didn't confirm a full boiler.
    Sampling, // As Ready, but a new probe reading is pending. Wait for it before flashing or restarting.
    Ready,    // Nothing runs and the boiler is confirmed full.
};
