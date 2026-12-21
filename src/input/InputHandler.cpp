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
      handlers{
#if GROUP_ONE_ACTIVE
          {buttonMatrixState.groupOne, buttonEvent.groupOne, 1},
#endif
#if GROUP_TWO_ACTIVE
          {buttonMatrixState.groupTwo, buttonEvent.groupTwo, 2},
#endif
      },
      teaButtonHandler(buttonMatrixState.tea),
      buttonEvent(buttonEvent) {}

void InputHandler::setup()
{
    buttonMatrix.initializePins();
}

void InputHandler::readInputs(const State &state, CalibrationArm arm, DoseIntent doseIntent, uint32_t doseRevision)
{
    // Boot and OTA already require a settled release; the first scan establishes the baseline.
    const bool doseChanged = !waitForRelease &&
                             (doseIntent != previousDoseIntent || doseRevision != previousDoseRevision);
    // A first contact on this scan belongs to the new intent if the panel was already clear.
    const bool wasReleased[] = {groupReleased[0], groupReleased[1]};
    const bool continuousWasReleased[] = {continuousReleased[0], continuousReleased[1]};
    const uint32_t now = sampleKeys();

    // Require a full debounce interval with every raw key up. A bouncing contact, or an
    // update still in progress, interrupts that interval even if debounced keys are all up.
    const auto &keys = rawKeys;
    const auto anyGroupKey = [](const GroupButtonMatrixState &g) {
        return g.leftSingleDose | g.leftDoubleDose | g.continuous | g.rightSingleDose | g.rightDoubleDose;
    };
    bool anyKey = keys.tea;
    if constexpr (GROUP_ONE_ACTIVE)
        anyKey |= anyGroupKey(keys.groupOne);
    if constexpr (GROUP_TWO_ACTIVE)
        anyKey |= anyGroupKey(keys.groupTwo);
    if (state.updatingFirmware)
        waitForRelease = true;
    if (waitForRelease)
    {
        const bool allReleased = !state.updatingFirmware && !anyKey;
        if (allReleased != releaseDebounce.level)
            releaseDebounce = {allReleased, now};
        else if (allReleased && uint32_t(now - releaseDebounce.since) >= DEBOUNCE_TIME_MS)
            waitForRelease = false;
    }
    const bool locked = waitForRelease;

    // Write Events. The handlers still run while locked so their edge and hold tracking stays current.
    buttonEvent.tea = teaButtonHandler.getEvent(now).event;
    // A Stop still debouncing when the timer expires must not start another cup.
    if (state.outputs().tea)
        pendingTeaStop = !teaReleased && !buttonMatrixState.tea;
    else if (pendingTeaStop)
    {
        buttonEvent.tea = ButtonEventType::BUTTON_NONE;
        pendingTeaStop = !teaReleased;
    }
    const auto handleGroup = [&](int group, GroupHeadButtonHandler &handler, const GroupState &head,
                                 GroupHeadButtonEvent &event) {
        using Event = GroupHeadButtonEvent;
        const bool idle = head.acceptsStart();
        const int index = group - 1;
        // BLE arms after the previous scan. Only a contact already in progress belongs to the old intent.
        const bool armed = previousCalibrationGroup != group && arm.afterPoll == group;
        const bool disarmed = (previousCalibrationGroup == group || arm.beforePoll == group) && arm.afterPoll != group;
        if (idle && (disarmed || (armed && !continuousWasReleased[index])))
            handler.requireContinuousRelease();

        // Discard the whole gesture, including an S27 press pending replay on the release scan.
        // Keep tracking edges so an active group's Stop still works during the lockout.
        const bool discard = (doseChanged && !wasReleased[index]) ||
                             (idle && blockedContact[index]) || waitForGroupRelease[index];
        blockedContact[index] = !idle && !groupReleased[index];
        waitForGroupRelease[index] = discard && !groupReleased[index];
        handler.handle(now, !locked && !discard && idle && state.programming.keypad() == ProgrammingTarget::NONE,
                       continuousReleased[index]);
        if (discard)
        {
            if (event == Event::CONTINUOUS_HELD && head.button() == Event::CONTINUOUS)
                event = Event::CONTINUOUS;
            else if (idle || event != Event::CONTINUOUS)
                event = Event::NONE;
        }
    };
    if constexpr (GROUP_ONE_ACTIVE)
        handleGroup(1, handlers[0], state.groupOne, buttonEvent.groupOne);
    if constexpr (GROUP_TWO_ACTIVE)
        handleGroup(2, handlers[groupCount - 1], state.groupTwo, buttonEvent.groupTwo);
    previousCalibrationGroup = arm.afterPoll;
    previousDoseIntent = doseIntent;
    previousDoseRevision = doseRevision;
    if (locked)
        buttonEvent = ButtonEvent{};
}

uint32_t InputHandler::sampleKeys()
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
    const auto settleGroup = [&](int index, const GroupButtonMatrixState &raw, GroupButtonMatrixState &stable) {
        bool released = settle(raw.leftSingleDose, stable.leftSingleDose);
        released &= settle(raw.leftDoubleDose, stable.leftDoubleDose);
        continuousReleased[index] = settle(raw.continuous, stable.continuous);
        released &= settle(raw.rightSingleDose, stable.rightSingleDose);
        released &= settle(raw.rightDoubleDose, stable.rightDoubleDose);
        groupReleased[index] = released && continuousReleased[index];
    };
    if constexpr (GROUP_ONE_ACTIVE)
        settleGroup(0, rawKeys.groupOne, buttonMatrixState.groupOne);
    if constexpr (GROUP_TWO_ACTIVE)
        settleGroup(1, rawKeys.groupTwo, buttonMatrixState.groupTwo);
    teaReleased = settle(rawKeys.tea, buttonMatrixState.tea);
    return now;
}
