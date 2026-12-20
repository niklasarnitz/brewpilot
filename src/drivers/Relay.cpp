#include "drivers/Relay.h"

Relay::Relay(uint8_t pin, const char *name, bool isInverted)
    : output(pin, name, isInverted, {"Relay", "Enable", "Disable"}) {}

void Relay::setup()
{
    output.setup();
}

void Relay::setEnabled(bool newState, const std::atomic<unsigned> *inhibitors)
{
    output.setActive(newState, inhibitors);
}

bool Relay::isEnabled() const
{
    return output.isActive();
}
