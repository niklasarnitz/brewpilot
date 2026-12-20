#include "state/FlowMeter.h"

#include <Arduino.h>
#include <esp_timer.h>
#include "config/SelectedMachine.h"

void IRAM_ATTR FlowMeter::pulse()
{
#if defined(ARDUINO_ARCH_ESP32)
    portENTER_CRITICAL_ISR(&mux);
#else
    std::lock_guard<std::mutex> lock(mux);
#endif
    // Arduino millis() lives in flash. On ESP32 the timer is in IRAM and division is in ROM.
    ++reading.count;
    reading.lastAt = uint32_t(esp_timer_get_time() / 1000);
#if defined(ARDUINO_ARCH_ESP32)
    portEXIT_CRITICAL_ISR(&mux);
#endif
}

FlowMeter::Sample FlowMeter::sample() const
{
#if defined(ARDUINO_ARCH_ESP32)
    portENTER_CRITICAL(&mux);
#else
    std::lock_guard<std::mutex> lock(mux);
#endif
    auto result = reading;
    result.at = uint32_t(esp_timer_get_time() / 1000);
#if defined(ARDUINO_ARCH_ESP32)
    portEXIT_CRITICAL(&mux);
#endif
    return result;
}

bool FlowMeter::stalled(Sample start, Sample current)
{
    if constexpr (!FLOWMETERS_ACTIVE)
        return false;
    constexpr auto limit = machineConfig.noPulseLimitMs;
    const auto last = current.count == start.count ? start.at : current.lastAt;
    return current.at - last >= limit;
}
