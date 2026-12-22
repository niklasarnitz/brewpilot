#include "StateMachineFixture.h"
#include "Scenarios.h"
#include "input/ButtonHandler.h"
#include "input/GroupHeadButtonHandler.h"

namespace
{
void buttonLifecycle()
{
    bool down = false;
    ButtonHandler button(down);
    auto sample = [&](ButtonEventType expected, bool state) {
        const ButtonState actual = button.getEvent(millis());
        require(actual.event == expected, "button event must match the independent sample expectation");
        require(actual.currentState == state, "button currentState must follow the input");
    };
    sample(ButtonEventType::BUTTON_NONE, false);
    for (uint32_t start : {0u, UINT32_MAX - 500u})
    {
        testMillis = start;
        down = true;
        sample(ButtonEventType::BUTTON_PRESSED, true);
        for (int i = 0; i < 199; ++i)
        {
            testMillis += 10;
            sample(ButtonEventType::BUTTON_NONE, true);
        }
        testMillis += 9;
        sample(ButtonEventType::BUTTON_NONE, true);
        ++testMillis;
        sample(ButtonEventType::BUTTON_HELD, true);
        testMillis += 3000;
        sample(ButtonEventType::BUTTON_NONE, true);
        down = false;
        sample(ButtonEventType::BUTTON_NONE, false);
        sample(ButtonEventType::BUTTON_NONE, false);
    }
}

struct ButtonFixture
{
    GroupButtonMatrixState keys{};
    Event event = Event::RIGHT_DOUBLE_ESPRESSO;
    GroupHeadButtonHandler handler;

    explicit ButtonFixture(int group) : handler(keys, event, group) {}

    void sample(Event expected, bool idle = false)
    {
        handler.handle(millis(), idle);
        require(event == expected, "group button event must match the independent expectation");
    }

    void quiet(int count)
    {
        while (count--)
        {
            testMillis += 50;
            sample(Event::NONE);
        }
    }
};

struct DoseCase
{
    bool GroupButtonMatrixState::*key;
    Event expected;
};

constexpr DoseCase doseCases[] = {
    {&GroupButtonMatrixState::leftSingleDose, Event::LEFT_SINGLE_ESPRESSO},
    {&GroupButtonMatrixState::leftDoubleDose, Event::LEFT_DOUBLE_ESPRESSO},
    {&GroupButtonMatrixState::rightSingleDose, Event::RIGHT_SINGLE_ESPRESSO},
    {&GroupButtonMatrixState::rightDoubleDose, Event::RIGHT_DOUBLE_ESPRESSO}};

void dosesAndPriorities(int group)
{
    for (const auto &dose : doseCases)
    {
        ButtonFixture buttons(group);
        buttons.sample(Event::NONE);
        buttons.keys.*dose.key = true;
        buttons.sample(dose.expected);
        buttons.quiet(137); // Holding a dose must not repeat it.
        buttons.keys.*dose.key = false;
        buttons.sample(Event::NONE);
        buttons.keys.*dose.key = true;
        buttons.sample(dose.expected);
    }

    // Every pair has an explicit priority, including the special backflush pair.
    constexpr Event winners[] = {Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_SINGLE_ESPRESSO,
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
                                 Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_DOUBLE_ESPRESSO,
#else
                                 Event::AUTO_BACKFLUSH, Event::LEFT_DOUBLE_ESPRESSO,
#endif
                                 Event::LEFT_DOUBLE_ESPRESSO, Event::RIGHT_SINGLE_ESPRESSO};
    int pair = 0;
    for (int first = 0; first < 4; ++first)
        for (int second = first + 1; second < 4; ++second)
        {
            ButtonFixture buttons(group);
            buttons.keys.*doseCases[first].key = true;
            buttons.keys.*doseCases[second].key = true;
            buttons.sample(winners[pair++], true);
            buttons.quiet(67);
        }

    ButtonFixture buttons(group);
    buttons.keys.rightDoubleDose = true;
    buttons.sample(Event::RIGHT_DOUBLE_ESPRESSO);
    buttons.keys.leftDoubleDose = buttons.keys.rightSingleDose = true;
    buttons.sample(Event::LEFT_DOUBLE_ESPRESSO); // Held high/low priority keys are not new presses.
    buttons.quiet(53);
    buttons.keys = {};
    buttons.sample(Event::NONE);
    buttons.keys.leftSingleDose = true;
    buttons.sample(Event::LEFT_SINGLE_ESPRESSO);
    buttons.quiet(3);
    buttons.keys.rightSingleDose = true;
    buttons.sample(Event::RIGHT_SINGLE_ESPRESSO); // A held higher-priority key cannot swallow a fresh lower-priority press.

    ButtonFixture chord(group);
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    chord.keys.leftSingleDose = chord.keys.continuous = true;
    chord.sample(Event::AUTO_BACKFLUSH, true);
#else
    chord.keys = {true, true, false, true, true};
    chord.sample(Event::AUTO_BACKFLUSH); // The chord outranks other fresh dose presses too.
#endif
}

void backflushCombinations(int group)
{
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    for (bool doseFirst : {true, false})
        for (unsigned gap : {10u, 150u, 151u})
        {
            ButtonFixture buttons(group);
            testMillis = UINT32_MAX - 5;
            buttons.keys.leftSingleDose = doseFirst;
            buttons.keys.continuous = !doseFirst;
            buttons.sample(Event::NONE, true);
            testMillis += gap;
            buttons.keys.leftSingleDose = buttons.keys.continuous = true;
            buttons.sample(gap <= 150 ? Event::AUTO_BACKFLUSH : Event::NONE, true);
            buttons.sample(Event::NONE, true);
        }
    for (bool release : {true, false})
    {
        ButtonFixture dose(group);
        testMillis = UINT32_MAX - 5;
        dose.keys.leftSingleDose = true;
        dose.sample(Event::NONE, true);
        testMillis += 149;
        dose.sample(Event::NONE, true);
        if (release)
            dose.keys.leftSingleDose = false;
        else
            ++testMillis;
        dose.sample(Event::LEFT_SINGLE_ESPRESSO, true);
        dose.sample(Event::NONE, true);
    }
    ButtonFixture interrupted(group);
    interrupted.keys.leftSingleDose = true;
    interrupted.sample(Event::NONE, true);
    interrupted.keys.rightSingleDose = true;
    interrupted.sample(Event::RIGHT_SINGLE_ESPRESSO, true);
    interrupted.keys = {};
    interrupted.sample(Event::NONE, true); // No delayed dose after another key canceled the chord.

    ButtonFixture buttons(group);
    buttons.keys.continuous = true;
    buttons.sample(Event::NONE, true);
    testMillis += 150;
    buttons.sample(Event::CONTINUOUS, true);
    buttons.keys.leftSingleDose = true;
    buttons.sample(Event::NONE, true);
    buttons.keys = {};
    buttons.sample(Event::NONE, true);
    buttons.keys.leftSingleDose = true;
    buttons.sample(Event::NONE, true);
    buttons.keys.leftSingleDose = false;
    buttons.keys.continuous = true;
    buttons.sample(Event::CONTINUOUS, true);
#else
    for (bool leftFirst : {true, false})
    {
        ButtonFixture buttons(group);
        bool &first = leftFirst ? buttons.keys.leftSingleDose : buttons.keys.rightDoubleDose;
        bool &second = leftFirst ? buttons.keys.rightDoubleDose : buttons.keys.leftSingleDose;
        first = true;
        buttons.sample(leftFirst ? Event::LEFT_SINGLE_ESPRESSO : Event::RIGHT_DOUBLE_ESPRESSO);
        buttons.quiet(leftFirst ? 5 : 73);
        second = true;
        buttons.sample(Event::AUTO_BACKFLUSH);
        buttons.quiet(121);
        second = false;
        buttons.sample(Event::NONE);
        second = true;
        buttons.sample(Event::AUTO_BACKFLUSH);
        first = false;
        buttons.sample(Event::NONE);
        first = true;
        buttons.sample(Event::AUTO_BACKFLUSH);
        buttons.keys = {};
        buttons.sample(Event::NONE);
        buttons.keys.leftSingleDose = buttons.keys.rightDoubleDose = true;
        buttons.sample(Event::AUTO_BACKFLUSH);
        buttons.quiet(83);
    }
#endif
}

void stopPriority(int group)
{
    StateMachineFixture machine;
    require(machine.volumes.dose.setTarget(Preset(Event::RIGHT_SINGLE_ESPRESSO), DoseMode::Volumetric, 19, false) == CommandResult::Ok,
            "post-Stop dose must have a nonzero configured target");
    ButtonFixture buttons(group);
    auto step = [&](Event expected) {
        const auto active = group == 1 ? machine.state.groupOne.button() : machine.state.groupTwo.button();
        buttons.sample(expected, active == Event::NONE);
        machine.tick(group == 1 ? buttons.event : Event::NONE,
                     group == 2 ? buttons.event : Event::NONE);
    };
    auto stopped = [&] {
        require(!machine.state.groupOne.open() && !machine.state.groupTwo.open() &&
                    !machine.state.outputs().tea,
                "dose/combo inputs must not start water while Stop is held");
    };

    // Start backflush first, then cancel it with STOP competing against every dose.
    step(Event::NONE);
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    buttons.keys.leftSingleDose = buttons.keys.continuous = true;
#else
    buttons.keys.leftSingleDose = buttons.keys.rightDoubleDose = true;
#endif
    step(Event::AUTO_BACKFLUSH);
    require(group == 1 ? machine.state.groupOne.open() : machine.state.groupTwo.open(),
            "backflush must start before the Stop cancellation test");
    buttons.keys = {};
    step(Event::NONE);
    buttons.keys = {true, true, true, true, true};
    step(Event::CONTINUOUS);
    stopped();
    for (int sample = 2; sample <= 181; ++sample)
    {
        // Fresh asymmetric dose presses and a fresh combo coincide with HELD.
        buttons.keys.leftSingleDose = buttons.keys.rightDoubleDose = sample == 41 || sample % 7 == 0;
        buttons.keys.leftDoubleDose = sample % 3 == 0;
        buttons.keys.rightSingleDose = sample % 11 == 0;
        step(sample == 41 ? Event::CONTINUOUS_HELD : Event::NONE);
        stopped();
    }
    buttons.keys = {};
    step(Event::NONE);
    buttons.keys.rightSingleDose = true;
    step(Event::RIGHT_SINGLE_ESPRESSO);
    require(group == 1 ? machine.state.groupOne.open() : machine.state.groupTwo.open(),
            "a fresh dose after Stop release must start water again");
    buttons.keys.continuous = true;
    step(Event::CONTINUOUS);
    stopped();
    buttons.keys = {};
    step(Event::NONE);
    buttons.keys.continuous = true;
    buttons.sample(Event::CONTINUOUS);
    buttons.quiet(39);
    testMillis += 50;
    buttons.sample(Event::CONTINUOUS_HELD);
    buttons.quiet(97);
}
} // namespace

void runButtonEventTests()
{
    buttonLifecycle();
    // The button decoder is the same for every group; Stop is checked against
    // the state machine, so only for groups this machine has.
    for (int group : {1, 2})
    {
        dosesAndPriorities(group);
        backflushCombinations(group);
    }
    for (int group : activeGroups)
        stopPriority(group);
}
