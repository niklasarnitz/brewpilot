#include "network/FirmwareReleases.h"
#include "ble/FirmwareUpdateSession.h"

#include <algorithm>
#include <charconv>
#include <utility>

namespace firmware_releases
{
namespace
{
using Version = std::array<uint32_t, 3>;

bool removePrefix(std::string_view &text, std::string_view prefix)
{
    if (text.substr(0, prefix.size()) != prefix)
        return false;
    text.remove_prefix(prefix.size());
    return true;
}

// Consume vMAJOR.MINOR.PATCH and leave the suffix for the caller to check.
std::optional<Version> parseVersion(std::string_view &text)
{
    Version version{};
    char separator = 'v';
    for (auto &part : version)
    {
        if (text.empty() || text.front() != separator)
            return std::nullopt;
        text.remove_prefix(1);
        separator = '.';
        const auto *begin = text.data();
        const auto [end, error] = std::from_chars(begin, begin + text.size(), part);
        if (error != std::errc{} || (end - begin > 1 && text.front() == '0'))
            return std::nullopt;
        text.remove_prefix(end - begin);
    }
    return version;
}

bool describeSuffix(std::string_view suffix)
{
    // tools/firmware-version.py removes only fw- from git describe output.
    constexpr std::string_view dirty = "-dirty";
    if (suffix.size() >= dirty.size() && suffix.substr(suffix.size() - dirty.size()) == dirty)
        suffix.remove_suffix(dirty.size());
    if (suffix.empty())
        return true;
    if (!removePrefix(suffix, "-"))
        return false;
    const auto endCount = suffix.find_first_not_of("0123456789");
    if (endCount == 0 || endCount == std::string_view::npos)
        return false;
    suffix.remove_prefix(endCount);
    return removePrefix(suffix, "-g") && !suffix.empty() &&
           suffix.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::optional<Version> installedFloor(std::string_view stamp)
{
    auto version = parseVersion(stamp);
    return version && describeSuffix(stamp) ? version : std::nullopt;
}
} // namespace

Selector::Selector(std::string_view installedVersion, std::string_view machine, std::string_view pcb, uint32_t capacity)
    : floor(installedFloor(installedVersion)), assetPrefix("BrewPilot-"), capacity(capacity)
{
    assetPrefix.append(machine).append("-pcb-").append(pcb).append("-");
}

void Selector::consider(const Release &release)
{
    auto suffix = release.tag;
    if (!floor || release.draft || release.prerelease || !removePrefix(suffix, "fw-"))
        return;
    const auto version = parseVersion(suffix);
    if (!version || !suffix.empty() || *version <= *floor)
        return;

    auto imageName = assetPrefix;
    imageName.append(release.tag).append(".bin");
    auto signatureName = imageName + ".sig";
    const auto image = std::find_if(release.assets.begin(), release.assets.end(), [&](const Asset &asset) {
        return asset.name == imageName && asset.uploaded && asset.size >= ota::targetOffset + ota::targetSize && asset.size <= capacity;
    });
    if (image == release.assets.end())
        return;
    const bool hasSignature = std::any_of(release.assets.begin(), release.assets.end(), [&](const Asset &asset) {
        return asset.name == signatureName && asset.uploaded && asset.size == ota::Verifier::signatureSize;
    });
    if (!hasSignature)
        return;

    best = Update{std::string(release.tag), std::string(release.notes), std::move(imageName), std::move(signatureName),
                  image->size};
    floor = version;
}

const std::optional<Update> &Selector::latest() const
{
    return best;
}
} // namespace firmware_releases
