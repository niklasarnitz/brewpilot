#pragma once

#include <Arduino.h>
#include <array>
#include <iostream>
#include <stdexcept>
#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "output/StateActor.h"
#include "state/StateHandler.h"

using Event = GroupHeadButtonEvent;

// Group numbers this machine has; whole-machine scenarios loop over these.
inline constexpr auto activeGroups = [] {
    std::array<int, GROUP_ONE_ACTIVE + GROUP_TWO_ACTIVE> groups{};
    size_t next = 0;
    if constexpr (GROUP_ONE_ACTIVE)
        groups[next++] = 1;
    if constexpr (GROUP_TWO_ACTIVE)
        groups[next++] = 2;
    return groups;
}();

inline void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// Only the hardware boundary is simulated; handlers and persistence are real.
struct StateMachineFixture
{
    static ButtonEventType teaEvent(bool pressed, bool held)
    {
        if (held) return ButtonEventType::BUTTON_HELD;
        return pressed ? ButtonEventType::BUTTON_PRESSED : ButtonEventType::BUTTON_NONE;
    }

    PreferenceHelper preferences;
    VolumetricsHelper volumes{preferences};
    State state{};
    ButtonEvent events{};
    ShotHistory history;
    StateHandler handler{state, events, volumes, history};
    StateActor actor{state};

    StateMachineFixture()
    {
        testStorage.clear();
        testBlobs.clear();
        testFailOpen = testFailWrite = false;
        testMillis = 1;
        testProbe = 0;
        // Like setup(): outputs first, then the other pins.
        actor.setup();
        handler.setup();
    }

    void tick(Event one = Event::NONE, Event two = Event::NONE, bool tea = false, uint32_t elapsed = 50, bool teaHeld = false)
    {
        testMillis += elapsed;
        events = {one, teaEvent(tea, teaHeld), two};
        handler.handleState();
        handler.abortUnsafeDose();
        actor.loop();
        save(state.groupValveOpen());
    }

    // Like loop() after the outputs: learned settings and finished shots go to flash while no group valve is open.
    void save(bool groupValveOpen = false)
    {
        if (!groupValveOpen)
            volumes.saveLearnedSettings();
        if (volumes.scale.settled())
            history.commit(volumes.scale.lastShotWeight());
        if (!groupValveOpen)
            history.save(preferences);
    }

    void pulses(int group, unsigned count)
    {
        while (count--)
        {
            if constexpr (GROUP_ONE_ACTIVE)
                if (group == 1)
                {
                    handler.groupOneFlowMeterPulseInterrupt();
                    continue;
                }
            if constexpr (GROUP_TWO_ACTIVE)
                if (group == 2)
                {
                    handler.groupTwoFlowMeterPulseInterrupt();
                    continue;
                }
            throw std::logic_error("this machine has no flow meter for that group");
        }
    }

    void selectProgramming(int group = 1)
    {
        tick(group == 1 ? Event::CONTINUOUS : Event::NONE,
             group == 2 ? Event::CONTINUOUS : Event::NONE);
        tick(group == 1 ? Event::CONTINUOUS_HELD : Event::NONE,
             group == 2 ? Event::CONTINUOUS_HELD : Event::NONE, false, 2000);
        require(state.programmingTarget == (group == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO),
                "holding continuous must reserve that group's programming session");
    }
};
