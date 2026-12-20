#include "input/InputHandler.h"

#include <Arduino.h>

namespace
{
// Longer than the contact bounce of a worn keypad and than a switching spike on the keypad cable,
// shorter than any deliberate press.
constexpr uint32_t DEBOUNCE_TIME_MS = 20;
} // namespace

InputHandler::InputHandler(ButtonEvent &buttonEvent)
    : buttonMatrix(rawKeys),
      groupOneHandler(buttonMatrixState.groupOne, buttonEvent.groupOne, 1),
      groupTwoHandler(buttonMatrixState.groupTwo, buttonEvent.groupTwo, 2),
      teaButtonHandler(buttonMatrixState.tea),
      buttonEvent(buttonEvent) {}

void InputHandler::setup()
{
    buttonMatrix.initializePins();
}

void InputHandler::readInputs(const State &state, int armedCalibrationGroup)
{
    sampleKeys();

    // Require a full debounce interval with every raw key up. A bouncing contact, or an
    // update still in progress, interrupts that interval even if debounced keys are all up.
    const auto &keys = rawKeys;
    const auto anyGroupKey = [](const GroupButtonMatrixState &g) {
        return g.leftSingleDose | g.leftDoubleDose | g.continuous | g.rightSingleDose | g.rightDoubleDose;
    };
    const bool anyKey = keys.tea | anyGroupKey(keys.groupOne) | anyGroupKey(keys.groupTwo);
    if (state.updatingFirmware)
        waitForRelease = true;
    if (waitForRelease)
    {
        const bool allReleased = !state.updatingFirmware && !anyKey;
        const uint32_t now = millis();
        if (allReleased != releaseDebounce.level)
            releaseDebounce = {allReleased, now};
        else if (allReleased && uint32_t(now - releaseDebounce.since) >= DEBOUNCE_TIME_MS)
            waitForRelease = false;
    }
    const bool locked = waitForRelease;

    // Write Events. The handlers still run while locked so their edge and hold tracking stays current.
    buttonEvent.tea = teaButtonHandler.getEvent().event;
    const auto handleGroup = [&](int group, GroupHeadButtonHandler &handler, GroupHeadButtonEvent active) {
        const bool idle = active == GroupHeadButtonEvent::NONE;
        // A press meant for a calibration that just disarmed must not start an ordinary pour.
        // Leave an active group's Stop key alone.
        if (previousCalibrationGroup == group && armedCalibrationGroup != group && idle)
            handler.requireContinuousRelease();
        handler.handle(!locked && idle && state.programmingTarget == ProgrammingTarget::NONE, continuousReleased[group - 1]);
    };
    if constexpr (GROUP_ONE_ACTIVE)
        handleGroup(1, groupOneHandler, state.groupOneActiveButton);
    if constexpr (GROUP_TWO_ACTIVE)
        handleGroup(2, groupTwoHandler, state.groupTwoActiveButton);
    previousCalibrationGroup = armedCalibrationGroup;
    if (locked)
        buttonEvent = ButtonEvent{};
}

void InputHandler::sampleKeys()
{
    buttonMatrix.handle();
    const uint32_t now = millis();
    Debounce *key = debounce;
    // A key changes once two reads at least the debounce time apart agree, with no other level in between.
    const auto settle = [&](bool raw, bool &stable) {
        if (raw != key->level)
            *key = {raw, now};
        const bool confirmed = uint32_t(now - key->since) >= DEBOUNCE_TIME_MS;
        if (confirmed)
            stable = raw;
        ++key;
        return confirmed && !raw;
    };
    const auto settleGroup = [&](const GroupButtonMatrixState &raw, GroupButtonMatrixState &stable) {
        settle(raw.leftSingleDose, stable.leftSingleDose);
        settle(raw.leftDoubleDose, stable.leftDoubleDose);
        const bool released = settle(raw.continuous, stable.continuous);
        settle(raw.rightSingleDose, stable.rightSingleDose);
        settle(raw.rightDoubleDose, stable.rightDoubleDose);
        return released;
    };
    continuousReleased[0] = settleGroup(rawKeys.groupOne, buttonMatrixState.groupOne);
    continuousReleased[1] = settleGroup(rawKeys.groupTwo, buttonMatrixState.groupTwo);
    settle(rawKeys.tea, buttonMatrixState.tea);
}
