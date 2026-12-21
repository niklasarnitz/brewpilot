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
    static bool validName(std::string_view name)
    {
        if (name.size() > DoseNames::value_type{}.size())
            return false;
        for (size_t i = 0; i < name.size();)
        {
            const auto lead = uint8_t(name[i++]);
            if (lead < 0x20 || lead == 0x7f)
                return false;
            if (lead < 0x80)
                continue;
            if (lead < 0xc2 || lead > 0xf4)
                return false;
            const size_t extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
            if (i + extra > name.size())
                return false;
            const auto first = uint8_t(name[i]);
            if ((lead == 0xe0 && first < 0xa0) || (lead == 0xed && first >= 0xa0) ||
                (lead == 0xf0 && first < 0x90) || (lead == 0xf4 && first >= 0x90))
                return false;
            for (size_t end = i + extra; i < end; ++i)
                if ((uint8_t(name[i]) & 0xc0) != 0x80)
                    return false;
        }
        return true;
    }

    // Compare user-editable settings, independently of buffered learning.
    bool operator==(const DoseSettings &other) const;
};
