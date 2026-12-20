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

    bool finishChord(uint32_t now, bool dosePressed, bool secondPressed);
    bool handleChord(uint32_t now, ButtonState &dose, ButtonState &second, bool eligible);

public:
    GroupHeadButtonHandler(const GroupButtonMatrixState &groupState, GroupHeadButtonEvent &event, int groupNumber);

    void requireContinuousRelease();
    void handle(uint32_t now, bool idle, bool continuousReleased = true);
};
