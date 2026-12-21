#pragma once

#include "ble/Scale.h"
#include <array>
#include <stdint.h>

using DoseValues = std::array<uint32_t, 4>;

struct DoseSettings
{
    scale::Mode mode = scale::Mode::Off;
    DoseValues targets{};
    // An empty name leaves display clients free to use the physical button label.
    std::array<std::array<char, 32>, 4> names{};

    bool operator==(const DoseSettings &other) const;
};
