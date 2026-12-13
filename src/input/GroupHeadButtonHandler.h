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
    GroupHeadButtonEvent pending = GroupHeadButtonEvent::NONE;
    uint32_t pendingAt = 0;

public:
    GroupHeadButtonHandler(const GroupButtonMatrixState &groupState, GroupHeadButtonEvent &event, int groupNumber);

    void handle(bool idle);
};
