#pragma once

#include "config/SelectedMachine.h"
#include "drivers/DigitalOutput.h"
#include "state/State.h"

class LedActor
{
    static constexpr DigitalOutput::Labels labels{"LED", "On", "Off"};
    static constexpr bool logChanges = false;
    DigitalOutput leds[5] = {
        {rancilio_s27::panel::LED_DOSE_1, "Dose 1", true, labels, logChanges},
        {rancilio_s27::panel::LED_DOSE_2, "Dose 2", true, labels, logChanges},
        {rancilio_s27::panel::LED_DOSE_3, "Dose 3", true, labels, logChanges},
        {rancilio_s27::panel::LED_DOSE_4, "Dose 4", true, labels, logChanges},
        {rancilio_s27::panel::LED_CONTINUOUS, "Continuous", true, labels, logChanges}};

    bool wasBackflushing = false;
    uint32_t sweepStartedAt = 0;

public:
    void setup();
    void loop(const State &state);
};
