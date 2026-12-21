#include "network/HomeAssistantUpdate.h"
#include "ble/Telemetry.h"

#include <algorithm>

namespace homeAssistant::firmware
{
namespace
{
constexpr std::string_view installKey = "firmware_install";
constexpr std::string_view checkKey = "firmware_check";
constexpr std::string_view installPayload = "install";
constexpr std::string_view checkPayload = "check";
constexpr uint64_t checkInterval = 24 * 60 * 60;
constexpr auto releasesUrl = "https://github.com/niklasarnitz/brewpilot/releases";

std::string &quote(std::string &json, std::string_view value)
{
    json += '"';
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char byte : value)
    {
        if (byte < 32)
        {
            json += "\\u00";
            json += hex[byte >> 4];
            json += hex[byte & 15];
        }
        else
        {
            if (byte == '"' || byte == '\\')
                json += '\\';
            json += char(byte);
        }
    }
    return json += '"';
}

// GitHub returns UTF-8. Stay within HA's 255-character bound without cutting a code point.
std::string_view summary(std::string_view notes)
{
    size_t size = std::min<size_t>(notes.size(), 255);
    while (size < notes.size() && (static_cast<unsigned char>(notes[size]) & 0xc0u) == 0x80u)
        --size;
    return notes.substr(0, size);
}
} // namespace

bool discovery(std::string_view id, std::string_view name,
               const std::function<bool(const char *, const char *)> &publish)
{
    const auto base = std::string("brewpilot/").append(id);
    std::string common = R"(,"availability_topic":)";
    quote(common, base + "/availability").append(R"(,"retain":false,"device":{"identifiers":[)");
    quote(common, id).append(R"(],"name":)");
    quote(common, name).append(R"(,"manufacturer":"BrewPilot","model":)");
    quote(common, telemetry::machine).append(R"(,"sw_version":)");
    quote(common, BREWPILOT_FIRMWARE_VERSION).append(R"(,"hw_version":)");
    quote(common, BREWPILOT_PCB_REV).append("}}");

    const auto topic = std::string("homeassistant/update/").append(id).append("/firmware/config");
    std::string json = R"({"name":"Firmware","device_class":"firmware","unique_id":)";
    quote(json, std::string(id).append("_firmware")).append(R"(,"state_topic":)");
    quote(json, base + stateSuffix).append(R"(,"json_attributes_topic":)");
    quote(json, base + attributesSuffix).append(R"(,"payload_install":)");
    quote(json, installPayload).append(R"(,"command_topic":)");
    quote(json, std::string(base).append("/").append(installKey).append("/set")) += common;
    if (!publish(topic.c_str(), json.c_str()))
        return false;

    const auto checkTopic = std::string("homeassistant/button/").append(id).append("/firmware_check/config");
    json = R"({"name":"Check for firmware update","entity_category":"config","unique_id":)";
    quote(json, std::string(id).append("_firmware_check")).append(R"(,"payload_press":)");
    quote(json, checkPayload).append(R"(,"command_topic":)");
    quote(json, std::string(base).append("/").append(checkKey).append("/set")) += common;
    return publish(checkTopic.c_str(), json.c_str());
}

Command command(std::string_view key, std::string_view payload, bool retained)
{
    if (retained)
        return Command::None;
    if (key == installKey && payload == installPayload)
        return Command::Install;
    if (key == checkKey && payload == checkPayload)
        return Command::Check;
    return Command::None;
}

Controller::Controller(std::string_view installedVersion) : installed(installedVersion) {}

bool Controller::beginCheck(uint64_t operatingSeconds, bool online, bool manual)
{
    if (!online)
    {
        checkedOnline = false;
        return false;
    }
    if (phase != Phase::Idle || (checkedOnline && !manual && operatingSeconds - lastCheck < checkInterval))
        return false;
    checkedOnline = true;
    lastCheck = operatingSeconds;
    phase = Phase::Checking;
    return true;
}

void Controller::finishCheck(const firmware_releases::Selector *scan)
{
    if (phase != Phase::Checking)
        return;
    if (scan)
        available = scan->latest();
    checkFailed = scan == nullptr;
    phase = Phase::Idle;
}

std::optional<firmware_releases::Update> Controller::requestInstall(bool online, bool settled)
{
    // An extra click must not overwrite the status of a transfer or a selected boot image.
    if (phase == Phase::Installing || phase == Phase::Restarting)
        return std::nullopt;
    if (phase == Phase::Checking || !settled)
        installResult = ota::Result::Busy;
    else if (!online)
        installResult = ota::Result::Disconnected;
    else if (!available)
        installResult = ota::Result::BadRequest;
    else
    {
        phase = Phase::Installing;
        percentage = 0;
        installResult = ota::Result::None;
        return available;
    }
    return std::nullopt;
}

void Controller::received(uint32_t bytes)
{
    if (phase == Phase::Installing)
        percentage = unsigned(uint64_t(std::min(bytes, available->imageSize)) * 100 / available->imageSize);
}

void Controller::finishInstall(ota::Result result)
{
    if (phase != Phase::Installing)
        return;
    installResult = result;
    phase = result == ota::Result::Installed ? Phase::Restarting : Phase::Idle;
}

std::string Controller::stateJson() const
{
    std::string json = R"({"installed_version":)";
    quote(json, installed).append(R"(,"latest_version":)");
    quote(json, available ? std::string_view(available->tag).substr(3) : std::string_view(installed));
    json += R"(,"release_summary":)";
    quote(json, available ? summary(available->notes) : std::string_view{}).append(R"(,"release_url":)");
    quote(json, available ? std::string(releasesUrl).append("/tag/").append(available->tag) : releasesUrl);
    json += R"(,"update_percentage":)";
    if (phase == Phase::Restarting)
        json += "100";
    else if (phase == Phase::Installing)
        json += std::to_string(percentage);
    else
        json += "null";
    return json.append("}");
}

std::string Controller::attributesJson(bool online, bool settled) const
{
    constexpr const char *phases[] = {"idle", "checking", "installing", "restarting"};
    std::string json = R"({"phase":)";
    quote(json, phases[unsigned(phase)]).append(R"(,"ready":)");
    json += online && settled && available && phase == Phase::Idle ? "true" : "false";
    json += R"(,"check_failed":)";
    json += checkFailed ? "true" : "false";
    json += R"(,"install_result":)";
    return json.append(std::to_string(unsigned(installResult))).append("}");
}
} // namespace homeAssistant::firmware
