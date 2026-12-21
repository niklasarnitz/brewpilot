#pragma once

#include <algorithm>
#include <cstdint>

constexpr int ESP_OK = 0;
namespace fake { inline bool failMac = false; }

inline int esp_efuse_mac_get_default(uint8_t *out)
{
    constexpr uint8_t mac[] = {0x12, 0xA0, 0x04, 0xBC, 0x00, 0xFE};
    if (fake::failMac)
        return -1;
    std::copy_n(mac, sizeof(mac), out);
    return ESP_OK;
}
