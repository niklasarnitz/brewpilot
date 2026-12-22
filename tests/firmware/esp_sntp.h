#pragma once

#include <sys/time.h>
#include <cassert>
#include <string>
#include <vector>

inline void (*testClockSync)(timeval *);
inline void esp_sntp_set_time_sync_notification_cb(void (*cb)(timeval *)) { testClockSync = cb; }
inline bool testSntpEnabled;
inline std::vector<std::string> testSntpCalls;
constexpr int ESP_SNTP_OPMODE_POLL = 0;
inline bool esp_sntp_enabled() { return testSntpEnabled; }
inline void esp_sntp_stop() { assert(testSntpEnabled); testSntpEnabled = false; testSntpCalls.emplace_back("stop"); }
inline void esp_sntp_setoperatingmode(int mode)
{
    assert(!testSntpEnabled && mode == ESP_SNTP_OPMODE_POLL);
    testSntpCalls.emplace_back("poll");
}
inline void esp_sntp_setservername(unsigned index, const char *name)
{
    assert(!testSntpEnabled);
    testSntpCalls.emplace_back(std::to_string(index) + ":" + (name ? name : "null"));
}
inline void esp_sntp_init() { assert(!testSntpEnabled); testSntpEnabled = true; testSntpCalls.emplace_back("init"); }
