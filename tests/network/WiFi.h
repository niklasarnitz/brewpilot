#pragma once

#include <Arduino.h>
#include <cassert>
#include <deque>
#include <set>
#include <string>
#include "network/Command.h"
#include "network/Maintenance.h"
#include "network/Settings.h"

constexpr int WIFI_OFF = 0;
enum arduino_event_id_t { ARDUINO_EVENT_WIFI_STA_DISCONNECTED };
struct FakeWiFi
{
    unsigned starts = 0;
    bool available = true;
    std::string ssid;
    void (*event)(arduino_event_id_t) = nullptr;
    void onEvent(void (*callback)(arduino_event_id_t), arduino_event_id_t type)
    {
        assert(type == ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
        event = callback;
    }
    void persistent(bool) const {}
    void mode(int mode) { assert(mode == WIFI_OFF); ssid.clear(); }
    void begin(const char *name, const char *) { ++starts; ssid = name; }
    bool isConnected() const { return available && !ssid.empty(); }
};
inline FakeWiFi WiFi;

using QueueHandle_t = const size_t *;
constexpr int pdPASS = 1;
constexpr TickType_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
inline size_t commandSize, capacity;
enum class QueueAllocation { None, Settings, Transfer, Commands, Maintenance };
inline QueueAllocation failQueue;
inline constexpr size_t maintenanceSize = sizeof(homeAssistant::Maintenance);
inline std::set<QueueHandle_t> allocatedQueues;
inline QueueHandle_t xQueueCreate(int count, size_t size)
{
    static constexpr size_t settings = sizeof(network::Settings), transfer = sizeof(network::Transfer);
    auto kind = QueueAllocation::Commands;
    if (size == settings)
        kind = QueueAllocation::Settings;
    else if (size == transfer)
        kind = QueueAllocation::Transfer;
    else if (size == maintenanceSize)
        kind = QueueAllocation::Maintenance;
    if (failQueue == kind)
        return nullptr;
    if (kind == QueueAllocation::Commands)
    {
        commandSize = size;
        capacity = count;
    }
    auto queue = size == settings ? &settings : size == transfer ? &transfer :
                 size == maintenanceSize ? &maintenanceSize : &commandSize;
    allocatedQueues.insert(queue);
    return queue;
}
inline void vQueueDelete(QueueHandle_t queue) { assert(allocatedQueues.erase(queue) == 1); }
inline void (*networkTask)(void *);
inline bool failNetworkTask;
inline int xTaskCreatePinnedToCore(void (*task)(void *), const char *, int, void *, int, void *, int)
{
    if (failNetworkTask)
        return 0;
    networkTask = task;
    return pdPASS;
}

bool xQueueReceive(QueueHandle_t, network::Settings *, TickType_t);
void xQueueOverwrite(QueueHandle_t, const network::Settings *);
inline std::optional<homeAssistant::Maintenance> maintenanceSample;
inline void xQueueOverwrite(QueueHandle_t queue, const homeAssistant::Maintenance *snapshot)
{
    assert(queue == &maintenanceSize && allocatedQueues.count(queue));
    maintenanceSample = *snapshot;
}
inline bool xQueueReceive(QueueHandle_t queue, homeAssistant::Maintenance *out, TickType_t wait)
{
    assert(queue == &maintenanceSize && !wait);
    if (!maintenanceSample)
        return false;
    *out = *maintenanceSample;
    maintenanceSample.reset();
    return true;
}
inline network::Transfer request;
inline bool xQueueReceive(QueueHandle_t, network::Transfer *out, TickType_t)
{
    *out = request;
    request = {};
    return out->id != 0;
}
inline bool xQueueSend(QueueHandle_t, const network::Transfer *in, TickType_t)
{
    if (request.id)
        return false;
    request = *in;
    return true;
}
inline std::deque<std::string> pending;
inline void (*beforeSend)();
inline bool xQueueReceive(QueueHandle_t queue, void *out, TickType_t wait)
{
    assert(queue == &commandSize && !wait);
    if (pending.empty())
        return false;
    memcpy(out, pending.front().data(), *queue);
    pending.pop_front();
    return true;
}
inline bool xQueueSend(QueueHandle_t queue, const void *in, TickType_t wait)
{
    assert(queue == &commandSize && !wait);
    if (beforeSend)
        beforeSend();
    if (pending.size() == capacity)
        return false;
    pending.emplace_back(static_cast<const char *>(in), *queue);
    return true;
}
inline void xQueueReset(QueueHandle_t) { pending.clear(); }
inline void configTime(long, int, const char *, const char *) {}
