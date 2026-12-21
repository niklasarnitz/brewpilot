#include "input/Preset.h"

Preset presetFor(GroupHeadButtonEvent event)
{
    using Key = GroupHeadButtonEvent;
    switch (event)
    {
    case Key::LEFT_SINGLE_ESPRESSO: return Preset::LeftSingle;
    case Key::LEFT_DOUBLE_ESPRESSO: return Preset::LeftDouble;
    case Key::RIGHT_SINGLE_ESPRESSO: return Preset::RightSingle;
    case Key::RIGHT_DOUBLE_ESPRESSO: return Preset::RightDouble;
    default: return Preset::None;
    }
}
