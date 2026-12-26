#pragma once

#include <esp_ota_ops.h>

enum esp_bt_mode_t { ESP_BT_MODE_BTDM = 3 };
namespace fake
{
inline bool bluetoothReleased;
inline bool bluetoothReleaseFails;
}
inline esp_err_t esp_bt_controller_mem_release(esp_bt_mode_t mode)
{
    fake::bluetoothReleased = mode == ESP_BT_MODE_BTDM && !fake::bluetoothReleaseFails;
    return fake::bluetoothReleased ? ESP_OK : ESP_FAIL;
}
