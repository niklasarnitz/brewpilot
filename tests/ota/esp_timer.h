#pragma once

#include <Arduino.h>
#ifdef TEST_OTA_MACHINE_LOOP
#include "../firmware/esp_timer.h"
#else
inline int64_t esp_timer_get_time() { return 1000LL * millis(); }
#endif
