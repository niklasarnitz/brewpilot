#pragma once

#include "input/ButtonEvents.h"
#include "input/ButtonHandler.h"
#include "input/ButtonMatrixState.h"

class GroupHeadButtonHandler
{
private:
    GroupHeadButtonEvent &event;

    ButtonHandler leftSingleDoseButtonHandler;
    ButtonHandler leftDoubleDoseButtonHandler;
    ButtonHandler continuousButtonHandler;
    ButtonHandler rightSingleDoseButtonHandler;
    ButtonHandler rightDoubleDoseButtonHandler;

    int groupNumber;

    // FirstDoseAndStop only: the first chord key, held back until the chord window has passed.
    static constexpr uint32_t chordWindowMs = 150;
    GroupHeadButtonEvent pending = GroupHeadButtonEvent::NONE;
    uint32_t pendingAt = 0;
    bool waitForContinuousRelease = false;

    bool finishChord(bool dosePressed, bool secondPressed);
    bool handleChord(ButtonState &dose, ButtonState &second, bool eligible);

public:
    GroupHeadButtonHandler(const GroupButtonMatrixState &groupState, GroupHeadButtonEvent &event, int groupNumber);

    void requireContinuousRelease();
    void handle(bool idle, bool continuousReleased = true);
};
