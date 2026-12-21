#pragma once

#include "Command.h"
#include <array>
#include <stdint.h>
#include <string_view>

class NimBLECharacteristic;
namespace homeAssistant { struct Maintenance; }
namespace network
{
// Null entries mean network startup failed; the BLE service omits these endpoints.
std::array<NimBLECharacteristic *, 4> start(const char *name, const char *factoryId);
bool maintenanceRequested();
void publishMaintenance(const homeAssistant::Maintenance &snapshot);
void setDisplayName(std::string_view name);
void disconnected();
void processSettings(bool busy);
bool settingsUnreadable();
// While paused for BLE OTA, Wi-Fi and MQTT are off. Direct OTA does not pause them.
void pause(bool paused);
// Machine loop only: publish transitions before takeCommand. Programming alone permits cycles.
void setCommandBusy(bool busy, bool programming);
// A setting changed from Home Assistant since the last call.
bool takeCommand(Command &command);
}
