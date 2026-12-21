#include "state/State.h"

#include "config/SelectedMachine.h"
#include <tuple>

bool DoseIntent::operator!=(const DoseIntent &other) const
{
    return std::tie(settingsRevision, armedWeightTenths, mode, dosingAllowed) !=
           std::tie(other.settingsRevision, other.armedWeightTenths, other.mode, other.dosingAllowed);
}

bool Programming::claim(ProgrammingTarget target)
{
    if (busy())
        return false;
    owner = target;
    return true;
}

void Programming::release(ProgrammingTarget target)
{
    if (owner == target)
        owner = ProgrammingTarget::NONE;
}

bool Programming::busy() const { return owner != ProgrammingTarget::NONE; }

ProgrammingTarget Programming::keypad() const
{
    // Only the first four values exist on the telemetry wire.
    return owner <= ProgrammingTarget::TEA ? owner : ProgrammingTarget::NONE;
}

GroupHeadButtonEvent GroupState::button() const { return active; }
bool GroupState::acceptsStart() const { return phase == Phase::Idle || phase == Phase::Selecting; }
bool GroupState::open() const { return phase == Phase::Pouring || phase == Phase::Washing; }
bool GroupState::washing() const { return phase == Phase::Washing || phase == Phase::Paused; }

bool Outputs::groupOpen() const
{
    if constexpr (GROUP_ONE_ACTIVE && GROUP_TWO_ACTIVE)
        return one || two;
    else if constexpr (GROUP_ONE_ACTIVE)
        return one;
    else
        return two;
}

bool Outputs::pump() const { return fill || groupOpen(); }

State::State(const Programming &programming) : programming(programming) {}

Outputs State::outputs() const
{
    if (updatingFirmware)
        return {isFillingBoiler, false, false, false};
    Outputs frame{isFillingBoiler, false, false, isExtractingTeaWater};
    if constexpr (GROUP_ONE_ACTIVE)
        frame.one = groupOne.open();
    if constexpr (GROUP_TWO_ACTIVE)
        frame.two = groupTwo.open();
    return frame;
}

bool State::groupValveOpen() const
{
    return outputs().groupOpen();
}

bool State::operationBusy() const
{
    bool busy = isFillingBoiler || isExtractingTeaWater;
    if constexpr (GROUP_ONE_ACTIVE)
        busy |= groupOne.button() != GroupHeadButtonEvent::NONE;
    if constexpr (GROUP_TWO_ACTIVE)
        busy |= groupTwo.button() != GroupHeadButtonEvent::NONE;
    return busy;
}

bool State::settingsBlockedByOperation() const { return updatingFirmware || operationBusy(); }
