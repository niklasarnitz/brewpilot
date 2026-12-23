#pragma once

#include "ota/UpdateSession.h"

#include <string>
#include <string_view>

namespace releaseService
{
inline constexpr size_t ticketSize = 32;

// Machine loop only. Actual busy transitions invalidate preparation, probe settling doesn't.
void setMachineReady(bool safe, bool bootConfirmed, bool probeSettling = false);
// Machine loop only, after applying outputs. A selected direct update can record
// its outcome before reboot even though it still holds the machine in update mode.
void persist(bool idle, bool waterOff);
bool directRestartAllowed();

// MQTT authorizes the caller first. A broker reset revokes tickets and pending checks.
void resetMqtt();
void mqttCheck();
void mqttInstall(std::string_view ticket);

// Network task only. Poll before publishing online availability, including with no MQTT broker.
void poll(bool wifi, uint64_t seconds, ota::AttachTrust trust);

struct Publication
{
    std::string state;
    std::string attributes;
    std::string ticket;
};
Publication mqttStatus();
} // namespace releaseService
