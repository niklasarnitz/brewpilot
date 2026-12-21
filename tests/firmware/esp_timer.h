#pragma once

#include <Arduino.h>

// Test the split between the wrapping Arduino clock and the monotonic ESP timer.
inline int64_t testTimerEpochMs = 0;
inline int64_t esp_timer_get_time() { return 1000LL * (testTimerEpochMs + millis()); }
