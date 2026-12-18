#pragma once

#include <Arduino.h>
#include <cassert>
#include <string>
#include "network/Command.h"
#include "network/Settings.h"

constexpr int WIFI_OFF = 0;
struct FakeWiFi
{
    unsigned starts = 0;
    std::string ssid;
    void persistent(bool) const {}
    void mode(int mode) { assert(mode == WIFI_OFF); ssid.clear(); }
    void begin(const char *name, const char *) { ++starts; ssid = name; }
    bool isConnected() const { return !ssid.empty(); }
};
inline FakeWiFi WiFi;

using QueueHandle_t = const size_t *;
constexpr int pdPASS = 1;
constexpr TickType_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
inline QueueHandle_t xQueueCreate(int, size_t size)
{
    static constexpr size_t settings = sizeof(network::Settings), transfer = sizeof(network::Transfer);
    return size == settings ? &settings : &transfer;
}
inline void (*networkTask)(void *);
inline int xTaskCreatePinnedToCore(void (*task)(void *), const char *, int, void *, int, void *, int)
{
    networkTask = task;
    return pdPASS;
}

bool xQueueReceive(QueueHandle_t, network::Settings *, TickType_t);
void xQueueOverwrite(QueueHandle_t, const network::Settings *);
inline bool xQueueReceive(QueueHandle_t, network::Transfer *, TickType_t) { return false; }
inline bool xQueueSend(QueueHandle_t, const network::Transfer *, TickType_t) { return false; }
inline bool xQueueReceive(QueueHandle_t, network::Command *, TickType_t) { return false; }
inline bool xQueueSend(QueueHandle_t, const network::Command *, TickType_t) { return false; }
inline void xQueueReset(QueueHandle_t) {}
inline void configTime(long, int, const char *, const char *) {}
