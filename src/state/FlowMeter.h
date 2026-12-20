#pragma once

#include <stdint.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <freertos/FreeRTOS.h>
#else
#include <mutex>
#endif

class FlowMeter
{
public:
    struct Sample
    {
        uint32_t at, count, lastAt, gaps, gapEndedAt;
    };

    void pulse();
    Sample sample() const;
    static bool stalled(Sample start, Sample current);

private:
    // Only the ISR writes. The loop timestamps its copy under the same lock.
    Sample reading{};
    uint64_t previousMs = UINT64_MAX;
#if defined(ARDUINO_ARCH_ESP32)
    mutable portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
#else
    mutable std::mutex mux;
#endif
};
