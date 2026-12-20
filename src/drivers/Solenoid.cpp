#include "drivers/Solenoid.h"

Solenoid::Solenoid(uint8_t pin, const char *name, bool isInverted)
    : output(pin, name, isInverted, {"Solenoid", "Open", "Close"}) {}

void Solenoid::setup()
{
    output.setup();
}

void Solenoid::setOpen(bool newState, const std::atomic<unsigned> *inhibitors)
{
    output.setActive(newState, inhibitors);
}

bool Solenoid::isOpen() const
{
    return output.isActive();
}
