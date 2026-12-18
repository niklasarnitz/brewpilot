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

void InputHandler::readInputs(const State &state)
{
    sampleKeys();

    // After boot and during a firmware update, keys produce no events until every key has been released.
    // Which key is held makes no difference, so the keys are combined without short-circuiting.
    // The lock looks at the raw keys, so a bouncing release never unlocks early.
    const auto &keys = rawKeys;
    const auto anyGroupKey = [](const GroupButtonMatrixState &g) {
        return g.leftSingleDose | g.leftDoubleDose | g.continuous | g.rightSingleDose | g.rightDoubleDose;
    };
    const bool anyKey = keys.tea | anyGroupKey(keys.groupOne) | anyGroupKey(keys.groupTwo);
    if (state.updatingFirmware)
        waitForRelease = true;
    else if (!anyKey)
        waitForRelease = false;
    const bool locked = waitForRelease;

    // Write Events. The handlers still run while locked so their edge and hold tracking stays current.
    buttonEvent.tea = teaButtonHandler.getEvent().event;
    if constexpr (GROUP_ONE_ACTIVE)
        groupOneHandler.handle(!locked && state.groupOneActiveButton == GroupHeadButtonEvent::NONE && state.programmingTarget == ProgrammingTarget::NONE);
    if constexpr (GROUP_TWO_ACTIVE)
        groupTwoHandler.handle(!locked && state.groupTwoActiveButton == GroupHeadButtonEvent::NONE && state.programmingTarget == ProgrammingTarget::NONE);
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
        else if (uint32_t(now - key->since) >= DEBOUNCE_TIME_MS)
            stable = raw;
        ++key;
    };
    const auto settleGroup = [&](const GroupButtonMatrixState &raw, GroupButtonMatrixState &stable) {
        settle(raw.leftSingleDose, stable.leftSingleDose);
        settle(raw.leftDoubleDose, stable.leftDoubleDose);
        settle(raw.continuous, stable.continuous);
        settle(raw.rightSingleDose, stable.rightSingleDose);
        settle(raw.rightDoubleDose, stable.rightDoubleDose);
    };
    settleGroup(rawKeys.groupOne, buttonMatrixState.groupOne);
    settleGroup(rawKeys.groupTwo, buttonMatrixState.groupTwo);
    settle(rawKeys.tea, buttonMatrixState.tea);
}
