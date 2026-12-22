#pragma once

class MachineSettings;
class PreferenceHelper;
class ShotHistory;
class StateHandler;
struct State;
namespace telemetry { struct Snapshot; }

// Machine-task side of BLE, MQTT and LAN. Only copies cross the task boundary.
struct Radios
{
    MachineSettings &settings;
    StateHandler &machine;
    ShotHistory &history;
    PreferenceHelper &store;

    void start();
    void processCommands(const State &state, bool waterOperationBlocked, bool wasProgramming);
    void publish(const telemetry::Snapshot &snapshot);
};
