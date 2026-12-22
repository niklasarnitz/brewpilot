#include "Health.h"

#include "Log.h"
#include "config/BuildIdentity.h"
#include "config/SelectedMachine.h"
#include "network/Lan.h"
#include "network/Network.h"
#include "state/StateHandler.h"
#include "storage/Diagnostics.h"
#include <Arduino.h>
#include <algorithm>
#include <esp_system.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_task_wdt.h>
#endif
#include <esp_timer.h>
#include <esp_wifi.h>
#include <nvs.h>

#if defined(ARDUINO_ARCH_ESP32) && !defined(BREWPILOT_FIRMWARE_VERSION)
#include <BrewPilotFirmwareVersion.h>
const char build::version[] = BREWPILOT_FIRMWARE_VERSION;
#endif

namespace diagnostics
{
namespace
{
uint32_t loopWork = 0;
uint32_t maxLoopWork = 0;
}

bool begin(PreferenceHelper &store)
{
    watchClock();
    journal.begin(store, esp_reset_reason(), build::version);

    // Arduino's void helper can silently leave loopTask unsubscribed.
    enableLoopWDT();
    const auto status = esp_task_wdt_status(nullptr);
    if (status == ESP_OK)
        return true;
    journal.record(Code::WatchdogUnavailable, 0, status);
    appLog("BOOT", "Loop watchdog unavailable (%d); machine disabled", status);
    return false;
}

void journalConditions(const telemetry::Snapshot &snapshot, int rawProbe)
{
    journal.condition(Code::SettingsUnreadable, uint8_t(Setting::Network), network::settingsUnreadable());
    journal.condition(Code::SettingsUnreadable, uint8_t(Setting::LanIdentity), lan::identityCorrupt());
    journal.condition(Code::BoilerFill, 0, snapshot.boilerFillWarning, rawProbe);
    if constexpr (FLOWMETERS_ACTIVE)
        journal.condition(Code::NoFlow, 1, snapshot.one.noFlow, snapshot.one.current);
    if constexpr (FLOWMETERS_ACTIVE && GROUP_TWO_ACTIVE)
        journal.condition(Code::NoFlow, 2, snapshot.two.noFlow, snapshot.two.current);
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
