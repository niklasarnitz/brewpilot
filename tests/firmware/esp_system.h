#pragma once

#include <Arduino.h>

enum esp_reset_reason_t
{
    ESP_RST_POWERON = 1, ESP_RST_SW = 3, ESP_RST_PANIC, ESP_RST_INT_WDT,
    ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_BROWNOUT = 9, ESP_RST_PWR_GLITCH = 14, ESP_RST_CPU_LOCKUP
};
inline esp_reset_reason_t testResetReason = ESP_RST_POWERON;
inline esp_reset_reason_t esp_reset_reason() { return testResetReason; }
inline uint32_t esp_get_free_heap_size() { return 43800; }
inline uint32_t esp_get_minimum_free_heap_size() { return 32100; }
