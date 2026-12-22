#pragma once

#include "Command.h"
#include <array>
#include <stdint.h>
#include <string_view>

class NimBLECharacteristic;
namespace homeAssistant { struct Details; }
namespace network
{
// Starts Wi-Fi, MQTT and the LAN server on their own task, with or without Bluetooth.
void start(const char *name, const char *factoryId);
// For the BLE service. Null entries mean start() failed; the service omits them.
std::array<NimBLECharacteristic *, 4> characteristics();
bool detailsRequested();
void publishDetails(const homeAssistant::Details &snapshot);
// False when the name could not be saved.
bool setDisplayName(std::string_view name);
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
