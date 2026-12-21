#include "storage/DoseControl.h"

#include <algorithm>

bool isPreset(Preset preset) { return unsigned(preset) < unsigned(Preset::None); }

bool validDoseWeight(uint32_t tenths)
{
    return tenths >= minDoseWeightTenths && tenths <= maxDoseWeightTenths;
}

bool DoseControl::validTargets(DoseMode mode, const DoseValues &targets)
{
    return mode <= DoseMode::Timed && (mode != DoseMode::BrewByWeight ||
        std::all_of(targets.begin(), targets.end(), [](uint32_t value) { return !value || validDoseWeight(value); }));
}

void DoseControl::preserveCorrections(const DoseSettings &before, DoseSettings &next, bool repair)
{
    if (repair || before.mode != next.mode)
    {
        next.corrections = {};
        return;
    }
    next.corrections = before.corrections;
    for (unsigned i = 0; i < next.targets.size(); ++i)
        if (next.targets[i] != before.targets[i])
            next.corrections[0][i] = next.corrections[1][i] = {};
}
