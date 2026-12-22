#include "ota/Manifest.h"

#include "utils/Hex.h"

#include <cJSON.h>
#include <charconv>
#include <cmath>
#include <memory>

namespace ota
{
namespace
{
constexpr auto downloads = "https://github.com/niklasarnitz/brewpilot/releases/download/";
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

bool upgrades(std::string_view tag, std::string_view running)
{
    const auto installed = parseVersion(running);
    if (!installed || !describeSuffix(running) || !removePrefix(tag, "fw-"))
        return false;
    const auto offered = parseVersion(tag);
    return offered && tag.empty() && *offered > *installed;
}

const cJSON *get(const cJSON *object, const char *key) { return cJSON_GetObjectItemCaseSensitive(object, key); }

bool considerRelease(const cJSON *object, const RunningImage &running, std::optional<Release> &newer)
{
    const auto *tag = get(object, "tag");
    const auto *notes = get(object, "notes");
    const auto *images = get(object, "images");
    if (!cJSON_IsString(tag) || !cJSON_IsString(notes) || !cJSON_IsObject(images))
        return false;
    if (!upgrades(tag->valuestring, running.version))
        return true;

    std::string name("BrewPilot-");
    name.append(running.machine).append("-pcb-").append(running.pcb).append("-").append(tag->valuestring).append(".bin");
    const auto *image = get(images, name.c_str());
    if (!image)
        return true; // Another catalog entry may still support this machine and board.
    const auto *size = get(image, "size");
    const auto *signature = get(image, "signature");
    Release release{tag->valuestring, notes->valuestring, std::string(downloads).append(tag->valuestring).append("/").append(name), 0, {}};
    if (!cJSON_IsNumber(size) || !cJSON_IsString(signature) || size->valuedouble < targetOffset + targetSize ||
        size->valuedouble > UINT32_MAX || std::trunc(size->valuedouble) != size->valuedouble ||
        !hex::decode(signature->valuestring, release.signature.data(), release.signature.size()))
        return false;
    release.imageSize = uint32_t(size->valuedouble);
    if (release.imageSize <= running.slotCapacity &&
        (!newer || upgrades(release.tag, std::string_view(newer->tag).substr(3))))
        newer = std::move(release);
    return true;
}
} // namespace

bool parseManifest(const std::string &json, const RunningImage &running, std::optional<Release> &newer)
{
    newer.reset();
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithOpts(json.c_str(), nullptr, true), cJSON_Delete);
    std::optional<Release> selected;
    if (!considerRelease(root.get(), running, selected))
        return false;
    const auto *releases = get(root.get(), "releases");
    if (releases)
    {
        if (!cJSON_IsArray(releases))
            return false;
        for (const auto *entry = releases->child; entry; entry = entry->next)
            if (!considerRelease(entry, running, selected))
                return false;
    }
    newer = std::move(selected);
    return true;
}
} // namespace ota
