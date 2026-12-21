#pragma once

#include "Scale.h"
#include "config/BuildIdentity.h"
#include <algorithm>
#include <array>
#include <stdint.h>
#include <stdio.h>

namespace telemetry
{
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
constexpr uint8_t model = 1;
constexpr auto modelName = "S27";
#elif defined(BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT)
constexpr uint8_t model = 2;
constexpr auto modelName = "M29";
#endif

constexpr unsigned protocol = 4;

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
             R"({"protocol":%u,"machine":"%s","pcb":"%s","firmware":"%s","id":"%s"})",
             protocol, build::machine, BREWPILOT_PCB_REV, BREWPILOT_FIRMWARE_VERSION, factoryId(mac).data());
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
    bool boilerFillWarning = false;
};

inline std::array<uint8_t, 20> encodeActivity(const scale::Activity &activity)
{
    std::array<uint8_t, 20> bytes{1, uint8_t(activity.teaching), activity.calibration, activity.calibrationGroup};
    unsigned offset = 4;
    for (auto value : activity.pulsesPerLitre)
    {
        bytes[offset++] = uint8_t(value);
        bytes[offset++] = uint8_t(value >> 8);
    }
    for (const auto &group : activity.groups)
    {
        bytes[offset++] = uint8_t(group.link);
        bytes[offset++] = uint8_t(group.phase);
        for (unsigned shift = 0; shift < 32; shift += 8)
            bytes[offset++] = uint8_t(uint32_t(group.tenths) >> shift);
    }
    return bytes;
}

inline std::array<uint8_t, 20> encode(const Snapshot &s, uint32_t uptime)
{
    const auto targetAndWarnings = uint8_t(s.programming | (unsigned(s.one.noFlow) << 5) |
                                          (unsigned(s.two.noFlow) << 6) | (unsigned(s.boilerFillWarning) << 7));
    std::array<uint8_t, 20> bytes{2, s.flags, s.one.button, s.two.button, targetAndWarnings,
                                  s.one.cycle, s.two.cycle, model};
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
