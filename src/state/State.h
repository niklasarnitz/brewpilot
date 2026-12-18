#pragma once

#include "input/ButtonEvents.h"

enum class ProgrammingTarget
{
    NONE,
    GROUP_ONE,
    GROUP_TWO,
    TEA
};

struct State
{
    bool isFillingBoiler = false;
    bool groupOneIsExtracting = false;
    bool groupTwoIsExtracting = false;
    bool isExtractingTeaWater = false;
    // While a BLE firmware update runs, only the boiler keeps working.
    bool updatingFirmware = false;
    // The boiler fill ran past its limit. Latched until the machine restarts; nothing fills the boiler and tea stays off meanwhile.
    bool boilerFillFault = false;

    GroupHeadButtonEvent groupOneActiveButton = GroupHeadButtonEvent::NONE;
    GroupHeadButtonEvent groupTwoActiveButton = GroupHeadButtonEvent::NONE;
    ProgrammingTarget programmingTarget = ProgrammingTarget::NONE;

    bool pumpRequested() const;
    // A group valve of this machine is open. Flash writes wait while one is.
    bool groupValveOpen() const;
    bool backflushSettingBusy() const;
};
