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
            "the update config and the removal of the old check button must be published");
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
    require(messages.back().first == "homeassistant/button/AABBCCDDEEFF/firmware_check/config" && messages.back().second.empty(),
            "the check button of older firmware is removed");
    const auto failedPublish = [](const char *, const char *) { return false; };
    require(!discovery("AABBCCDDEEFF", "Renamed", availability, {}, failedPublish), "the transport can retry failed discovery");
    messages.clear();
    require(discovery("AABBCCDDEEFF", "Renamed", availability, {}, publish) &&
                !contains(messages.front().second, "payload_install"), "no ticket means no install capability");
}

void haFirmwareSchedule()
{
    UpdateController controller("v1.9.0");
    require(!contains(controller.stateJson(), "latest_version"), "without a check the latest version is unknown, not up to date");
    require(controller.beginCheck() && !controller.beginCheck(), "one check runs at a time");
    controller.finishCheck(false, std::nullopt);
    require(contains(controller.attributesJson(true), R"("check_failed":true)") &&
                !contains(controller.stateJson(), "latest_version"),
            "a failed check does not claim to be up to date");
    require(controller.beginCheck(), "a finished check allows another one");
    controller.finishCheck(true, std::nullopt);
    require(contains(controller.stateJson(), R"("latest_version":"v1.9.0")") &&
                contains(controller.attributesJson(true), R"("check_failed":false)"),
            "a successful empty check reports up to date");
}

void haFirmwareInstall()
{
    UpdateController controller("v1.9.0");
    const auto offered = release("New \"flow\"\n\\");
    controller.finishCheck(true, offered); // Stale completion without a check.
    require(!controller.requestInstall(true), "there is no request without an offered version");
    require(controller.beginCheck() && !controller.requestInstall(true),
            "install is rejected while the offer is being refreshed");
    controller.finishCheck(true, offered);
    require(!controller.requestInstall(false), "busy install requests are dropped");
    require(contains(controller.attributesJson(true), R"("phase":"idle","ready":true)") &&
                contains(controller.attributesJson(false), R"("ready":false)"),
            "readiness follows current machine conditions without replaying an install");
    require(controller.stateJson() == R"({"installed_version":"v1.9.0","latest_version":"v1.10.0","release_summary":"New \"flow\"\u000a\\","release_url":"https://github.com/niklasarnitz/brewpilot/releases/tag/fw-v1.10.0","update_percentage":null})",
            "the native update state carries escaped notes, versions and the release URL");

    const auto job = controller.requestInstall(true);
    require(job && job->imageSize == 1200 && job->tag == "fw-v1.10.0" &&
                !controller.requestInstall(true) && !controller.beginCheck(),
            "the explicit request hands off one exact OTA job and blocks other jobs");
    controller.received(803);
    require(contains(controller.stateJson(), R"("update_percentage":66)") &&
                contains(controller.attributesJson(true), R"("phase":"installing","ready":false)"),
            "OTA progress uses bytes for the selected image");
    controller.finishInstall(ota::Result::Timeout);
    require(!controller.requestInstall(false),
            "a later rejected command cannot replace the transfer's failure");
    require(contains(controller.stateJson(), R"("update_percentage":null)") &&
                contains(controller.attributesJson(true), R"("install_result":4)"),
            "a timeout clears progress and reports a failure without replaying the job");
    controller.received(1200);
    controller.finishInstall(ota::Result::Installed);
    require(contains(controller.stateJson(), R"("update_percentage":null)"), "completed jobs cannot revive progress");

    require(controller.requestInstall(true).has_value(), "a fresh explicit request can retry");
    controller.finishInstall(ota::Result::Installed);
    require(contains(controller.stateJson(), R"("installed_version":"v1.9.0")") &&
                contains(controller.stateJson(), R"("update_percentage":100)") &&
                contains(controller.attributesJson(true), R"("phase":"restarting")") &&
                contains(controller.attributesJson(true), R"("install_result":0)") &&
                !controller.requestInstall(true),
            "selecting the next boot image does not yet change installed_version");
    UpdateController rebooted("v1.10.0");
    require(contains(rebooted.stateJson(), R"("installed_version":"v1.10.0","release_summary")") &&
                contains(rebooted.stateJson(), R"("update_percentage":null)"),
            "the initial retained state after boot replaces old progress with the running firmware version");

    UpdateController withNotes("v1.9.0");
    require(withNotes.beginCheck(), "a fresh boot is eligible for a check");
    withNotes.finishCheck(true, release(std::string(254, 'x') + "émore"));
    require(contains(withNotes.stateJson(), std::string(254, 'x') + "\""),
            "truncating long release notes preserves valid UTF-8");
    require(withNotes.beginCheck(), "explicit check replaces notes");
    withNotes.finishCheck(true, release(std::string(260, char(0x80u))));
    require(contains(withNotes.stateJson(), R"("release_summary":"")"), "malformed continuation bytes cannot underflow the limit");
}
