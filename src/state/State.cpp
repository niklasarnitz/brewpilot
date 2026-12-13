#include "state/State.h"

#include "config/SelectedMachine.h"

bool State::pumpRequested() const
{
    bool requested = isFillingBoiler;
    if constexpr (GROUP_ONE_ACTIVE)
        requested |= groupOneIsExtracting;
    if constexpr (GROUP_TWO_ACTIVE)
        requested |= groupTwoIsExtracting;
    return requested;
}

bool State::backflushSettingBusy() const
{
    return updatingFirmware || isFillingBoiler || isExtractingTeaWater || groupOneIsExtracting || groupTwoIsExtracting ||
           groupOneActiveButton != GroupHeadButtonEvent::NONE || groupTwoActiveButton != GroupHeadButtonEvent::NONE;
}
