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
        uint64_t at; // Monotonic milliseconds; the ISR keeps only the low word of lastAt.
        uint32_t count;
        uint32_t lastAt;
    };

    void pulse();
    Sample sample() const;
    static bool stalled(Sample start, Sample current);

private:
    // Only the ISR writes. The loop timestamps its copy under the same lock.
    Sample reading{};
#if defined(ARDUINO_ARCH_ESP32)
    mutable portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
#else
    mutable std::mutex mux;
#endif
};
