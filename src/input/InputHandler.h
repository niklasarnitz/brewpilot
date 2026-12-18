#pragma once

#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "input/ButtonHandler.h"
#include "input/ButtonMatrixState.h"
#include "input/GroupHeadButtonHandler.h"
#include "input/matrix/ButtonMatrix.h"
#include "state/State.h"

class InputHandler
{
private:
    // What the panel reads right now, and the same keys once each has read the same for the debounce time.
    ButtonMatrixState rawKeys{};
    ButtonMatrixState buttonMatrixState{};

    struct Debounce
    {
        bool level = false;
        uint32_t since = 0;
    };
    Debounce debounce[11]{};

    ButtonMatrix buttonMatrix;

    GroupHeadButtonHandler groupOneHandler;
    GroupHeadButtonHandler groupTwoHandler;

    ButtonHandler teaButtonHandler;

    ButtonEvent &buttonEvent;

    // Also set at boot, so a key held or stuck while the board starts never starts water.
    bool waitForRelease = true;

public:
    explicit InputHandler(ButtonEvent &buttonEvent);

    // Configures the panel pins. Call once from setup().
    void setup();

    // Reads the panel and debounces every key. readInputs() does this itself.
    void sampleKeys();

    void readInputs(const State &state);
};
