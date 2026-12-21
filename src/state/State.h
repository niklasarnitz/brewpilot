#pragma once

#include "input/ButtonEvents.h"
#include "storage/DoseSettings.h"

struct DoseIntent
{
    uint32_t settingsRevision = 0;
    uint16_t armedWeightTenths = 0;
    DoseMode mode = DoseMode::Volumetric;
    bool dosingAllowed = true;

    bool operator!=(const DoseIntent &other) const;
};

enum class ProgrammingTarget
{
    NONE,
    GROUP_ONE,
    GROUP_TWO,
    TEA,
    SCALE,
    PENDING
};

class Programming
{
    ProgrammingTarget owner = ProgrammingTarget::NONE;

public:
    bool claim(ProgrammingTarget target);
    void release(ProgrammingTarget target);
    bool busy() const;
    ProgrammingTarget keypad() const;
};

class GroupState
{
    friend class GroupHeadStateHandler;
    enum class Phase { Idle, Selecting, Taring, Pouring, ClosingDose, Settling, AwaitingSave, Washing, Paused };
    Phase phase = Phase::Idle;
    GroupHeadButtonEvent active = GroupHeadButtonEvent::NONE;

public:
    GroupHeadButtonEvent button() const;
    bool acceptsStart() const;
    bool open() const;
    bool washing() const;
};

struct Outputs
{
    bool fill, one, two, tea;
    bool groupOpen() const;
    bool pump() const;
};

struct State
{
private:
    friend class BoilerStateHandler;
    friend class TeaStateHandler;
    bool isFillingBoiler = false;
    bool isExtractingTeaWater = false;

public:
    explicit State(const Programming &programming);
    const Programming &programming;
    GroupState groupOne{}, groupTwo{};
    // While a BLE firmware update runs, only the boiler keeps working.
    bool updatingFirmware = false;

    Outputs outputs() const;
    // A group valve of this machine is open.
    bool groupValveOpen() const;
    bool operationBusy() const;
    bool settingsBlockedByOperation() const;
};
