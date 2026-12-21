#pragma once

class PreferenceHelper;
class StateHandler;
class VolumetricsHelper;
namespace scale { struct Activity; }

namespace homeAssistant
{
void processCommand(VolumetricsHelper &settings, StateHandler &state, PreferenceHelper &store,
                    bool waterOperationBlocked, bool externalEditAllowed);
void publishMaintenance(const VolumetricsHelper &settings, StateHandler &state, const scale::Activity &activity);
}
