#pragma once

#include <stdint.h>

struct RelayConfig
{
    bool pumpInverted;
    bool groupOneInverted;
    bool groupTwoInverted;
    bool boilerFillInverted;
    bool teaInverted;
};

// Keys that start the automatic backflush when pressed together.
enum class BackflushChord
{
    OuterDoseKeys,    // Left single and right double.
    FirstDoseAndStop, // Left single and continuous, pressed within 150 ms of each other.
};

struct MachineConfig
{
    RelayConfig relayConfig;

    // Whether the machine has this group head. An inactive group's input,
    // state handling, valve and flow meter are not compiled into the firmware.
    bool groupOneActive;
    bool groupTwoActive;

    // Whether flow meters are installed. Without them no flow-meter interrupt
    // is attached and doses have to be stopped manually.
    bool hasFlowMeters;

    BackflushChord backflushChord;

    // A group shot that doses by flow-meter pulses, or learns a dose, stops after this long without a
    // new pulse. Needs hasFlowMeters; continuous shots, backflush and weight doses are exempt.
    uint32_t noPulseLimitMs;
};
