#include "input/GroupHeadButtonHandler.h"

#include "Log.h"
#include "config/SelectedMachine.h"

GroupHeadButtonHandler::GroupHeadButtonHandler(const GroupButtonMatrixState &groupState, GroupHeadButtonEvent &event,
                                               int groupNumber)
    : event(event),
      leftSingleDoseButtonHandler(groupState.leftSingleDose),
      leftDoubleDoseButtonHandler(groupState.leftDoubleDose),
      continuousButtonHandler(groupState.continuous),
      rightSingleDoseButtonHandler(groupState.rightSingleDose),
      rightDoubleDoseButtonHandler(groupState.rightDoubleDose),
      groupNumber(groupNumber) {}

// Both keys are down. A late Stop chord must swallow both keys without starting a dose.
bool GroupHeadButtonHandler::finishChord(uint32_t now, bool dosePressed, bool secondPressed)
{
    using Event = GroupHeadButtonEvent;
    if constexpr (machineConfig.backflushChord == BackflushChord::FirstDoseAndStop)
    {
        const bool matched = (dosePressed && secondPressed) ||
                             (pending != Event::NONE && uint32_t(now - pendingAt) <= chordWindowMs);
        pending = Event::NONE;
        if (!matched)
        {
            event = Event::NONE;
            return true;
        }
    }
    else if (!dosePressed && !secondPressed)
        return false;

    event = Event::AUTO_BACKFLUSH;
    appLog("HW", "Group %d: auto backflush combo detected", groupNumber);
    return true;
}

bool GroupHeadButtonHandler::handleChord(uint32_t now, ButtonState &dose, ButtonState &second, bool eligible)
{
    using Event = GroupHeadButtonEvent;
    if (!eligible)
    {
        pending = Event::NONE;
        return false;
    }

    const bool dosePressed = dose.event == ButtonEventType::BUTTON_PRESSED;
    const bool secondPressed = second.event == ButtonEventType::BUTTON_PRESSED;
    if (dose.currentState && second.currentState)
        return finishChord(now, dosePressed, secondPressed);

    if constexpr (machineConfig.backflushChord == BackflushChord::FirstDoseAndStop)
    {
        event = Event::NONE;
        if (pending != Event::NONE)
        {
            // Replay a solitary press on release or timeout, preserving normal Stop priority.
            auto &first = pending == Event::CONTINUOUS ? second : dose;
            if (first.currentState && uint32_t(now - pendingAt) < chordWindowMs)
                return true;
            first.event = ButtonEventType::BUTTON_PRESSED;
            pending = Event::NONE;
            return false;
        }
        if (dosePressed || secondPressed)
        {
            pending = secondPressed ? Event::CONTINUOUS : Event::LEFT_SINGLE_ESPRESSO;
            pendingAt = now;
            return true;
        }
    }
    return false;
}

void GroupHeadButtonHandler::requireContinuousRelease()
{
    waitForContinuousRelease = true;
    // The chord decoder can replay Continuous even after the contact is up.
    if constexpr (machineConfig.backflushChord == BackflushChord::FirstDoseAndStop)
    {
        if (pending == GroupHeadButtonEvent::CONTINUOUS)
            pending = GroupHeadButtonEvent::NONE;
    }
}

void GroupHeadButtonHandler::handle(uint32_t now, [[maybe_unused]] bool idle, bool continuousReleased)
{
    ButtonState leftSingleDoseState = leftSingleDoseButtonHandler.getEvent(now);
    ButtonState leftDoubleDoseState = leftDoubleDoseButtonHandler.getEvent(now);
    ButtonState continuousState = continuousButtonHandler.getEvent(now);
    ButtonState rightSingleDoseState = rightSingleDoseButtonHandler.getEvent(now);
    ButtonState rightDoubleDoseState = rightDoubleDoseButtonHandler.getEvent(now);

    if (waitForContinuousRelease)
    {
        waitForContinuousRelease = !continuousReleased;
        if (waitForContinuousRelease)
        {
            pending = event = GroupHeadButtonEvent::NONE;
            return;
        }
    }

    if constexpr (machineConfig.backflushChord == BackflushChord::FirstDoseAndStop)
    {
        const bool eligible = idle && !leftDoubleDoseState.currentState && !rightSingleDoseState.currentState &&
                              !rightDoubleDoseState.currentState;
        if (handleChord(now, leftSingleDoseState, continuousState, eligible))
            return;
    }
    else if (handleChord(now, leftSingleDoseState, rightDoubleDoseState, !continuousState.currentState))
        return;

    if (continuousState.event == ButtonEventType::BUTTON_PRESSED)
    {
        event = GroupHeadButtonEvent::CONTINUOUS;
        appLog("HW", "Group %d: continuous", groupNumber);
    }
    else if (continuousState.event == ButtonEventType::BUTTON_HELD)
    {
        event = GroupHeadButtonEvent::CONTINUOUS_HELD;
        appLog("HW", "Group %d: continuous held", groupNumber);
    }
    else if (continuousState.currentState)
    {
        // Do not start another operation until Stop has been released.
        event = GroupHeadButtonEvent::NONE;
    }
    else if (leftSingleDoseState.event == ButtonEventType::BUTTON_PRESSED)
    {
        event = GroupHeadButtonEvent::LEFT_SINGLE_ESPRESSO;
        appLog("HW", "Group %d: left single", groupNumber);
    }
    else if (leftDoubleDoseState.event == ButtonEventType::BUTTON_PRESSED)
    {
        event = GroupHeadButtonEvent::LEFT_DOUBLE_ESPRESSO;
        appLog("HW", "Group %d: left double", groupNumber);
    }
    else if (rightSingleDoseState.event == ButtonEventType::BUTTON_PRESSED)
    {
        event = GroupHeadButtonEvent::RIGHT_SINGLE_ESPRESSO;
        appLog("HW", "Group %d: right single", groupNumber);
    }
    else if (rightDoubleDoseState.event == ButtonEventType::BUTTON_PRESSED)
    {
        event = GroupHeadButtonEvent::RIGHT_DOUBLE_ESPRESSO;
        appLog("HW", "Group %d: right double", groupNumber);
    }
    else
    {
        event = GroupHeadButtonEvent::NONE;
    }
}
