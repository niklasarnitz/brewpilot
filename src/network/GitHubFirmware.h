#pragma once

#include "ble/FirmwareUpdateSession.h"
#include "network/FirmwareReleases.h"

#include <functional>

namespace firmware_releases
{
using AttachTrust = int (*)(void *); // ESP-IDF certificate-bundle attach callback (esp_err_t).
enum class ScanResult { Complete, Transport, Format, Incomplete, Limit };

// Incomplete means resume with the same selector and next page after the batch cooldown.
ScanResult scanGitHub(Selector &selector, unsigned &nextPage, AttachTrust trust, unsigned &requests,
                     const std::function<ScanResult()> &beforePage);

struct Download
{
    std::string url;
    std::array<uint8_t, ota::Verifier::signatureSize> signature;
};

// Fetch the detached signature and resolve the image URL before reserving the shared OTA session.
std::optional<Download> prepareGitHubDownload(const Update &update, AttachTrust trust);
} // namespace firmware_releases
