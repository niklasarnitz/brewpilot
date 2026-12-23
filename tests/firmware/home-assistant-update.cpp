#include "Scenarios.h"
#include "network/HomeAssistantUpdate.h"
#include "ota/UpdateController.h"

#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
using ota::UpdateController;

void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

ota::Release release(std::string_view notes = "Ready")
{
    return {"fw-v1.10.0", std::string(notes), "https://github.com/firmware.bin", 1200, {}};
}

bool contains(std::string_view value, std::string_view part)
{
    return value.find(part) != std::string_view::npos;
}
} // namespace

void haFirmwareDiscovery()
{
    using namespace homeAssistant::firmware;
    using Config = std::pair<std::string, std::string>;
    constexpr auto ticket = "0123456789abcdef0123456789abcdef";
    constexpr auto availability = "brewpilot/AABBCCDDEEFF/availability";
    std::vector<Config> messages;
    const auto publish = [&](const char *topic, const char *json) {
        messages.emplace_back(topic, json);
        return true;
    };
    require(discovery("AABBCCDDEEFF", "Cafe \"A\"", availability, ticket, publish) && messages.size() == 2,
            "both update and check config must be published");
    const auto &[topic, update] = messages.front();
    require(topic == "homeassistant/update/AABBCCDDEEFF/firmware/config" &&
                contains(update, R"("unique_id":"AABBCCDDEEFF_firmware")") &&
                contains(update, R"("device_class":"firmware")") &&
                contains(update, R"("state_topic":"brewpilot/AABBCCDDEEFF/firmware/state")") &&
                contains(update, R"("json_attributes_topic":"brewpilot/AABBCCDDEEFF/firmware/status")") &&
                contains(update, R"("availability_topic":"brewpilot/AABBCCDDEEFF/availability")") &&
                contains(update, R"("command_topic":"brewpilot/AABBCCDDEEFF/firmware_install/set")") &&
                contains(update, R"("payload_install":"0123456789abcdef0123456789abcdef")") && contains(update, R"("retain":false)") &&
                contains(update, R"("identifiers":["AABBCCDDEEFF"],"name":"Cafe \"A\"")"),
            "native update discovery uses the device's stable identity and nonretained install command");
    require(messages.back().first == "homeassistant/button/AABBCCDDEEFF/firmware_check/config" &&
                contains(messages.back().second, R"("command_topic":"brewpilot/AABBCCDDEEFF/firmware_check/set")") &&
                contains(messages.back().second, R"("payload_press":"check")"),
            "the manual check button has a separate command");
    const auto failedPublish = [](const char *, const char *) { return false; };
    require(!discovery("AABBCCDDEEFF", "Renamed", availability, {}, failedPublish), "the transport can retry failed discovery");
    messages.clear();
    require(discovery("AABBCCDDEEFF", "Renamed", availability, {}, publish) &&
                !contains(messages.front().second, "payload_install"), "no ticket means no install capability");
}

void haFirmwareSchedule()
{
    UpdateController controller("v1.9.0");
    require(!controller.beginCheck(8, false, true), "offline manual checks do not start or get queued");
    require(controller.beginCheck(10, true) && !controller.beginCheck(11, true, true),
            "the first online poll starts one check");
    controller.finishCheck(true, release());
    require(!controller.beginCheck(86409, true) && controller.beginCheck(86410, true),
            "the next automatic check becomes due exactly after 24 operating hours");
    controller.finishCheck(false, std::nullopt);
    require(contains(controller.attributesJson(true, true), R"("check_failed":true)") &&
                contains(controller.stateJson(), R"("latest_version":"v1.10.0")"),
            "a failed check is reported without discarding the last offer");
    require(!controller.beginCheck(86411, true) && controller.beginCheck(86412, true, true),
            "only a manual request starts another check immediately");
    controller.finishCheck(true, std::nullopt);
    require(contains(controller.stateJson(), R"("latest_version":"v1.9.0")") &&
                contains(controller.attributesJson(true, true), R"("check_failed":false)"),
            "a successful empty check clears the old offer and failure");
    require(!controller.beginCheck(86413, false) && controller.beginCheck(86414, true),
            "reconnection starts a check even before the next interval");
}

void haFirmwareInstall()
{
    UpdateController controller("v1.9.0");
    const auto offered = release("New \"flow\"\n\\");
    controller.finishCheck(true, offered); // Stale completion without a check.
    require(!controller.requestInstall(true, true), "there is no request without an offered version");
    require(controller.beginCheck(7, true) && !controller.requestInstall(true, true),
            "install is rejected while the offer is being refreshed");
    controller.finishCheck(true, offered);
    require(!controller.requestInstall(true, false) && !controller.requestInstall(false, true),
            "busy and offline install requests are dropped");
    require(contains(controller.attributesJson(true, true), R"("phase":"idle","ready":true)") &&
                contains(controller.attributesJson(false, true), R"("ready":false)") &&
                contains(controller.attributesJson(true, false), R"("ready":false)"),
            "readiness follows current machine and internet conditions without replaying an install");
    require(controller.stateJson() == R"({"installed_version":"v1.9.0","latest_version":"v1.10.0","release_summary":"New \"flow\"\u000a\\","release_url":"https://github.com/niklasarnitz/brewpilot/releases/tag/fw-v1.10.0","update_percentage":null})",
            "the native update state carries escaped notes, versions and the release URL");

    const auto job = controller.requestInstall(true, true);
    require(job && job->imageSize == 1200 && job->tag == "fw-v1.10.0" &&
                !controller.requestInstall(true, true) && !controller.beginCheck(99999, true, true),
            "the explicit request hands off one exact OTA job and blocks other jobs");
    controller.received(803);
    require(contains(controller.stateJson(), R"("update_percentage":66)") &&
                contains(controller.attributesJson(true, true), R"("phase":"installing","ready":false)"),
            "OTA progress uses bytes for the selected image");
    controller.finishInstall(ota::Result::Timeout);
    require(!controller.requestInstall(true, false) && !controller.requestInstall(false, true),
            "a later rejected command cannot replace the transfer's failure");
    require(contains(controller.stateJson(), R"("update_percentage":null)") &&
                contains(controller.attributesJson(true, true), R"("install_result":4)"),
            "a timeout clears progress and reports a failure without replaying the job");
    controller.received(1200);
    controller.finishInstall(ota::Result::Installed);
    require(contains(controller.stateJson(), R"("update_percentage":null)"), "completed jobs cannot revive progress");

    require(controller.requestInstall(true, true).has_value(), "a fresh explicit request can retry");
    controller.finishInstall(ota::Result::Installed);
    require(contains(controller.stateJson(), R"("installed_version":"v1.9.0")") &&
                contains(controller.stateJson(), R"("update_percentage":100)") &&
                contains(controller.attributesJson(true, true), R"("phase":"restarting")") &&
                contains(controller.attributesJson(true, true), R"("install_result":0)") &&
                !controller.requestInstall(true, true),
            "selecting the next boot image does not yet change installed_version");
    UpdateController rebooted("v1.10.0");
    require(contains(rebooted.stateJson(), R"("installed_version":"v1.10.0","latest_version":"v1.10.0")") &&
                contains(rebooted.stateJson(), R"("update_percentage":null)"),
            "the initial retained state after boot replaces old progress with the running firmware version");

    UpdateController withNotes("v1.9.0");
    require(withNotes.beginCheck(0, true), "a fresh boot is eligible for a check");
    withNotes.finishCheck(true, release(std::string(254, 'x') + "émore"));
    require(contains(withNotes.stateJson(), std::string(254, 'x') + "\""),
            "truncating long release notes preserves valid UTF-8");
    require(withNotes.beginCheck(1, true, true), "explicit check replaces notes");
    withNotes.finishCheck(true, release(std::string(260, char(0x80u))));
    require(contains(withNotes.stateJson(), R"("release_summary":"")"), "malformed continuation bytes cannot underflow the limit");
}
