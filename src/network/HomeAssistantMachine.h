#pragma once

#include <cstdint>

class PreferenceHelper;
class StateHandler;
class MachineSettings;
namespace protocol { enum class CommandAccess : uint8_t; }
namespace scale { struct Activity; }

namespace homeAssistant
{
void processCommand(MachineSettings &settings, StateHandler &state, PreferenceHelper &store,
                    protocol::CommandAccess access);
void publishDetails(const MachineSettings &settings, StateHandler &state, const scale::Activity &activity);
}
