#pragma once

#include "StateMachineFixture.h"

// Stop immediately before the first wet output frame. The previous frame
// has the same scale owner but its valve and pump are still off.
inline uint32_t prepareScaleOpening(StateMachineFixture &m, int group, bool calibration)
{
    auto &control = m.volumes.scale;
    if (calibration)
        require(control.calibrate(1, group) == CommandResult::Ok, "arm calibration");
    else
    {
        require(m.volumes.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok, "enable weight dosing");
        require(m.volumes.dose.setTarget(Preset(0), DoseMode::BrewByWeight, 100, false) == CommandResult::Ok, "set the weight target");
    }
    reportScale(control, {scale::Link::Ready, 500, millis()});
    const auto key = calibration ? Event::CONTINUOUS : Event::LEFT_SINGLE_ESPRESSO;
    m.tick(group == 1 ? key : Event::NONE, group == 2 ? key : Event::NONE, false, 0);
    const auto token = control.forGroup(group).tareRequest();
    require(token && control.forGroup(group).calibrating() == calibration, "expected tare for the selected workflow");
    reportScale(control, {scale::Link::Ready, 0, millis(), token});
    m.tick(Event::NONE, Event::NONE, false, 0);
    testMillis += 100;
    reportScale(control, {scale::Link::Ready, 0, millis(), token});
    m.handler.handleState();
    require(m.state.groupValveOpen() && !testPins[5] && !testPins[group == 1 ? 4 : 2], "expected pending water");
    return token;
}

inline uint32_t prepareCalibration(StateMachineFixture &m, int group)
{
    return prepareScaleOpening(m, group, true);
}
