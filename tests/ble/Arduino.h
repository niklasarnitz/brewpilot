#pragma once

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

using TickType_t = uint32_t;
constexpr TickType_t portMAX_DELAY = UINT32_MAX;
constexpr int pdTRUE = 1;
constexpr int pdPASS = 1;
constexpr TickType_t pdMS_TO_TICKS(TickType_t ms) { return ms; }

namespace fake
{
// The BLE task runs synchronously. Machine-loop and NimBLE host actions run while
// it blocks in a queue or delay. No wall clock or operating system threads.
struct StopTask {};
struct Event { uint64_t at; std::function<void()> action; };
inline std::deque<Event> events;
inline uint64_t now = 0;
inline TickType_t tickOrigin = 0;

inline void at(uint64_t time, std::function<void()> action)
{
    assert(time >= now && (events.empty() || time >= events.back().at));
    events.push_back({time, std::move(action)});
}

inline void nextEvent()
{
    auto event = std::move(events.front());
    events.pop_front();
    now = event.at;
    event.action();
}

struct Queue
{
    size_t capacity;
    size_t itemSize;
    std::deque<std::vector<uint8_t>> items;
};
inline std::vector<std::unique_ptr<Queue>> queues;
inline unsigned allocations = 0;
inline unsigned failAllocation = 0;
inline unsigned taskCreates = 0;
inline bool failTask = false;
inline bool taskDeleted = false;
inline bool failNextPeek = false;
inline void (*task)(void *) = nullptr;
}

using QueueHandle_t = fake::Queue *;
inline QueueHandle_t xQueueCreate(size_t count, size_t size)
{
    if (++fake::allocations == fake::failAllocation)
        return nullptr;
    const auto &queue = fake::queues.emplace_back(new fake::Queue{count, size, {}});
    return queue.get();
}

inline void vQueueDelete(QueueHandle_t queue)
{
    const auto owned = std::find_if(fake::queues.begin(), fake::queues.end(),
                                    [queue](const auto &entry) { return entry.get() == queue; });
    assert(owned != fake::queues.end());
    fake::queues.erase(owned);
}

inline int xQueueSend(QueueHandle_t queue, const void *data, TickType_t wait)
{
    assert(queue && wait == 0);
    if (queue->items.size() == queue->capacity)
        return 0;
    const auto *bytes = static_cast<const uint8_t *>(data);
    queue->items.emplace_back(bytes, bytes + queue->itemSize);
    return pdTRUE;
}

inline int xQueueReset(QueueHandle_t queue)
{
    assert(queue);
    queue->items.clear();
    return pdPASS;
}

inline int xQueueOverwrite(QueueHandle_t queue, const void *data)
{
    assert(queue && queue->capacity == 1);
    xQueueReset(queue);
    return xQueueSend(queue, data, 0);
}

inline int xQueuePeek(QueueHandle_t queue, void *data, TickType_t wait)
{
    assert(queue);
    if (std::exchange(fake::failNextPeek, false))
    {
        assert(wait == 0 && !queue->items.empty());
        return 0;
    }
    const uint64_t deadline = wait == portMAX_DELAY ? UINT64_MAX : fake::now + wait;
    while (queue->items.empty() && wait && !fake::events.empty() && fake::events.front().at <= deadline)
        fake::nextEvent();
    if (queue->items.empty())
    {
        assert(wait != portMAX_DELAY && "BLE task blocked with no scheduled publisher");
        fake::now = deadline;
        return 0;
    }
    std::memcpy(data, queue->items.front().data(), queue->itemSize);
    return pdTRUE;
}

inline int xQueueReceive(QueueHandle_t queue, void *data, TickType_t wait)
{
    if (xQueuePeek(queue, data, wait) != pdTRUE)
        return 0;
    queue->items.pop_front();
    return pdTRUE;
}

inline int xTaskCreatePinnedToCore(void (*task)(void *), const char *, unsigned, void *arg, unsigned,
                                   void *, int)
{
    assert(!arg);
    ++fake::taskCreates;
    if (fake::failTask)
        return 0;
    fake::task = task;
    return pdPASS;
}

inline void vTaskDelete(void *task)
{
    assert(!task);
    fake::taskDeleted = true;
    throw fake::StopTask{};
}

inline TickType_t xTaskGetTickCount() { return fake::tickOrigin + TickType_t(fake::now); }
inline void vTaskDelay(TickType_t ticks)
{
    const uint64_t until = fake::now + ticks;
    while (!fake::events.empty() && fake::events.front().at <= until)
        fake::nextEvent();
    fake::now = until;
}
