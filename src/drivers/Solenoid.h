#pragma once

#include <stdint.h>

#include "drivers/DigitalOutput.h"

class Solenoid
{
public:
    Solenoid(uint8_t pin, const char *name, bool isInverted = false);

    void setup();

    void setOpen(bool newState, const std::atomic<unsigned> *inhibitors = nullptr);

    bool isOpen() const;

private:
    DigitalOutput output;
};
