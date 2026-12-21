#pragma once

#include "network/GitHubFirmware.h"

namespace releaseService
{
inline constexpr size_t ticketSize = 32;

// Machine loop only. Actual busy transitions invalidate preparation, probe settling doesn't.
void setMachineReady(bool safe, bool bootConfirmed, bool probeSettling = false);
// Machine loop only, after applying outputs. A selected direct update can record
// its outcome before reboot even though it still holds the machine in update mode.
void persist(bool idle, bool waterOff);
bool directRestartAllowed();

// MQTT and LAN authorize the caller before dispatching. A broker reset revokes MQTT tickets and pending MQTT checks.
void resetMqtt();
void mqttCommand(std::string_view key, std::string_view payload);
void lanCheck(); // Receipt only; consult lanStatus for scan progress.
bool lanInstall(std::string_view ticket);
std::string lanStatus();

// Network task only. Poll before publishing online availability, including with no MQTT broker.
void poll(bool wifi, uint64_t seconds, firmware_releases::AttachTrust trust);

struct Publication
{
    std::string state;
    std::string attributes;
    std::string ticket;
};
Publication mqttStatus();
} // namespace releaseService
