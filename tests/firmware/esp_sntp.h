#pragma once

#include <sys/time.h>

inline void (*testClockSync)(timeval *);
inline void esp_sntp_set_time_sync_notification_cb(void (*cb)(timeval *)) { testClockSync = cb; }
