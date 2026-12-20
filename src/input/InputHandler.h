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

    // Boot and OTA require a debounced all-keys-up interval before accepting input.
    bool waitForRelease = true;
    Debounce releaseDebounce{};
    bool continuousReleased[2]{};
    int previousCalibrationGroup = 0;
    uint32_t previousDoseIntent = 0;
    uint32_t previousDoseRevision = 0;
    bool groupReleased[2]{};
    bool blockedContact[2]{};
    bool teaReleased = false;
    bool pendingTeaStop = false;
    bool waitForGroupRelease[2]{};

public:
    explicit InputHandler(ButtonEvent &buttonEvent);

    // Configures the panel pins. Call once from setup().
    void setup();

    // Reads the panel and debounces every key. readInputs() does this itself.
    uint32_t sampleKeys();

    // BLE can arm after the last scan and the scale can disarm before this one.
    struct CalibrationArm { int beforePoll, afterPoll; };
    // Both scale intent and stored pulse targets determine what a dose key means.
    void readInputs(const State &state, CalibrationArm arm, uint32_t doseIntent, uint32_t doseRevision);
};
