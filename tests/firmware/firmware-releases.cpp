#include "Scenarios.h"
#include "network/FirmwareReleases.h"

#include <stdexcept>

namespace
{
using firmware_releases::Release;
using firmware_releases::Selector;
constexpr std::string_view s27 = "rancilio-s27";
constexpr std::string_view m29 = "la-cimbali-m29-select";

void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// Names and sizes mirror the separate firmware and Android jobs on a published release.
void considerPair(Selector &selector, std::string_view tag, std::string_view machine = s27,
                  std::string_view pcb = "0.3", bool draft = false, bool prerelease = false)
{
    const auto image = std::string("BrewPilot-").append(machine).append("-pcb-").append(pcb).append("-")
                           .append(tag).append(".bin");
    const auto signature = image + ".sig";
    const auto notes = std::string("Notes for ").append(tag);
    selector.consider({tag, draft, prerelease, notes, {{"brewpilot-0.1.4-20f2aed.apk", 12345, true},
                                                     {image, 1254321, true}, {signature, 64, true}}});
}
} // namespace

void firmwareReleaseSelection()
{
    Selector selector("v1.9.8", s27, "0.3");
    considerPair(selector, "v0.3");
    considerPair(selector, "v8.0.0");
    considerPair(selector, "fw-v1.9.8");
    considerPair(selector, "fw-v1.8.99");
    require(!selector.latest(), "PCB tags and same or older firmware are never offered");

    considerPair(selector, "fw-v1.9.10");
    considerPair(selector, "fw-v1.10.0");
    considerPair(selector, "fw-v1.9.11");
    considerPair(selector, "fw-v3.0.0", m29);
    considerPair(selector, "fw-v4.0.0", s27, "0.30");
    considerPair(selector, "fw-v5.0.0", s27, "0.3", true);
    considerPair(selector, "fw-v6.0.0", s27, "0.3", false, true);
    considerPair(selector, "fw-v7.0.0-rc.1");
    for (const auto *tag : {"fw-v8.0", "fw-v8..2", "fw-v8.01.2", "fw-v8.0.2.1", "fw-v8.0.2+build",
                           "fw-v4294967296.0.0", "fw-v8.0.2-11-g20f2aed"})
        considerPair(selector, tag);

    const auto &winner = selector.latest();
    require(winner && winner->tag == "fw-v1.10.0" && winner->notes == "Notes for fw-v1.10.0" &&
                winner->imageName == "BrewPilot-rancilio-s27-pcb-0.3-fw-v1.10.0.bin" &&
                winner->signatureName == "BrewPilot-rancilio-s27-pcb-0.3-fw-v1.10.0.bin.sig" &&
                winner->imageSize == 1254321,
            "the greatest compatible stable version supplies its own download metadata and notes");

    Selector otherBoard("v1.10.0", m29, "0.30");
    considerPair(otherBoard, "fw-v2.0.0", m29, "0.30");
    considerPair(otherBoard, "fw-v3.0.0", m29);
    require(otherBoard.latest() && otherBoard.latest()->tag == "fw-v2.0.0", "M29 uses its exact PCB revision too");
}

void firmwareReleaseAssetPair()
{
    Selector selector("v1.0.0", s27, "0.3", 1254321);
    considerPair(selector, "fw-v1.0.1");
    Release newer{"fw-v2.0.0", false, false, "", {{"brewpilot-9.9.9-20f2aed.apk", 12345, true}}};
    selector.consider(newer);
    // A correct signature can't rescue a wrong, pending or truncated binary.
    const firmware_releases::Asset signature{"BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin.sig", 64, true};
    newer.assets.push_back(signature);
    newer.assets.push_back({"BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin", 351, true});
    selector.consider(newer);
    newer.assets.back().size = 352;
    newer.assets.back().uploaded = false;
    selector.consider(newer);
    newer.assets.back().uploaded = true;
    // An uploaded binary needs its own uploaded 64-byte signature from the same release.
    newer.assets[1] = {"BrewPilot-rancilio-s27-pcb-0.3-fw-v1.0.1.bin.sig", 64, true};
    selector.consider(newer);
    newer.assets[1] = signature;
    newer.assets[1].size = 63;
    selector.consider(newer);
    newer.assets[1].size = 64;
    newer.assets[1].uploaded = false;
    selector.consider(newer);
    require(selector.latest() && selector.latest()->tag == "fw-v1.0.1",
            "incomplete newer releases, including APK-only releases, do not hide a usable firmware release");

    newer.assets[1].uploaded = true;
    selector.consider(newer);
    require(selector.latest() && selector.latest()->tag == "fw-v2.0.0" && selector.latest()->imageSize == 352,
            "exactly the minimum image metadata and signature lengths qualify");
    Selector limited("v1.0.0", s27, "0.3", 351);
    limited.consider(newer);
    require(!limited.latest(), "an image one byte above the OTA capacity is never offered");
}

void firmwareReleaseInstalledVersion()
{
    for (const auto *stamp : {"v1.10.0", "v1.10.0-dirty", "v1.10.0-13-g20f2aed", "v1.10.0-13-g20f2aed-dirty"})
    {
        Selector selector(stamp, s27, "0.3");
        considerPair(selector, "fw-v1.10.0");
        considerPair(selector, "fw-v1.9.99");
        require(!selector.latest(), "a describe stamp preserves its stable base as the minimum version");
        considerPair(selector, "fw-v1.10.1");
        require(selector.latest() && selector.latest()->tag == "fw-v1.10.1", "a newer stable version qualifies");
    }

    for (const auto *stamp : {"", "20f2aed", "20f2aed-dirty", "unknown", "v1.10.0-rc.1", "v1.10.0garbage",
                             "v1.10.0-13", "v1.10.0-13-x20f2aed", "v1.10.0-13-g", "v1.10.0-13-g20f2aed-typo"})
    {
        Selector selector(stamp, s27, "0.3");
        considerPair(selector, "fw-v8.0.0");
        require(!selector.latest(), "unorderable installed builds cannot prove a release is an upgrade");
    }
}
