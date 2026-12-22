#pragma once

class PreferenceHelper;
class StateHandler;
class MachineSettings;
namespace scale { struct Activity; }

namespace homeAssistant
{
void processCommand(MachineSettings &settings, StateHandler &state, PreferenceHelper &store,
                    bool waterOperationBlocked, bool externalEditAllowed);
void publishMaintenance(const MachineSettings &settings, StateHandler &state, const scale::Activity &activity);
}
