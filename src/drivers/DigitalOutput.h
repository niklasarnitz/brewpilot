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
    struct Permit
    {
        const std::atomic<unsigned> &inhibitors;
        uint32_t issuedAt, lifetimeMs;
        const Permit *alternate = nullptr; // Any valid demand may run the shared pump.
    };
    struct EdgeCapture
    {
        void *context;
        // Runs inside the guarded GPIO section. Only take the meter/time snapshot here.
        void (*sample)(void *context);
    };
    void setActive(bool newState, const Permit *permit = nullptr, const EdgeCapture *capture = nullptr);

    bool isActive() const;

private:
    uint8_t pin;
    const char *name;
    bool isInverted;
    Labels labels;
    bool logChanges;
    bool active = false;
};
