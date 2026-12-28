#pragma once

#include "domain/CommandAccess.h"

class PreferenceHelper;
class StateHandler;
class MachineSettings;
namespace scale { struct Activity; }

namespace homeAssistant
{
void processCommand(MachineSettings &settings, StateHandler &state, PreferenceHelper &store,
                    CommandAccess access);
void publishDetails(const MachineSettings &settings, StateHandler &state, const scale::Activity &activity);
}
