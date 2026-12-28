#pragma once

#include "domain/UpdateReadiness.h"
#include "ota/UpdateSession.h"

#include <optional>
#include <string>
#include <string_view>

namespace releaseService
{
inline constexpr size_t ticketSize = 32;

// Call from setup(), before the tasks start. Takes over an install requested before the restart.
void begin();

// Machine loop only, after the state handlers. Changes to or from Blocked invalidate preparation, Sampling doesn't.
void setMachineReady(UpdateReadiness machine, bool bootConfirmed);
// Machine loop only, after applying outputs. A selected direct update can record
// its outcome before reboot even though it still holds the machine in update mode.
// Restarts an idle machine for an accepted install request, and after a failed install to get Bluetooth back.
void persist(bool idle, bool waterOff);
bool directRestartAllowed();
// The ota::Result of a failed install, once. None means interrupted or rolled back. Save it before persist().
std::optional<int> takeInstallFailure();

// Bluetooth task only. False while a check or an install needs the memory. Once true, no check starts.
bool mayStartBluetooth(uint64_t seconds);
// Without Wi-Fi settings there is nothing to wait for.
void skipCheck();
bool checking();   // The one check after the start isn't finished yet.
bool installing(); // This start installs an update, with Bluetooth off.

// MQTT authorizes the caller first. A broker reset revokes tickets.
void resetMqtt();
void mqttInstall(std::string_view ticket);

// Network task only. Poll before publishing online availability, including with no MQTT broker.
void poll(bool wifi, bool clockSet, ota::AttachTrust trust);

struct Publication
{
    std::string state;
    std::string attributes;
    std::string ticket;
};
Publication mqttStatus();
} // namespace releaseService
