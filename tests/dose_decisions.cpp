#include "input/Preset.h"
#include "storage/DoseControl.h"
#include <cassert>

int main()
{
    using Key = GroupHeadButtonEvent;
    assert(presetFor(Key::LEFT_SINGLE_ESPRESSO) == Preset::LeftSingle);
    assert(presetFor(Key::LEFT_DOUBLE_ESPRESSO) == Preset::LeftDouble);
    assert(presetFor(Key::RIGHT_SINGLE_ESPRESSO) == Preset::RightSingle);
    assert(presetFor(Key::RIGHT_DOUBLE_ESPRESSO) == Preset::RightDouble);
    for (auto key : {Key::CONTINUOUS, Key::CONTINUOUS_HELD, Key::AUTO_BACKFLUSH, Key::NONE})
        assert(!isPreset(presetFor(key)));

    assert(DoseControl::validTargets(DoseMode::BrewByWeight, {0, 10, 1000, 375}));
    assert(!DoseControl::validTargets(DoseMode::BrewByWeight, {0, 9, 1000, 375}));
    assert(!DoseControl::validTargets(DoseMode::BrewByWeight, {0, 10, 1001, 375}));
    assert(DoseControl::validTargets(DoseMode::Timed, {0, UINT32_MAX, 1001, 375}));
    assert(!DoseControl::validTargets(DoseMode(3), {}));

    const DoseValues targets{0, 123, 234, 345};
    DoseSettings before{DoseMode::BrewByWeight, targets};
    before.corrections[0][1].record(132, 123);
    before.corrections[1][1].record(143, 123);
    before.corrections[0][2].record(248, 234);
    before.corrections[1][2].record(257, 234);
    auto next = before;
    next.targets[1] = 0;
    DoseControl::preserveCorrections(before, next, false);
    for (const auto &group : next.corrections)
        assert(group[1].empty());
    assert(next.corrections[0][2].offsetTenths(234) == 14);
    assert(next.corrections[1][2].offsetTenths(234) == 23);

    for (const bool repair : {false, true})
    {
        next = before;
        if (!repair) next.mode = DoseMode::Timed;
        DoseControl::preserveCorrections(before, next, repair);
        for (const auto &group : next.corrections)
            for (const auto &slot : group)
                assert(slot.empty());
    }
}
