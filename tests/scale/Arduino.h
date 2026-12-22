#pragma once

#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <semaphore>
#include <thread>
#include <deque>
#include "domain/Scale.h"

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
#endif
struct Task
{
    std::thread thread;
    std::binary_semaphore paused{0}, resume{0};
    bool stopping = false;
};
inline std::array<Task, 2> workers;
inline unsigned taskCount = 0;
inline thread_local Task *worker = nullptr;
inline bool stallClock = false;
struct TaskExit {};

inline void block()
{
    worker->paused.release();
    worker->resume.acquire();
    if (worker->stopping)
        throw TaskExit{};
}

inline void step(unsigned index = 0)
{
    auto &task = workers.at(index);
    task.resume.release();
    task.paused.acquire();
}

inline void stop()
{
    for (unsigned i = 0; i < taskCount; ++i)
    {
        auto &task = workers[i];
        task.stopping = true;
        task.resume.release();
        task.thread.join();
    }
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
inline constexpr int pdPASS = 1;
inline bool failTaskCreate = false;
inline int xTaskCreatePinnedToCore(void (*task)(void *), const char *, int, void *arg, int, void *, int)
{
    if (failTaskCreate) return 0;
    auto &state = fake::workers.at(fake::taskCount++);
    state.thread = std::thread([=, &state] {
        fake::worker = &state;
        try { task(arg); }
        catch (fake::TaskExit &) {}
        assert(state.stopping);
    });
    state.paused.acquire();
    return 1;
}

using QueueHandle_t = std::deque<scale::Sample> *;
inline size_t capacity;
inline bool failQueueCreate = false;
inline unsigned deletedQueues = 0;
inline QueueHandle_t xQueueCreate(size_t count, size_t size)
{
    assert(count > 1 && size == sizeof(scale::Sample));
    if (failQueueCreate) return nullptr;
    capacity = count;
    static std::array<std::deque<scale::Sample>, 2> queues;
    return &queues.at(fake::taskCount);
}
inline void xQueueReset(QueueHandle_t queue) { queue->clear(); }
inline void vQueueDelete(QueueHandle_t queue) { queue->clear(); ++deletedQueues; }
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
