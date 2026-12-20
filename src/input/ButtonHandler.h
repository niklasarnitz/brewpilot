#pragma once

#include "input/ButtonEvents.h"

#include <stdint.h>

struct ButtonState
{
    ButtonEventType event = ButtonEventType::BUTTON_NONE;
    bool currentState = false;
};

class ButtonHandler
{
private:
    ButtonState buttonState = {};

    uint32_t pressedAt = 0;
    bool heldReported = false;

    const bool &matrixButtonState;

public:
    explicit ButtonHandler(const bool &matrixButtonState);

    ButtonState getEvent(uint32_t now);
};
