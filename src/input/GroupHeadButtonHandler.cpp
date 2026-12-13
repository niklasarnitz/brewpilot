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

void GroupHeadButtonHandler::handle([[maybe_unused]] bool idle)
{
    ButtonState leftSingleDoseState = leftSingleDoseButtonHandler.getEvent();
    ButtonState leftDoubleDoseState = leftDoubleDoseButtonHandler.getEvent();
    ButtonState continuousState = continuousButtonHandler.getEvent();
    ButtonState rightSingleDoseState = rightSingleDoseButtonHandler.getEvent();
    ButtonState rightDoubleDoseState = rightDoubleDoseButtonHandler.getEvent();

    using Event = GroupHeadButtonEvent;
    const auto pressed = ButtonEventType::BUTTON_PRESSED;
    bool backflush = false;
    if constexpr (machineConfig.backflushChord == BackflushChord::FirstDoseAndStop)
    {
        constexpr uint32_t chordWindowMs = 150;
        const bool dose = leftSingleDoseState.event == pressed;
        const bool stop = continuousState.event == pressed;
        const uint32_t now = millis();
        if (!idle || leftDoubleDoseState.currentState || rightSingleDoseState.currentState || rightDoubleDoseState.currentState)
            pending = Event::NONE;
        else if (leftSingleDoseState.currentState && continuousState.currentState)
        {
            backflush = (dose && stop) || (pending != Event::NONE && uint32_t(now - pendingAt) <= chordWindowMs);
            pending = Event::NONE;
            if (!backflush)
            {
                event = Event::NONE;
                return;
            }
        }
        else if (pending != Event::NONE)
        {
            // A solitary key starts on release or timeout, never before a possible chord.
            auto &first = pending == Event::CONTINUOUS ? continuousState : leftSingleDoseState;
            if (first.currentState && uint32_t(now - pendingAt) < chordWindowMs)
            {
                event = Event::NONE;
                return;
            }
            first.event = pressed;
            pending = Event::NONE;
        }
        else if (dose || stop)
        {
            pending = stop ? Event::CONTINUOUS : Event::LEFT_SINGLE_ESPRESSO;
            pendingAt = now;
            event = Event::NONE;
            return;
        }
    }
    else
    {
        backflush = !continuousState.currentState &&
                    ((leftSingleDoseState.event == pressed && rightDoubleDoseState.currentState) ||
                     (rightDoubleDoseState.event == pressed && leftSingleDoseState.currentState));
    }
    if (backflush)
    {
        event = GroupHeadButtonEvent::AUTO_BACKFLUSH;
        appLog("HW", "Group %d: auto backflush combo detected", groupNumber);
    }
    else if (continuousState.event == ButtonEventType::BUTTON_PRESSED)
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
