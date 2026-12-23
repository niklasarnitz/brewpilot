#pragma once

#include "StateMachineFixture.h"

// Stop immediately before the first wet output frame. The previous frame
// has the same scale owner but its valve and pump are still off.
inline uint32_t prepareScaleOpening(StateMachineFixture &m, int group, bool program)
{
    auto &control = m.volumes.scale;
    if (program)
        require(m.volumes.dose.teach(scale::Program::Open, 0, false) == CommandResult::Ok &&
                    m.volumes.dose.teach(scale::Program::Armed, 181, false) == CommandResult::Ok, "arm program by weight");
    else
    {
        require(m.volumes.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok, "enable weight dosing");
        require(m.volumes.dose.setTarget(Preset(0), DoseMode::BrewByWeight, 100, false) == CommandResult::Ok, "set the weight target");
    }
    reportScale(control, {scale::Link::Ready, 500, millis()});
    const auto key = Event::LEFT_SINGLE_ESPRESSO;
    m.tick(group == 1 ? key : Event::NONE, group == 2 ? key : Event::NONE, false, 0);
    const auto token = control.forGroup(group).tareRequest();
    require(token && control.forGroup(group).programming() == program, "expected tare for the selected workflow");
    reportScale(control, {scale::Link::Ready, 0, millis(), token});
    m.tick(Event::NONE, Event::NONE, false, 0);
    testMillis += 100;
    reportScale(control, {scale::Link::Ready, 0, millis(), token});
    m.handler.handleState();
    require(m.state.groupValveOpen() && !testPins[5] && !testPins[group == 1 ? 4 : 2], "expected pending water");
    return token;
}
