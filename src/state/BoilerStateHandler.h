#pragma once

#include <stdint.h>

class BoilerStateHandler
{
private:
    enum class BoilerState
    {
        BOILER_ABOVE_TARGET_AND_FILLED,
        BOILER_ABOVE_TARGET_BUT_FILLING,
        BOILER_BELOW_TARGET
    };

    bool &isFillingBoiler;
    bool &fillFault;

    uint32_t lastCheckTime = 0;
    uint32_t fillStartedAt = 0;
    uint32_t probePoweredAt = 0;

    bool hasTurnedOnBoilerProbeVoltage = false;
    bool lastReadingFull = false;

    BoilerState internalState = BoilerState::BOILER_ABOVE_TARGET_AND_FILLED;

    bool readBoilerProbe();

public:
    BoilerStateHandler(bool &isFillingBoiler, bool &fillFault);

    // Claims the probe pins. Call once before handleState().
    void setup();

    void handleState();

    // The latest probe reading said full and no fill or overfill runs.
    bool confirmedFull() const;
};
