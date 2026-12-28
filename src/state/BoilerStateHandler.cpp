#include "state/BoilerStateHandler.h"
#include "state/State.h"

#include "Log.h"
#include "storage/Diagnostics.h"

#include "config/BoardPins.h"

#if defined(ARDUINO_ARCH_ESP32)
#include <esp_adc/adc_oneshot.h>
#endif

namespace
{
constexpr uint32_t BOILER_FILL_WAIT_TIME_MS = 2000;
constexpr uint32_t BOILER_FILL_WARNING_MS = 120000;
constexpr uint32_t PROBE_SETTLE_TIME_MS = 50;
constexpr uint16_t BOILER_FILL_LEVEL = 1000; // Value for the LaCimbali M29 Select DT2 / R

// Arduino analogRead returns zero on error, indistinguishable from a wet probe.
// The probe is the sole ADC1 user. Keep its unit for the lifetime of the firmware.
esp_err_t readProbe(int &raw)
{
    static_assert(pins::BOILER_PROBE == 34, "ESP32 ADC1 channel 6 is GPIO34");
    static adc_oneshot_unit_handle_t unit = nullptr;
    static bool configured = false;
    if (!unit)
    {
        adc_oneshot_unit_init_cfg_t config{};
        config.unit_id = ADC_UNIT_1;
        const auto status = adc_oneshot_new_unit(&config, &unit);
        if (status != ESP_OK)
            return status;
    }
    if (!configured)
    {
        const adc_oneshot_chan_cfg_t channel{ADC_ATTEN_DB_12, ADC_BITWIDTH_12};
        const auto status = adc_oneshot_config_channel(unit, ADC_CHANNEL_6, &channel);
        if (status != ESP_OK)
            return status;
        configured = true;
    }
    return adc_oneshot_read(unit, ADC_CHANNEL_6, &raw);
}
} // namespace

BoilerStateHandler::BoilerStateHandler(State &state)
    : isFillingBoiler(state.isFillingBoiler) {}

void BoilerStateHandler::setup()
{
    pinMode(pins::BOILER_PROBE, INPUT);
    pinMode(pins::OUT_BOILER_VOLTAGE, OUTPUT);

    digitalWrite(pins::OUT_BOILER_VOLTAGE, LOW);
}

// Use the settled reading directly. Averaging across 2 s samples would delay a dry-probe response.
bool BoilerStateHandler::readBoilerProbe()
{
    int rawValue = 0;
    const auto status = readProbe(rawValue);
    digitalWrite(pins::OUT_BOILER_VOLTAGE, LOW);
    hasTurnedOnBoilerProbeVoltage = false;
    lastProbe = {true, status, rawValue};
    diagnostics::journal.condition(diagnostics::Code::ProbeRead, 0, status != ESP_OK, status);
    if (status != ESP_OK)
    {
        lastReadingFull = false;
        isFillingBoiler = false;
        internalState = BoilerState::IDLE;
        appLog("BOILER", "Probe ADC error %d; fill disabled until next valid sample", status);
        return false;
    }
    lastReadingFull = rawValue <= BOILER_FILL_LEVEL;
    appLog("BOILER", "Boiler is %sfull; raw value: %d", lastReadingFull ? "" : "not ", rawValue);
    return true;
}

UpdateReadiness BoilerStateHandler::updateReadiness() const
{
    if (!lastReadingFull || internalState != BoilerState::IDLE)
        return UpdateReadiness::Blocked;
    // OTA polls before the state handlers: don't accept against stale data on the conversion pass.
    return hasTurnedOnBoilerProbeVoltage ? UpdateReadiness::Sampling : UpdateReadiness::Ready;
}

bool BoilerStateHandler::fillingTooLong(uint32_t now) const
{
    return isFillingBoiler && now - fillStartedAt >= BOILER_FILL_WARNING_MS;
}

diagnostics::Probe BoilerStateHandler::probe() const { return lastProbe; }

void BoilerStateHandler::handleState(uint32_t now)
{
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
        if (!readBoilerProbe())
            return;
        switch (internalState)
        {
        case BoilerState::IDLE:
            if (!lastReadingFull)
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
            internalState = BoilerState::IDLE;
            isFillingBoiler = false;
            break;
        case BoilerState::BOILER_BELOW_TARGET:
            if (lastReadingFull)
            {
                appLog("BOILER", "Overfill a little");
                internalState = BoilerState::BOILER_ABOVE_TARGET_BUT_FILLING;
            }
            break;
        }
    }
}
