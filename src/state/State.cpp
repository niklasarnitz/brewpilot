#include "state/State.h"

#include "config/SelectedMachine.h"

bool State::pumpRequested() const
{
    return isFillingBoiler || groupValveOpen();
}

bool State::groupValveOpen() const
{
    bool open = false;
    if constexpr (GROUP_ONE_ACTIVE)
        open |= groupOneIsExtracting;
    if constexpr (GROUP_TWO_ACTIVE)
        open |= groupTwoIsExtracting;
    return open;
}

bool State::backflushSettingBusy() const
{
    return updatingFirmware || isFillingBoiler || isExtractingTeaWater || groupOneIsExtracting || groupTwoIsExtracting ||
           groupOneActiveButton != GroupHeadButtonEvent::NONE || groupTwoActiveButton != GroupHeadButtonEvent::NONE;
}
