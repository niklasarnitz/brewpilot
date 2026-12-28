#pragma once

#include <Arduino.h>
#include <array>
#include <iostream>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "input/Preset.h"
#include "output/StateActor.h"
#include "state/StateHandler.h"

using Event = GroupHeadButtonEvent;

// Group numbers this machine has; whole-machine scenarios loop over these.
inline constexpr auto activeGroups = [] {
    std::array<int, groupCount> groups{};
    size_t next = 0;
    groups[next++] = 1;
    if constexpr (GROUP_TWO_ACTIVE)
        groups[next++] = 2;
    return groups;
}();

inline void require(bool condition, const char *message,
                    const std::source_location &where = std::source_location::current())
{
    if (!condition)
        throw std::runtime_error(std::string(where.file_name()) + ":" + std::to_string(where.line()) + ": " + message);
}

inline uint32_t pulseTarget(const MachineSettings &volumes, Event key)
{
    const auto &settings = volumes.dose.settings();
    const auto preset = presetFor(key);
    return settings.mode == DoseMode::Volumetric && isPreset(preset) ? settings.targets[unsigned(preset)] : 0;
}

// Leaves the machine as a keypad STOP does: a learned dose waits for flash and reserves programming.
inline void queueKeypadDose(MachineSettings &settings, Preset preset, uint64_t value)
{
    require(settings.programming.claim(ProgrammingTarget::PENDING), "a waiting dose reserves programming");
    settings.dose.queueLearnedTarget(preset, value);
}

// The simulated radio in boot.cpp hands this to the primary channel, whether or not a scale is assigned.
inline std::optional<scale::Sample> testScaleReading;
inline void reportScale(ScaleControl &control, scale::Sample reading)
{
    testScaleReading = reading;
    control.poll(true);
    testScaleReading.reset();
}

// The link dropped and returned between two polls.
inline scale::Sample interruptedReading(int tenths, uint32_t tareId = 0)
{
    scale::Sample reading{scale::Link::Ready, tenths, millis(), tareId};
    reading.interrupted = true;
    return reading;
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
    MachineSettings volumes{preferences};
    State state{volumes.programming};
    ButtonEvent events{};
    ShotHistory history;
    StateHandler handler{state, events, volumes, history};
    StateActor actor;

    StateMachineFixture()
    {
        testStorage.clear();
        testBlobs.clear();
        diagnostics::journal.setBoot(0); // Blank storage has numbered no boot.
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
        handler.applyOutputs(actor);
        save();
    }

    void save()
    {
        handler.persist(preferences);
    }

    void enableWeight(const DoseValues &targets)
    {
        require(volumes.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok, "confirm weight dosing");
        require(volumes.dose.setTargets(DoseMode::BrewByWeight, targets) == CommandResult::Ok, "program the active weight targets");
    }

    void pulses(int group, unsigned count)
    {
        if (group < 1 || group > int(groupCount))
            throw std::logic_error("this machine has no flow meter for that group");
        while (count--)
            handler.flowMeter(group).pulse();
    }

    void selectProgramming(int group = 1)
    {
        tick(group == 1 ? Event::CONTINUOUS : Event::NONE,
             group == 2 ? Event::CONTINUOUS : Event::NONE);
        tick(group == 1 ? Event::CONTINUOUS_HELD : Event::NONE,
             group == 2 ? Event::CONTINUOUS_HELD : Event::NONE, false, 2000);
        require(state.programming.keypad() == (group == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO),
                "holding continuous must reserve that group's programming session");
    }
};
