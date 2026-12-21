#pragma once

#include <stdint.h>
#include "Health.h"

struct State;

class BoilerStateHandler
{
private:
    enum class BoilerState
    {
        IDLE,
        BOILER_ABOVE_TARGET_BUT_FILLING,
        BOILER_BELOW_TARGET
    };

    bool &isFillingBoiler;

    uint32_t lastCheckTime = 0;
    uint32_t probePoweredAt = 0;
    uint32_t fillStartedAt = 0;

    bool hasTurnedOnBoilerProbeVoltage = false;
    bool lastReadingFull = false;
    diagnostics::Probe lastProbe{};

    BoilerState internalState = BoilerState::IDLE;

    // True on a valid conversion, including a dry reading.
    bool readBoilerProbe();

public:
    explicit BoilerStateHandler(State &state);

    // Claims the probe pins. Call once before handleState().
    void setup();

    void handleState(uint32_t now);
    bool fillingTooLong(uint32_t now) const;
    diagnostics::Probe probe() const;

    // The latest probe reading said full and no fill or overfill runs. Flash
    // admission also requires that a new reading isn't already settling.
    bool confirmedFull(bool requireSettledProbe = true) const;
};
