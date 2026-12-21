#pragma once

#include "Command.h"
#include <stdint.h>
#include <string_view>

class NimBLEService;
namespace homeAssistant { struct Maintenance; }
namespace network
{
void start(NimBLEService *service, const char *name, const char *factoryId);
bool maintenanceRequested();
void publishMaintenance(const homeAssistant::Maintenance &snapshot);
void setDisplayName(std::string_view name);
void disconnected();
void processSettings(bool busy);
bool settingsUnreadable();
// While paused, WiFi and MQTT are off so that a firmware update has the radio to itself.
void pause(bool paused);
// Machine loop only: publish transitions before takeCommand. Programming alone permits cycles.
void setCommandBusy(bool busy, bool programming);
// A setting changed from Home Assistant since the last call.
bool takeCommand(Command &command);
}
