#pragma once

// Just enough of Arduino, FreeRTOS and ESP-IDF to compile src/ota/FirmwareUpdate.cpp on the host.
// Every call that would wait on the BLE side throws, so a test fails instead of hanging.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <stdexcept>

#ifdef TEST_OTA_MACHINE_LOOP
#include "../firmware/Arduino.h"
#endif

#define CONFIG_APP_ROLLBACK_ENABLE 1

struct WouldBlock : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

namespace fake
{
#ifdef TEST_OTA_MACHINE_LOOP
inline uint32_t &now = testMillis;
#else
inline uint32_t now = 1;
#endif
inline bool restarted = false;
inline bool lockHeldByBle = false; // A BLE callback holds the update lock, e.g. while erasing flash.
inline std::function<void()> onDelay;
} // namespace fake

#ifndef TEST_OTA_MACHINE_LOOP
inline uint32_t millis() { return fake::now; }
struct FakeSerial
{
    void printf(const char *, ...) const {}
};
inline FakeSerial Serial;
#endif

struct FakeEsp
{
    void restart() const { fake::restarted = true; }
};
inline FakeEsp ESP;

using SemaphoreHandle_t = bool *;
using TickType_t = uint32_t;
constexpr int pdTRUE = 1;
constexpr TickType_t portMAX_DELAY = UINT32_MAX;

inline void vTaskDelay(TickType_t ticks)
{
    fake::now += ticks;
    if (fake::onDelay)
        fake::onDelay();
}

using StaticSemaphore_t = bool;
inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *lock)
{
    *lock = false;
    return lock;
}

inline int xSemaphoreTake(SemaphoreHandle_t lock, TickType_t wait)
{
    if (*lock || fake::lockHeldByBle)
    {
        if (wait == 0)
            return 0;
        throw WouldBlock("waited for the update lock");
    }
    *lock = true;
    return pdTRUE;
}

inline void xSemaphoreGive(SemaphoreHandle_t lock) { *lock = false; }
