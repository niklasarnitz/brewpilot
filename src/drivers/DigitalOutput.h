#pragma once

#include <stdint.h>

// A GPIO that drives one load, with configurable polarity and change logging.
// The constructor touches no hardware; call setup() once before setActive().
class DigitalOutput
{
public:
    struct Labels
    {
        const char *device;   // e.g. "Relay"
        const char *active;   // e.g. "Enable"
        const char *inactive; // e.g. "Disable"
    };

    DigitalOutput(uint8_t pin, const char *name, bool isInverted, Labels labels, bool logChanges = true);

    // Latches the inactive level, then enables the output driver.
    void setup();

    void setActive(bool newState);

    bool isActive() const;

private:
    uint8_t pin;
    const char *name;
    bool isInverted;
    Labels labels;
    bool logChanges;
    bool active = false;
};
