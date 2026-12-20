#pragma once

#include <atomic>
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

    // Inhibition and a guarded edge share one GPIO critical section. The owner
    // clears its inhibition only after driving the affected outputs inactive.
    static void inhibit(std::atomic<unsigned> &inhibitors);
    void setActive(bool newState, const std::atomic<unsigned> *inhibitors = nullptr);

    bool isActive() const;

private:
    uint8_t pin;
    const char *name;
    bool isInverted;
    Labels labels;
    bool logChanges;
    bool active = false;
};
