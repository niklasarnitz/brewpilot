#pragma once

#include <Arduino.h>
#ifdef TEST_OTA_MACHINE_LOOP
#include "../firmware/esp_timer.h"
#else
inline int64_t esp_timer_get_time() { return 1000LL * millis(); }
#endif

struct esp_timer_create_args_t
{
    void (*callback)(void *);
    void *arg;
};
using esp_timer_handle_t = esp_timer_create_args_t *;

namespace fake
{
inline esp_timer_create_args_t timer{};
inline uint32_t timerStartedAt = 0;
inline uint32_t timerDurationMs = 0;
inline bool failTimerCreate = false;
inline bool failTimerStart = false;

inline void pollTimer(uint32_t now)
{
    if (timerDurationMs && now - timerStartedAt >= timerDurationMs)
    {
        timerStartedAt += ((now - timerStartedAt) / timerDurationMs) * timerDurationMs;
        timer.callback(timer.arg);
    }
}
} // namespace fake

inline int esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *timer)
{
    if (fake::failTimerCreate)
        return -1;
    fake::timer = *args;
    *timer = &fake::timer;
    return 0;
}

inline int esp_timer_start_periodic(esp_timer_handle_t, uint64_t microseconds)
{
    if (fake::failTimerStart)
        return -1;
    fake::timerStartedAt = millis();
    fake::timerDurationMs = microseconds / 1000;
    return 0;
}

inline int esp_timer_stop(esp_timer_handle_t)
{
    fake::timerDurationMs = 0;
    return 0;
}
