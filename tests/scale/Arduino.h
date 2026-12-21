#pragma once

#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <semaphore>
#include <thread>
#include <deque>
#include "ble/Scale.h"

#ifdef BREWPILOT_TEST_RADIO_LOOP
#include "../firmware/Arduino.h"
#endif

// Run the worker on its own thread, handing control back to the test at
// blocking calls. Only one thread touches the fake peripherals at a time.
namespace fake
{
#ifdef BREWPILOT_TEST_RADIO_LOOP
inline auto &now = testMillis;
#else
inline uint32_t now = 1;
inline bool stallClock = false;
#endif
inline std::thread worker;
inline std::binary_semaphore paused{0}, resume{0};
inline bool stopping = false;
struct TaskExit {};

inline void block()
{
    paused.release();
    resume.acquire();
    if (stopping)
        throw TaskExit{};
}

inline void step()
{
    resume.release();
    paused.acquire();
}

inline void stop()
{
    stopping = true;
    resume.release();
    worker.join();
}
} // namespace fake

#ifndef BREWPILOT_TEST_RADIO_LOOP
inline uint32_t millis()
{
    if (fake::stallClock)
    {
        fake::stallClock = false;
        fake::block();
    }
    return fake::now;
}
#endif
inline uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
inline void vTaskDelay(uint32_t ms)
{
    fake::block();
    fake::now += ms;
}
#ifndef BREWPILOT_TEST_RADIO_LOOP
inline void delay(uint32_t ms) { vTaskDelay(ms); }
#endif
inline int xTaskCreatePinnedToCore(void (*task)(void *), const char *, int, void *arg, int, void *, int)
{
    fake::worker = std::thread([=] {
        try { task(arg); }
        catch (fake::TaskExit &) {}
        assert(fake::stopping);
    });
    fake::paused.acquire();
    return 1;
}

using QueueHandle_t = std::deque<scale::Sample> *;
inline size_t capacity;
inline bool failQueueCreate = false;
inline QueueHandle_t xQueueCreate(size_t count, size_t size)
{
    assert(count > 1 && size == sizeof(scale::Sample));
    if (failQueueCreate) return nullptr;
    capacity = count;
    static std::deque<scale::Sample> slot;
    return &slot;
}
inline void xQueueReset(QueueHandle_t queue) { queue->clear(); }
inline bool xQueueSend(QueueHandle_t queue, const scale::Sample *sample, int timeout)
{
    assert(timeout == 0);
    if (queue->size() == capacity) return false;
    queue->push_back(*sample);
    return true;
}
inline bool xQueueReceive(QueueHandle_t queue, scale::Sample *sample, int timeout)
{
    assert(timeout == 0);
    if (queue->empty())
        return false;
    *sample = queue->front();
    queue->pop_front();
    return true;
}
