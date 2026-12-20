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
    const uint64_t now = esp_timer_get_time() / 1000;
    // Keep the full idle interval even after weeks without flow. A wrapping clock
    // (the host fixture) instead supplies just the low 32 bits of milliseconds.
    const uint64_t elapsed = now < previousMs ? uint32_t(now - previousMs) : now - previousMs;
    // With no previous pulse the loop must check this edge against shot start.
    const bool gap = previousMs == UINT64_MAX || elapsed >= machineConfig.noPulseLimitMs;
    previousMs = now;
    ++reading.count;
    reading.lastAt = uint32_t(now);
    if (gap)
    {
        ++reading.gaps;
        reading.gapEndedAt = reading.lastAt;
    }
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
    // The first gap may include idle time before the valve opened. Any second
    // gap is entirely in the shot, even if several pulses arrived between ticks.
    const auto gaps = current.gaps - start.gaps;
    return current.at - last >= limit || gaps > 1 || (gaps == 1 && current.gapEndedAt - start.at >= limit);
}
