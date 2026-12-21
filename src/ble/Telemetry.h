#pragma once

#include "Backflush.h"
#include "Scale.h"
#include <algorithm>
#include <array>
#include <stdint.h>
#include <stdio.h>

#if !defined(BREWPILOT_PCB_REV) || !defined(BREWPILOT_FIRMWARE_VERSION)
#error "Build through PlatformIO, which sets BREWPILOT_PCB_REV and BREWPILOT_FIRMWARE_VERSION"
#endif

namespace telemetry
{
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
constexpr uint8_t model = 1;
constexpr auto modelName = "S27";
#define BREWPILOT_MACHINE_ID "rancilio-s27"
#elif defined(BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT)
constexpr uint8_t model = 2;
constexpr auto modelName = "M29";
#define BREWPILOT_MACHINE_ID "la-cimbali-m29-select"
#endif
constexpr auto machine = BREWPILOT_MACHINE_ID;

// Every image carries this text in its target field (src/ble/FirmwareUpdate.cpp), and an update installs
// only an image with the same field, so machine and PCB revision must match. Keep the format.
#define BREWPILOT_IMAGE_TARGET "BrewPilot image: machine=" BREWPILOT_MACHINE_ID " pcb=" BREWPILOT_PCB_REV

// Version of the BLE interface: status packet, info and firmware update.
// 2: program by weight from the app (scale status byte 5, scale command version 2), the doses and history
// characteristics, the signed update request (command 3) and update result 11.
// Protocol 3 adds the authenticated machine command channel and scale status v2.
constexpr unsigned protocol = 3;

inline auto factoryId(const uint8_t mac[6])
{
    std::array<char, sizeof("XXXXXXXXXXXX")> id{};
    snprintf(id.data(), id.size(), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return id;
}

// What this image was built for, so the app can pick a matching update.
inline auto info(const uint8_t mac[6])
{
    std::array<char, 192> text{};
    snprintf(text.data(), text.size(),
             R"({"protocol":%u,"machine":"%s","pcb":"%s","firmware":"%s","id":"%s","networkModes":true})",
             protocol, machine, BREWPILOT_PCB_REV, BREWPILOT_FIRMWARE_VERSION, factoryId(mac).data());
    return text;
}

inline auto deviceName(const uint8_t mac[6])
{
    std::array<char, sizeof("BrewPilot-S27-XXXXXXXXXXXX")> name{};
    snprintf(name.data(), name.size(), "BrewPilot-%s-%s", modelName, factoryId(mac).data());
    return name;
}

struct Group
{
    uint8_t button;
    uint8_t cycle;
    uint32_t current;
    uint32_t target;
    bool noFlow = false;
};

struct Snapshot
{
    uint8_t flags;
    uint8_t programming;
    Group one;
    Group two;
    bool updatingFirmware = false;
    uint8_t scaleOwner = 0;
    scale::Phase scalePhase = scale::Phase::Idle;
    bool boilerFillWarning = false;
};

// Optional 6E40000E: keep the original 18-byte characteristic intact for older apps.
inline std::array<uint8_t, 20> encodeScale(const Snapshot &s, const scale::Status &status)
{
    std::array<uint8_t, 20> bytes{};
    for (unsigned i = 0; i < status.size(); ++i)
        bytes[i] = status[i];
    bytes[18] = s.scaleOwner;
    bytes[19] = uint8_t(s.scalePhase);
    return bytes;
}

enum class StatusVersion : uint8_t { Legacy = 1, FullCycles = 2 };

inline std::array<uint8_t, 20> encode(const Snapshot &s, uint32_t uptime,
                                      StatusVersion version = StatusVersion::Legacy)
{
    const auto targetAndWarnings = uint8_t(s.programming | (unsigned(s.one.noFlow) << 5) |
                                          (unsigned(s.two.noFlow) << 6) | (unsigned(s.boilerFillWarning) << 7));
    // V1 app decoders reject the whole frame if either cycle exceeds their setting range.
    const auto cycleLimit = version == StatusVersion::Legacy ? backflush::maxCount : uint8_t{UINT8_MAX};
    std::array<uint8_t, 20> bytes{uint8_t(version), s.flags, s.one.button, s.two.button, targetAndWarnings,
                                  std::min(s.one.cycle, cycleLimit), std::min(s.two.cycle, cycleLimit), model};
    unsigned offset = 8;
    for (uint32_t pulses : {s.one.current, s.one.target, s.two.current, s.two.target})
    {
        if (pulses > UINT16_MAX)
            pulses = UINT16_MAX;
        bytes[offset++] = uint8_t(pulses);
        bytes[offset++] = uint8_t(pulses >> 8);
    }
    for (unsigned i = 0; i < 4; ++i)
        bytes[16 + i] = uint8_t(uptime >> (8 * i));
    return bytes;
}
} // namespace telemetry
