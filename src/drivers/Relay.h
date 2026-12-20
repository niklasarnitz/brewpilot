#pragma once

#include <stdint.h>

#include "drivers/DigitalOutput.h"

class Relay
{
public:
    Relay(uint8_t pin, const char *name, bool isInverted = false);

    void setup();

    void setEnabled(bool newState, const std::atomic<unsigned> *inhibitors = nullptr);

    bool isEnabled() const;

private:
    DigitalOutput output;
};
