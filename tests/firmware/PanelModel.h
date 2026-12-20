#pragma once

#include "StateMachineFixture.h"
#include <iterator>

// Physical contacts from the two panel pinouts, independent of the firmware's
// IN_/OUT_ aliases. S27 switches go to ground; M29 switches go to scan rows.
inline constexpr int ground = -1;
struct PanelContact
{
    int input;
    int row;
};

inline constexpr Event panelEvents[] = {Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_DOUBLE_ESPRESSO,
                                        Event::RIGHT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO,
                                        Event::CONTINUOUS};
inline constexpr unsigned stopKey = 4;
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
inline constexpr PanelContact panelContacts[][5] = {{{27, ground}, {26, ground}, {25, ground}, {36, ground}, {12, ground}}};
inline constexpr int teaRow = ground;
#else
inline constexpr int teaRow = 19;
inline constexpr PanelContact panelContacts[][5] = {
    {{26, 33}, {27, 33}, {26, 32}, {27, 32}, {25, 33}},
    {{12, 13}, {36, 13}, {12, 14}, {36, 14}, {39, 13}}};
#endif
// The board's SSR drive stage is active high for both machines.
inline constexpr int outputOn = HIGH;
inline constexpr int outputOff = LOW;
inline constexpr unsigned panelGroups = std::size(panelContacts);
inline bool panelKeys[panelGroups][5]{};
inline bool panelTea = false;

// Model independently decoded contacts, not ghosting through the real keypad.
int readPanelPin(int pin);
void releasePanel();

// Raw 10 ms scans starting with an accepted calibration tare.
struct TareOracle
{
    unsigned downSamples = 0, zeroSamples = 0;
    bool canceled = false, active = true, water = false;
    void advance(bool stopDown, bool bleCancel, const scale::Sample &sample, uint32_t tare);
};
