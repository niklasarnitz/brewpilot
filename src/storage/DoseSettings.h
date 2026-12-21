#pragma once

#include "state/RollingCorrection.h"
#include <array>
#include <stdint.h>
#include <string_view>

// Keep the numeric values stored in DOSE_CFG. Legacy BLE settings writes accept only 0 and 1.
enum class DoseMode : uint8_t { Volumetric = 0, BrewByWeight = 1, Timed = 2 };

using DoseValues = std::array<uint32_t, 4>;
using DoseNames = std::array<std::array<char, 32>, 4>;
bool validDoseWeight(uint32_t tenths);

struct DoseSettings
{
    DoseMode mode = DoseMode::Volumetric;
    DoseValues targets{};
    // An empty name leaves display clients free to use the physical button label.
    DoseNames names{};
    std::array<std::array<RollingCorrection, 4>, 2> corrections{};

    // Both command adapters accept printable UTF-8, or empty to restore the physical label.
    static bool validName(std::string_view name);

    // Compare user-editable settings, independently of buffered learning.
    bool operator==(const DoseSettings &other) const;
};
