#include "state/BoilerStateHandler.h"

#include "Log.h"

#include "config/BoardPins.h"
#include "config/SelectedMachine.h"

namespace
{
constexpr uint32_t BOILER_FILL_WAIT_TIME_MS = 2000;
constexpr uint32_t PROBE_SETTLE_TIME_MS = 50;
constexpr uint16_t BOILER_FILL_LEVEL = 1000; // Value for the LaCimbali M29 Select DT2 / R
} // namespace

BoilerStateHandler::BoilerStateHandler(bool &isFillingBoiler, bool &fillFault)
    : isFillingBoiler(isFillingBoiler), fillFault(fillFault) {}

void BoilerStateHandler::setup()
{
    pinMode(pins::BOILER_PROBE, INPUT);
    pinMode(pins::OUT_BOILER_VOLTAGE, OUTPUT);

    digitalWrite(pins::OUT_BOILER_VOLTAGE, LOW);
}

// Use the settled reading directly. Averaging across 2 s samples would delay a dry-probe response.
bool BoilerStateHandler::readBoilerProbe()
{
    const uint16_t rawValue = analogRead(pins::BOILER_PROBE);
    digitalWrite(pins::OUT_BOILER_VOLTAGE, LOW);
    hasTurnedOnBoilerProbeVoltage = false;
    const bool full = rawValue <= BOILER_FILL_LEVEL;
    appLog("BOILER", "Boiler is %sfull; raw value: %u", full ? "" : "not ", unsigned(rawValue));
    return full;
}

bool BoilerStateHandler::confirmedFull() const
{
    return lastReadingFull && internalState == BoilerState::BOILER_ABOVE_TARGET_AND_FILLED;
}

void BoilerStateHandler::handleState()
{
    if (fillFault)
        return;
    const uint32_t now = millis();
    // The overfill after a full reading ends on its own, so only a fill below target counts.
    if (isFillingBoiler && internalState == BoilerState::BOILER_BELOW_TARGET &&
        uint32_t(now - fillStartedAt) >= machineConfig.boilerFillLimitMs)
    {
        // A probe stuck dry or a missing water supply would otherwise run the pump dry. Only a restart
        // clears this, so someone looks at the machine first.
        appLog("BOILER", "Fill fault: still filling after %u s; filling stopped until restart",
               unsigned(machineConfig.boilerFillLimitMs / 1000));
        isFillingBoiler = false;
        fillFault = true;
        digitalWrite(pins::OUT_BOILER_VOLTAGE, LOW);
        hasTurnedOnBoilerProbeVoltage = false;
        return;
    }
    if (uint32_t(now - lastCheckTime) > BOILER_FILL_WAIT_TIME_MS || lastCheckTime == 0)
    {
        if (!hasTurnedOnBoilerProbeVoltage)
        {
            digitalWrite(pins::OUT_BOILER_VOLTAGE, HIGH);
            probePoweredAt = now;
            hasTurnedOnBoilerProbeVoltage = true;
            return;
        }
        if (uint32_t(now - probePoweredAt) < PROBE_SETTLE_TIME_MS)
            return;

        lastCheckTime = now;
        const bool boilerIsFilled = readBoilerProbe();
        lastReadingFull = boilerIsFilled; // The overfill ends even on a dry reading; this keeps it.
        switch (internalState)
        {
        case BoilerState::BOILER_ABOVE_TARGET_AND_FILLED:
            if (!boilerIsFilled)
            {
                appLog("BOILER", "Start filling");
                isFillingBoiler = true;
                fillStartedAt = now;
                internalState = BoilerState::BOILER_BELOW_TARGET;
            }
            break;
        case BoilerState::BOILER_ABOVE_TARGET_BUT_FILLING:
            // intentionally ignores the read value. This state is only a delay to overfill a little.
            // if it's already underfilled again, it will start filling again on next cycle
            appLog("BOILER", "Stop filling");
            internalState = BoilerState::BOILER_ABOVE_TARGET_AND_FILLED;
            isFillingBoiler = false;
            break;
        case BoilerState::BOILER_BELOW_TARGET:
            if (boilerIsFilled)
            {
                appLog("BOILER", "Overfill a little");
                internalState = BoilerState::BOILER_ABOVE_TARGET_BUT_FILLING;
            }
            break;
        }
    }
}
