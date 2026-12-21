#pragma once

#include "ble/FirmwareUpdateSession.h"
#include "network/FirmwareReleases.h"

#include <functional>

namespace homeAssistant::firmware
{
// Append to brewpilot/<hardware ID>. Publish both retained on change and after reconnect.
inline constexpr auto stateSuffix = "/firmware/state";
inline constexpr auto attributesSuffix = "/firmware/status";
inline constexpr std::string_view installKey = "firmware_install";
inline constexpr std::string_view checkKey = "firmware_check";
inline constexpr std::string_view checkPayload = "check";

// Publishes retained config for the native update entity and the manual check button.
bool discovery(std::string_view id, std::string_view name, std::string_view availability, std::string_view ticket,
               const std::function<bool(const char *, const char *)> &publish);

enum class Command { None, Check, Install };
// Pass only complete messages from the current connection under the device's <key>/set topics.
Command command(std::string_view key, std::string_view payload, bool retained, std::string_view ticket);

// The caller serializes all access. Neither release checks nor installs perform any I/O here.
class Controller
{
public:
    explicit Controller(std::string_view installedVersion);

    // Tick with monotonic operating seconds, even while offline. Online means internet, not MQTT.
    // A true return starts one check; give it one completion.
    bool beginCheck(uint64_t operatingSeconds, bool online, bool manual = false);
    // Pass a complete scan for this machine and installed version, or nullptr if the scan failed.
    void finishCheck(const firmware_releases::Selector *scan);
    void pauseCheck();

    // Call only for an explicit command. Pass the current machine-loop readiness, not MQTT telemetry.
    // Hand the returned metadata immediately to the worker; never retain a rejected request.
    // The shared OTA session must recheck readiness before touching flash.
    std::optional<firmware_releases::Update> requestInstall(bool online, bool settled);
    // Forward progress only for this request's OTA worker, never for BLE or other downloads.
    void received(uint32_t bytes);
    void finishInstall(ota::Result result);

    bool ready(bool online, bool settled) const;
    std::string stateJson() const;
    std::string attributesJson(bool online, bool settled, bool reportBootSelection = true) const;

private:
    enum class Phase { Idle, Checking, Installing, Restarting, Paused };

    std::string installed;
    std::optional<firmware_releases::Update> available;
    uint64_t lastCheck = 0;
    bool checkedOnline = false;
    bool checkFailed = false;
    Phase phase = Phase::Idle;
    ota::Result installResult = ota::Result::None;
    unsigned percentage = 0;
};
} // namespace homeAssistant::firmware
