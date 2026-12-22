#pragma once

#include "ota/Manifest.h"

namespace ota
{
// What the machine knows about releases and its own install, and how clients see it.
// The caller serializes all access. Nothing here performs any I/O.
class UpdateController
{
public:
    explicit UpdateController(std::string_view installedVersion);

    // Tick with monotonic operating seconds, even while offline. Online means internet, not MQTT.
    // A true return starts one check; give it one completion.
    bool beginCheck(uint64_t operatingSeconds, bool online, bool manual = false);
    // A failed check keeps the previous offer. A successful one replaces it, even with nothing.
    void finishCheck(bool succeeded, std::optional<Release> newer);

    // Call only for an explicit command. Pass the current machine-loop readiness, not MQTT telemetry.
    // Hand the returned metadata immediately to the worker; never retain a rejected request.
    // The shared OTA session must recheck readiness before touching flash.
    std::optional<Release> requestInstall(bool online, bool settled);
    // Forward progress only for this request's OTA worker, never for BLE or other downloads.
    void received(uint32_t bytes);
    void finishInstall(Result result);

    bool ready(bool online, bool settled) const;
    std::string stateJson() const;
    std::string attributesJson(bool online, bool settled, bool reportBootSelection = true) const;

private:
    enum class Phase { Idle, Checking, Installing, Restarting };

    std::string installed;
    std::optional<Release> available;
    uint64_t lastCheck = 0;
    bool checkedOnline = false;
    bool checkFailed = false;
    Phase phase = Phase::Idle;
    Result installResult = Result::None;
    unsigned percentage = 0;
};
} // namespace ota
