#include "ota/UpdateController.h"

#include "utils/Json.h"

#include <algorithm>
#include <utility>

namespace ota
{
using json::quote;

namespace
{
constexpr uint64_t checkInterval = 24 * 60 * 60;
constexpr auto releasesUrl = "https://github.com/niklasarnitz/brewpilot/releases";

// Stay within the wire byte limit without cutting a UTF-8 code point.
std::string_view boundedText(std::string_view text, size_t limit)
{
    size_t size = std::min(text.size(), limit);
    while (size > 0 && size < text.size() && (static_cast<unsigned char>(text[size]) & 0xc0u) == 0x80u)
        --size;
    return text.substr(0, size);
}
} // namespace

UpdateController::UpdateController(std::string_view installedVersion) : installed(boundedText(installedVersion, 96)) {}

bool UpdateController::beginCheck(uint64_t operatingSeconds, bool online, bool manual)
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

void UpdateController::finishCheck(bool succeeded, std::optional<Release> newer)
{
    if (phase != Phase::Checking)
        return;
    if (succeeded)
        available = std::move(newer);
    checkFailed = !succeeded;
    phase = Phase::Idle;
}

std::optional<Release> UpdateController::requestInstall(bool online, bool settled)
{
    // Reject without changing the previous request's result.
    if (!ready(online, settled))
        return std::nullopt;
    phase = Phase::Installing;
    percentage = 0;
    installResult = Result::None;
    return available;
}

void UpdateController::received(uint32_t bytes)
{
    if (phase == Phase::Installing)
        percentage = unsigned(uint64_t(std::min(bytes, available->imageSize)) * 100 / available->imageSize);
}

void UpdateController::finishInstall(Result result)
{
    if (phase != Phase::Installing)
        return;
    installResult = result;
    phase = result == Result::Installed ? Phase::Restarting : Phase::Idle;
}

std::string UpdateController::stateJson() const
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

std::string UpdateController::attributesJson(bool online, bool settled) const
{
    constexpr const char *phases[] = {"idle", "checking", "installing", "restarting"};
    std::string json;
    json.reserve(80);
    json = R"({"phase":)";
    quote(json, phases[unsigned(phase)]).append(R"(,"ready":)");
    json += ready(online, settled) ? "true" : "false";
    json += R"(,"check_failed":)";
    json += checkFailed ? "true" : "false";
    json += R"(,"install_result":)";
    // Only the next boot proves an install, so Restarting reports no result yet.
    const auto result = phase == Phase::Restarting ? Result::None : installResult;
    return json.append(std::to_string(unsigned(result))).append("}");
}

bool UpdateController::ready(bool online, bool settled) const
{
    return online && settled && available && phase == Phase::Idle;
}
} // namespace ota
