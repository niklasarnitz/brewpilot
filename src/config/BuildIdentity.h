#pragma once

#if !defined(BREWPILOT_FIRMWARE_VERSION) && __has_include(<BrewPilotFirmwareVersion.h>)
#include <BrewPilotFirmwareVersion.h>
#endif

#if !defined(BREWPILOT_PCB_REV) || !defined(BREWPILOT_FIRMWARE_VERSION)
#error "Build through PlatformIO, which sets BREWPILOT_PCB_REV and BREWPILOT_FIRMWARE_VERSION"
#endif

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
#define BREWPILOT_MACHINE_ID "rancilio-s27"
#elif defined(BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT)
#define BREWPILOT_MACHINE_ID "la-cimbali-m29-select"
#endif

// The signed update target includes both the machine and PCB revision. Keep the format.
#define BREWPILOT_IMAGE_TARGET "BrewPilot image: machine=" BREWPILOT_MACHINE_ID " pcb=" BREWPILOT_PCB_REV

namespace build
{
constexpr auto machine = BREWPILOT_MACHINE_ID;
} // namespace build
