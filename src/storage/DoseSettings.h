#pragma once

#include <array>
#include <stdint.h>

// Keep the numeric values stored in DOSE_CFG. Legacy BLE settings writes accept only 0 and 1.
enum class DoseMode : uint8_t { Volumetric = 0, BrewByWeight = 1, Timed = 2 };

using DoseValues = std::array<uint32_t, 4>;
bool validDoseWeight(uint32_t tenths);

struct DoseSettings
{
    DoseMode mode = DoseMode::Volumetric;
    DoseValues targets{};
    // An empty name leaves display clients free to use the physical button label.
    std::array<std::array<char, 32>, 4> names{};

    bool operator==(const DoseSettings &other) const;
};
