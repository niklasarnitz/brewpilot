#if defined(BREWPILOT_MACHINE_RANCILIO_S27)

#include "output/LedActor.h"

#include <Arduino.h>

void LedActor::setup()
{
    for (auto &led : leds)
        led.setup();
}

void LedActor::loop(const State &state)
{
    using Button = GroupHeadButtonEvent;
    const auto active = state.groupOne.button();
    const uint32_t now = millis();
    if (active == Button::AUTO_BACKFLUSH)
    {
        if (!wasBackflushing)
            sweepStartedAt = now;
        wasBackflushing = true;

        // Hold each turn for one extra step. The last entry previews the next lap.
        constexpr unsigned path[] = {0, 1, 2, 3, 4, 4, 3, 2, 1, 0, 0};
        const uint32_t elapsed = now - sweepStartedAt;
        const unsigned step = (elapsed / 150) % 10;
        const bool overlap = elapsed % 150 >= 100;
        for (unsigned i = 0; i < 5; ++i)
            leds[i].setActive(i == path[step] || (overlap && i == path[step + 1]));
        return;
    }

    wasBackflushing = false;
    leds[0].setActive(active == Button::LEFT_SINGLE_ESPRESSO);
    leds[1].setActive(active == Button::LEFT_DOUBLE_ESPRESSO);
    leds[2].setActive(active == Button::RIGHT_SINGLE_ESPRESSO);
    leds[3].setActive(active == Button::RIGHT_DOUBLE_ESPRESSO);
    const bool programming = state.programming.keypad() == ProgrammingTarget::GROUP_ONE;
    leds[4].setActive(active == Button::CONTINUOUS || (programming && now % 1000 < 500));
}

#endif
