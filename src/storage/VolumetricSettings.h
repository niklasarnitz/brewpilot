#pragma once

#include <array>
#include <stdint.h>

using DoseValues = std::array<uint32_t, 4>;

struct VolumetricSettings
{
    DoseValues pulses{};
    bool dosesReadable = true;

    uint32_t teaWaterMilliseconds = 0;
};
