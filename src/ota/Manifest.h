#pragma once

#include "ota/UpdateSession.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace ota
{
// A newer release that this machine can install.
struct Release
{
    std::string tag;
    std::string notes;
    std::string imageUrl;
    uint32_t imageSize;
    std::array<uint8_t, Verifier::signatureSize> signature;
};

struct RunningImage
{
    std::string_view version;
    std::string_view machine;
    std::string_view pcb;
    uint32_t slotCapacity;
};

// tools/package-firmware.py writes this file and the release workflow attaches it to every firmware release.
inline constexpr auto manifestUrl = "https://github.com/niklasarnitz/brewpilot/releases/latest/download/firmware.json";
inline constexpr size_t maxManifestBytes = 8 * 1024;

// False for a malformed manifest. Sets newer only for a stable release above the running version that has an
// image for this machine. A running version without a recognizable stable base cannot prove an upgrade.
// The OTA session still verifies the image's target and signature.
bool parseManifest(const std::string &json, const RunningImage &running, std::optional<Release> &newer);
} // namespace ota
