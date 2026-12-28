#pragma once

#include "Command.h"
#include "domain/CommandAccess.h"
#include "domain/CommandResult.h"
#include <array>
#include <stdint.h>
#include <string_view>

class NimBLECharacteristic;
namespace homeAssistant { struct Details; }
namespace network
{
// Starts Wi-Fi and MQTT on their own task, with or without Bluetooth.
void start(const char *name);
// For the BLE service. Null entries mean start() failed; the service omits them.
std::array<NimBLECharacteristic *, 3> characteristics();
bool detailsRequested();
void publishDetails(const homeAssistant::Details &snapshot);
// The machine's name, or the factory name if it has none. Both functions: machine loop only.
// Empty while the stored name can't be read.
std::string_view displayedName();
// Blank restores the factory name. An unchanged name is not written.
CommandResult setDisplayName(std::string_view name, bool busy);
void disconnected();
void processSettings(bool busy);
bool settingsUnreadable();
// While paused for BLE OTA, Wi-Fi and MQTT are off. Direct OTA does not pause them.
void pause(bool paused);
// Machine loop only: publish transitions before takeCommand. Programming alone permits disarming.
void setCommandAccess(CommandAccess access);
// A setting changed from Home Assistant since the last call.
bool takeCommand(Command &command);
}
