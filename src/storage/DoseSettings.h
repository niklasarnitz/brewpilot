#pragma once

#include "ble/Scale.h"
#include "state/RollingCorrection.h"
#include <array>
#include <stdint.h>

using DoseValues = std::array<uint32_t, 4>;

struct DoseSettings
{
    scale::Mode mode = scale::Mode::Off;
    DoseValues targets{};
    // An empty name leaves display clients free to use the physical button label.
    std::array<std::array<char, 32>, 4> names{};
    std::array<std::array<RollingCorrection, 4>, 2> corrections{};

    // Compare user-editable settings, independently of buffered learning.
    bool operator==(const DoseSettings &other) const;
};
