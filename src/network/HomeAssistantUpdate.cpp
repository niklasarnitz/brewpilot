#include "network/HomeAssistantUpdate.h"
#include "config/BuildIdentity.h"

#include <algorithm>

namespace homeAssistant::firmware
{
namespace
{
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

// Stay within the wire byte limit without cutting a UTF-8 code point.
std::string_view boundedText(std::string_view text, size_t limit)
{
    size_t size = std::min(text.size(), limit);
    while (size > 0 && size < text.size() && (static_cast<unsigned char>(text[size]) & 0xc0u) == 0x80u)
        --size;
    return text.substr(0, size);
}
} // namespace

bool discovery(std::string_view id, std::string_view name, std::string_view availability, std::string_view ticket,
               const std::function<bool(const char *, const char *)> &publish)
{
    const auto base = std::string("brewpilot/").append(id);
    std::string common = R"(,"availability_topic":)";
    quote(common, availability).append(R"(,"retain":false,"device":{"identifiers":[)");
    quote(common, id).append(R"(],"name":)");
    quote(common, name).append(R"(,"manufacturer":"BrewPilot","model":)");
    quote(common, build::machine).append(R"(,"sw_version":)");
    quote(common, build::version).append(R"(,"hw_version":)");
    quote(common, BREWPILOT_PCB_REV).append("}}");

    const auto topic = std::string("homeassistant/update/").append(id).append("/firmware/config");
    std::string json = R"({"name":"Firmware","device_class":"firmware","unique_id":)";
    quote(json, std::string(id).append("_firmware")).append(R"(,"state_topic":)");
    quote(json, base + stateSuffix).append(R"(,"json_attributes_topic":)");
    quote(json, base + attributesSuffix);
    if (!ticket.empty())
    {
        json += R"(,"payload_install":)";
        quote(json, ticket).append(R"(,"command_topic":)");
        quote(json, std::string(base).append("/").append(installKey).append("/set"));
    }
    json += common;
    if (!publish(topic.c_str(), json.c_str()))
        return false;

    const auto checkTopic = std::string("homeassistant/button/").append(id).append("/firmware_check/config");
    json = R"({"name":"Check for firmware update","entity_category":"config","unique_id":)";
    quote(json, std::string(id).append("_firmware_check")).append(R"(,"payload_press":)");
    quote(json, checkPayload).append(R"(,"command_topic":)");
    quote(json, std::string(base).append("/").append(checkKey).append("/set")) += common;
    return publish(checkTopic.c_str(), json.c_str());
}

Command command(std::string_view key, std::string_view payload, bool retained, std::string_view ticket)
{
    if (retained)
        return Command::None;
    if (key == installKey && !ticket.empty() && payload == ticket)
        return Command::Install;
    if (key == checkKey && payload == checkPayload)
        return Command::Check;
    return Command::None;
}

Controller::Controller(std::string_view installedVersion) : installed(boundedText(installedVersion, 96)) {}

bool Controller::beginCheck(uint64_t operatingSeconds, bool online, bool manual)
{
    if (!online)
    {
        checkedOnline = false;
        return false;
    }
    if (phase != Phase::Paused &&
        (phase != Phase::Idle || (checkedOnline && !manual && operatingSeconds - lastCheck < checkInterval)))
        return false;
    checkedOnline = true;
    lastCheck = operatingSeconds;
    phase = Phase::Checking;
    return true;
}

void Controller::finishCheck(const firmware_releases::Selector *scan)
{
    if (phase != Phase::Checking && phase != Phase::Paused)
        return;
    if (scan)
        available = scan->latest();
    checkFailed = scan == nullptr;
    phase = Phase::Idle;
}

void Controller::pauseCheck() { phase = Phase::Paused; }

std::optional<firmware_releases::Update> Controller::requestInstall(bool online, bool settled)
{
    // Reject without changing the previous request's result.
    if (!ready(online, settled))
        return std::nullopt;
    phase = Phase::Installing;
    percentage = 0;
    installResult = ota::Result::None;
    return available;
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
    const auto latest = available ? std::string_view(available->tag).substr(3) : std::string_view(installed);
    const auto notes = available ? boundedText(available->notes, 255) : std::string_view{};
    std::string json;
    // Allow for the fixed fields and URL prefix; escape-heavy notes can still grow the buffer.
    json.reserve(160 + installed.size() + latest.size() + notes.size() + (available ? available->tag.size() : 0));
    json = R"({"installed_version":)";
    quote(json, installed).append(R"(,"latest_version":)");
    quote(json, latest);
    json += R"(,"release_summary":)";
    quote(json, notes).append(R"(,"release_url":)");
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

std::string Controller::attributesJson(bool online, bool settled, bool reportBootSelection) const
{
    constexpr const char *phases[] = {"idle", "checking", "installing", "restarting", "idle"};
    std::string json;
    json.reserve(80);
    json = R"({"phase":)";
    quote(json, phases[unsigned(phase)]).append(R"(,"ready":)");
    json += ready(online, settled) ? "true" : "false";
    json += R"(,"check_failed":)";
    json += checkFailed ? "true" : "false";
    json += R"(,"install_result":)";
    const auto result = !reportBootSelection && phase == Phase::Restarting ? ota::Result::None : installResult;
    return json.append(std::to_string(unsigned(result))).append("}");
}

bool Controller::ready(bool online, bool settled) const
{
    return online && settled && available && (phase == Phase::Idle || phase == Phase::Paused);
}
} // namespace homeAssistant::firmware
