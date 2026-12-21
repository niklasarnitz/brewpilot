#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace firmware_releases
{
struct Asset
{
    std::string_view name;
    uint32_t size;
    bool uploaded;
};

struct Release
{
    std::string_view tag;
    bool draft;
    bool prerelease;
    std::string_view notes;
    std::vector<Asset> assets;
};

struct Update
{
    std::string tag;
    std::string notes;
    std::string imageName;
    std::string signatureName;
    uint32_t imageSize;
};

// Feed one release at a time in any order, including across pages. The result owns its metadata.
// Asset names and sizes describe a download; the OTA writer still verifies its target and signature.
// Installed versions with no recognizable stable tag (e.g. a bare commit hash) cannot prove an upgrade.
class Selector
{
public:
    Selector(std::string_view installedVersion, std::string_view machine, std::string_view pcb, uint32_t capacity = UINT32_MAX);
    void consider(const Release &release);
    const std::optional<Update> &latest() const;

private:
    std::optional<std::array<uint32_t, 3>> floor;
    std::string assetPrefix;
    uint32_t capacity;
    std::optional<Update> best;
};
} // namespace firmware_releases
