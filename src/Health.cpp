#include "Health.h"

#include "config/BuildIdentity.h"
#include "config/SelectedMachine.h"
#include "state/StateHandler.h"
#include "storage/Diagnostics.h"
#include <Arduino.h>
#include <algorithm>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <nvs.h>

namespace diagnostics
{
namespace
{
uint32_t loopWork = 0;
uint32_t maxLoopWork = 0;
}

void recordLoopWork(uint32_t microseconds)
{
    loopWork = microseconds;
    maxLoopWork = std::max(maxLoopWork, microseconds);
}

Health health(StateHandler &machine)
{
    wifi_ap_record_t accessPoint{};
    const int16_t rssi = esp_wifi_sta_get_ap_info(&accessPoint) == ESP_OK ? accessPoint.rssi : 0;
    static nvs_stats_t storage{};
    static bool statsAvailable = false;
    static uint32_t sampledAt = millis() - 60000;
    const auto now = millis();
    if (machine.idle() && now - sampledAt >= 60000)
    {
        statsAvailable = nvs_get_stats(nullptr, &storage) == ESP_OK;
        sampledAt = now;
    }
    Health snapshot{build::version, BREWPILOT_PCB_REV, build::machine,
                    uint32_t(esp_timer_get_time() / 1000000), journal.entries().boot,
                    esp_get_free_heap_size(), esp_get_minimum_free_heap_size(), esp_reset_reason(),
                    loopWork, maxLoopWork, rssi, statsAvailable, storage.used_entries,
                    storage.free_entries, storage.total_entries, machine.probe(), {}};
    if constexpr (FLOWMETERS_ACTIVE)
        snapshot.flow[0] = machine.flowMeter(1).sample();
    if constexpr (FLOWMETERS_ACTIVE && GROUP_TWO_ACTIVE)
        snapshot.flow[1] = machine.flowMeter(2).sample();
    return snapshot;
}
} // namespace diagnostics
