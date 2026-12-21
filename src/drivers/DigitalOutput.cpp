#include "drivers/DigitalOutput.h"

#include "Log.h"

namespace
{
portMUX_TYPE edgeLock = portMUX_INITIALIZER_UNLOCKED;
}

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

void DigitalOutput::inhibit(std::atomic<unsigned> &inhibitors)
{
    portENTER_CRITICAL(&edgeLock);
    ++inhibitors;
    portEXIT_CRITICAL(&edgeLock);
}

void DigitalOutput::setActive(bool newState, const Permit *permit)
{
    // Only the final veto and pin store are indivisible. Never log or wait
    // for the frame mutex while holding the cross-core spinlock.
    if (permit)
    {
        portENTER_CRITICAL(&edgeLock);
        const auto now = millis();
        if (permit->alternate && (permit->inhibitors.load() || uint32_t(now - permit->issuedAt) >= permit->lifetimeMs))
            permit = permit->alternate;
        newState = newState && !permit->inhibitors.load() && uint32_t(now - permit->issuedAt) < permit->lifetimeMs;
    }
    digitalWrite(pin, newState != isInverted ? HIGH : LOW);
    if (permit)
        portEXIT_CRITICAL(&edgeLock);

    const bool changed = newState != active;
    active = newState;
    if (logChanges && changed)
    {
        appLog("HW", "%s: %s %s", labels.device, newState ? labels.active : labels.inactive, name);
    }
}

bool DigitalOutput::isActive() const
{
    return active;
}
