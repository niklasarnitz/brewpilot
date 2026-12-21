#pragma once

#include <Arduino.h>

struct wifi_ap_record_t { int8_t rssi; };
inline int8_t testRssi;
inline int esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap)
{
    ap->rssi = testRssi;
    return testRssi ? ESP_OK : -1;
}
