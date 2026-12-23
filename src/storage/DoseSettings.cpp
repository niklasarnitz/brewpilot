#include "DoseSettings.h"

#include <algorithm>
#include <tuple>

bool isPreset(Preset preset) { return unsigned(preset) < unsigned(Preset::None); }

bool validDoseWeight(uint32_t tenths)
{
    return tenths >= minDoseWeightTenths && tenths <= maxDoseWeightTenths;
}

bool WeighedDose::operator==(const WeighedDose &other) const
{
    return std::tie(amount, tenths, flow) == std::tie(other.amount, other.tenths, other.flow);
}

bool DoseSettings::validTargets(DoseMode mode, const DoseValues &targets)
{
    return mode <= DoseMode::Timed && (mode != DoseMode::BrewByWeight ||
        std::all_of(targets.begin(), targets.end(), [](uint32_t value) { return !value || validDoseWeight(value); }));
}

void DoseSettings::keepCorrections(const DoseSettings &before, bool repair)
{
    corrections = {};
    if (repair || before.mode != mode)
        return;
    for (unsigned i = 0; i < targets.size(); ++i)
        if (targets[i] == before.targets[i])
            for (unsigned group = 0; group < corrections.size(); ++group)
                corrections[group][i] = before.corrections[group][i];
}

bool DoseSettings::validName(std::string_view name)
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

bool DoseSettings::sameEditable(const DoseSettings &other) const
{
    return mode == other.mode && targets == other.targets && names == other.names && weighed == other.weighed;
}
