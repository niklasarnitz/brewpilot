#pragma once

#include "Arduino.h"

inline int64_t esp_timer_get_time() { return 0x01020304LL * 1000000 + int64_t(fake::now) * 1000; }
