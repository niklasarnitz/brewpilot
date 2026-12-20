#include "input/ButtonHandler.h"
#include <Arduino.h>

constexpr uint32_t HOLD_TIME_MS = 2000;

ButtonHandler::ButtonHandler(const bool &matrixButtonState)
    : matrixButtonState(matrixButtonState)
{
    buttonState.currentState = false;
}

ButtonState ButtonHandler::getEvent(uint32_t now)
{
    buttonState.event = ButtonEventType::BUTTON_NONE;
    if (matrixButtonState && !buttonState.currentState)
    {
        pressedAt = now;
        heldReported = false;
        buttonState.event = ButtonEventType::BUTTON_PRESSED;
    }
    else if (matrixButtonState && !heldReported && uint32_t(now - pressedAt) >= HOLD_TIME_MS)
    {
        heldReported = true;
        buttonState.event = ButtonEventType::BUTTON_HELD;
    }
    buttonState.currentState = matrixButtonState;
    return buttonState;
}
