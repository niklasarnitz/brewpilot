#pragma once

#include "domain/CommandAccess.h"

class MachineSettings;
class PreferenceHelper;
class ShotHistory;
class StateHandler;
namespace telemetry { struct Snapshot; }

// Machine-task side of BLE and MQTT. Only copies cross the task boundary.
struct Radios
{
    MachineSettings &settings;
    StateHandler &machine;
    ShotHistory &history;
    PreferenceHelper &store;

    void start();
    void processCommands(CommandAccess atStart);
    void publish(const telemetry::Snapshot &snapshot);
};
