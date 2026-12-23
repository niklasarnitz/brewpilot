#pragma once

#include "state/RollingCorrection.h"
#include <array>
#include <stdint.h>
#include <string_view>

// Keep the numeric values stored in DOSE_CFG.
enum class DoseMode : uint8_t { Volumetric = 0, BrewByWeight = 1, Timed = 2 };
enum class Preset : unsigned { LeftSingle, LeftDouble, RightSingle, RightDouble, None };

bool isPreset(Preset preset);

using DoseValues = std::array<uint32_t, 4>;
using DoseNames = std::array<std::array<char, 32>, 4>;
constexpr uint16_t minDoseWeightTenths = 10;
constexpr uint16_t maxDoseWeightTenths = 1000;
bool validDoseWeight(uint32_t tenths);

// What one weighed shot measured for a dose: this amount pours this weight, and near it every pulse
// or millisecond adds flow micrograms. It outlasts edits of the target, whose weight follows from it.
// All zero when the dose was not taught by weight.
struct WeighedDose
{
    uint32_t amount = 0; // Pulses, or milliseconds of a timed dose.
    uint32_t tenths = 0;
    uint32_t flow = 0;

    bool operator==(const WeighedDose &other) const;
};
constexpr int64_t microgramsPerTenth = 100000;

struct DoseSettings
{
    DoseMode mode = DoseMode::Volumetric;
    DoseValues targets{};
    // An empty name leaves display clients free to use the physical button label.
    DoseNames names{};
    std::array<std::array<RollingCorrection, 4>, 2> corrections{};
    std::array<WeighedDose, 4> weighed{};

    // Both command adapters accept printable UTF-8, or empty to restore the physical label.
    static bool validName(std::string_view name);

    static bool validTargets(DoseMode mode, const DoseValues &targets);
    // Takes over the learned corrections of every unchanged target. A new mode or a repair starts without any.
    void keepCorrections(const DoseSettings &before, bool repair);

    // Compares what a user can edit or teach. Learned corrections may still differ.
    bool sameEditable(const DoseSettings &other) const;
};
