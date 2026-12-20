#pragma once

// Everything that differs between machine configurations lives in this file.
// Include config/SelectedMachine.h rather than this header.
#if !defined(BREWPILOT_MACHINE_RANCILIO_S27)
#error "This machine config belongs to another build; include config/SelectedMachine.h"
#endif

#include <stdint.h>

#include "config/BoardPins.h"
#include "config/MachineConfig.h"

#define GROUP_ONE_ACTIVE 1
#define GROUP_TWO_ACTIVE 0

namespace rancilio_s27
{
constexpr MachineConfig config = {
    .relayConfig = {
        .pumpInverted = false,
        .groupOneInverted = false,
        .groupTwoInverted = false,
        .boilerFillInverted = false,
        .teaInverted = false,
    },
    .groupOneActive = GROUP_ONE_ACTIVE,
    .groupTwoActive = GROUP_TWO_ACTIVE,
    .hasFlowMeters = true,
    .backflushChord = BackflushChord::FirstDoseAndStop,
    .noPulseLimitMs = 15000,
};

// Both the group panel and the separate tea switch close to GND.
namespace panel
{
constexpr uint8_t IN_DOSE_1 = pins::FLEXIBLE_IO_4;
constexpr uint8_t IN_DOSE_2 = pins::FLEXIBLE_IO_5;
constexpr uint8_t IN_DOSE_3 = pins::FLEXIBLE_IO_6;
constexpr uint8_t IN_DOSE_4 = pins::FLEXIBLE_IO_1;
constexpr uint8_t IN_CONTINUOUS = pins::FLEXIBLE_IO_2;

constexpr uint8_t IN_TEA_WATER = pins::FLEXIBLE_IO_12;

// Common anode at 3.3 V; each output sinks its LED current.
constexpr uint8_t LED_DOSE_1 = pins::FLEXIBLE_IO_7;
constexpr uint8_t LED_DOSE_2 = pins::FLEXIBLE_IO_8;
constexpr uint8_t LED_DOSE_3 = pins::FLEXIBLE_IO_9;
constexpr uint8_t LED_DOSE_4 = pins::FLEXIBLE_IO_10;
constexpr uint8_t LED_CONTINUOUS = pins::FLEXIBLE_IO_11;
} // namespace panel
} // namespace rancilio_s27
