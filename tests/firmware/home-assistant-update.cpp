#include "Scenarios.h"
#include "network/HomeAssistantUpdate.h"

#include <stdexcept>
#include <utility>

namespace
{
using homeAssistant::firmware::Controller;

void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

firmware_releases::Selector scan(std::string_view notes = "Ready")
{
    firmware_releases::Selector releases("v1.9.0", "rancilio-s27", "0.3");
    releases.consider({"fw-v1.10.0", false, false, notes,
                       {{"BrewPilot-rancilio-s27-pcb-0.3-fw-v1.10.0.bin", 1200, true},
                        {"BrewPilot-rancilio-s27-pcb-0.3-fw-v1.10.0.bin.sig", 64, true}}});
    return releases;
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

    require(command("firmware_install", ticket, false, ticket) == Command::Install &&
                command("firmware_check", "check", false, ticket) == Command::Check,
            "the command parser accepts the exact discovered commands");
    for (const auto &[key, payload] : {Config{"firmware_install", ticket}, Config{"firmware_check", "check"}})
        require(command(key, payload, true, ticket) == Command::None, "retained commands must never run");
    require(command("firmware_install", "install", false, ticket) == Command::None &&
                command("firmware_install", "", false, {}) == Command::None &&
                command("firmware_check", "install", false, ticket) == Command::None &&
                command("other", "check", false, ticket) == Command::None,
            "wrong keys and payloads must not trigger either action");
}

void haFirmwareSchedule()
{
    Controller controller("v1.9.0");
    require(!controller.beginCheck(8, false, true), "offline manual checks do not start or get queued");
    require(controller.beginCheck(10, true) && !controller.beginCheck(11, true, true),
            "the first online poll starts one check");
    const auto releases = scan();
    controller.finishCheck(&releases);
    require(!controller.beginCheck(86409, true) && controller.beginCheck(86410, true),
            "the next automatic check becomes due exactly after 24 operating hours");
    controller.finishCheck(nullptr);
    require(contains(controller.attributesJson(true, true), R"("check_failed":true)") &&
                contains(controller.stateJson(), R"("latest_version":"v1.10.0")"),
            "a failed check is reported without discarding the last complete scan");
    require(!controller.beginCheck(86411, true) && controller.beginCheck(86412, true, true),
            "only a manual request starts another check immediately");
    firmware_releases::Selector noUpdates("v1.9.0", "rancilio-s27", "0.3");
    controller.finishCheck(&noUpdates);
    require(contains(controller.stateJson(), R"("latest_version":"v1.9.0")") &&
                contains(controller.attributesJson(true, true), R"("check_failed":false)"),
            "a successful empty check clears the old offer and failure");
    require(!controller.beginCheck(86413, false) && controller.beginCheck(86414, true),
            "reconnection starts a check even before the next interval");
}

void haFirmwareInstall()
{
    Controller controller("v1.9.0");
    const auto releases = scan("New \"flow\"\n\\");
    controller.finishCheck(&releases); // Stale completion without a check.
    require(!controller.requestInstall(true, true), "there is no request without an offered version");
    require(controller.beginCheck(7, true) && !controller.requestInstall(true, true),
            "install is rejected while the offer is being refreshed");
    controller.finishCheck(&releases);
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
                !controller.requestInstall(true, true),
            "selecting the next boot image does not yet change installed_version");
    Controller rebooted("v1.10.0");
    require(contains(rebooted.stateJson(), R"("installed_version":"v1.10.0","latest_version":"v1.10.0")") &&
                contains(rebooted.stateJson(), R"("update_percentage":null)"),
            "the initial retained state after boot replaces old progress with the running firmware version");

    const auto longNotes = scan(std::string(254, 'x') + "émore");
    Controller withNotes("v1.9.0");
    require(withNotes.beginCheck(0, true), "a fresh boot is eligible for a check");
    withNotes.finishCheck(&longNotes);
    require(contains(withNotes.stateJson(), std::string(254, 'x') + "\""),
            "truncating long release notes preserves valid UTF-8");
    const auto malformed = scan(std::string(260, char(0x80u)));
    require(withNotes.beginCheck(1, true, true), "explicit check replaces notes");
    withNotes.finishCheck(&malformed);
    require(contains(withNotes.stateJson(), R"("release_summary":"")"), "malformed continuation bytes cannot underflow the limit");
}
