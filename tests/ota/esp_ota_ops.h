#pragma once

#include <cstdint>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr esp_err_t ESP_ERR_NOT_FOUND = 0x105;

struct esp_partition_t
{
    uint32_t size;
};

enum esp_ota_img_states_t
{
    ESP_OTA_IMG_VALID,
    ESP_OTA_IMG_PENDING_VERIFY,
};

namespace fake
{
inline esp_ota_img_states_t imageState = ESP_OTA_IMG_VALID;
inline int confirmations = 0;
} // namespace fake

inline const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *)
{
    static const esp_partition_t slot{0x1E0000}; // min_spiffs.csv
    return &slot;
}

inline const esp_partition_t *esp_ota_get_running_partition() { return esp_ota_get_next_update_partition(nullptr); }

inline esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *state)
{
    *state = fake::imageState;
    return ESP_OK;
}

inline esp_err_t esp_ota_mark_app_valid_cancel_rollback()
{
    ++fake::confirmations;
    fake::imageState = ESP_OTA_IMG_VALID;
    return ESP_OK;
}
