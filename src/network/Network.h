#pragma once

#include <stdint.h>

class NimBLEService;
namespace network
{
void start(NimBLEService *service, const char *name);
void disconnected();
void processSettings(bool busy);
// While paused, WiFi and MQTT are off so that a firmware update has the radio to itself.
void pause(bool paused);
uint8_t takeCycles();
}
