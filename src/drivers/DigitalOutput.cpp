#include "drivers/DigitalOutput.h"

#include "Log.h"

DigitalOutput::DigitalOutput(uint8_t pin, const char *name, bool isInverted, Labels labels, bool logChanges)
    : pin(pin), name(name), isInverted(isInverted), labels(labels), logChanges(logChanges) {}

void DigitalOutput::setup()
{
    // Latch the inactive level before enabling the output driver, so inverted
    // loads never see their active level at boot. Arduino-ESP32 ignores
    // digitalWrite() until pinMode() has claimed the pin, so claim it as an input first.
    pinMode(pin, INPUT);
    setActive(false);
    pinMode(pin, OUTPUT);
}

void DigitalOutput::setActive(bool newState)
{
    const bool changed = newState != active;
    active = newState;
    digitalWrite(pin, newState != isInverted ? HIGH : LOW);

    if (logChanges && changed)
    {
        appLog("HW", "%s: %s %s", labels.device, newState ? labels.active : labels.inactive, name);
    }
}

bool DigitalOutput::isActive() const
{
    return active;
}
