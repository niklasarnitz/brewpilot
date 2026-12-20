#pragma once

#include "StateMachineFixture.h"

// Stop immediately before the first wet output frame. The previous frame
// has the same scale owner but its valve and pump are still off.
inline uint32_t prepareCalibration(StateMachineFixture &m, int group)
{
    auto &control = m.volumes.scale;
    require(control.calibrate(1, group) == 0, "arm calibration");
    control.update({scale::Link::Ready, 500, millis()});
    m.tick(group == 1 ? Event::CONTINUOUS : Event::NONE, group == 2 ? Event::CONTINUOUS : Event::NONE, false, 0);
    const auto token = control.tareRequest();
    require(token && control.calibrating(), "expected calibration tare");
    control.update({scale::Link::Ready, 0, millis(), token});
    m.tick(Event::NONE, Event::NONE, false, 0);
    testMillis += 100;
    control.update({scale::Link::Ready, 0, millis(), token});
    m.handler.handleState();
    require(m.state.groupValveOpen() && !testPins[5] && !testPins[group == 1 ? 4 : 2], "expected pending water");
    return token;
}
