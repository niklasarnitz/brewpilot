#pragma once

#include <cstdint>

#ifdef TEST_OTA_MACHINE_LOOP
#include <Arduino.h>
#else
using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
#endif
constexpr esp_err_t ESP_FAIL = -1;
constexpr esp_err_t ESP_ERR_NOT_SUPPORTED = 0x106;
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
inline bool haveUpdateSlot = true;
inline esp_ota_img_states_t imageState = ESP_OTA_IMG_VALID;
inline esp_err_t readImageState = ESP_OK;
inline esp_err_t markImageValid = ESP_OK;
inline int stateReads = 0;
inline int confirmations = 0;
} // namespace fake

inline const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *)
{
    static const esp_partition_t slot{0x1E0000}; // min_spiffs.csv
    return fake::haveUpdateSlot ? &slot : nullptr;
}

inline const esp_partition_t *esp_ota_get_running_partition()
{
    static const esp_partition_t running{0x1E0000};
    return &running;
}

inline esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *state)
{
    ++fake::stateReads;
    if (fake::readImageState == ESP_OK)
        *state = fake::imageState;
    return fake::readImageState;
}

inline esp_err_t esp_ota_mark_app_valid_cancel_rollback()
{
    ++fake::confirmations;
    if (fake::markImageValid == ESP_OK)
        fake::imageState = ESP_OTA_IMG_VALID;
    return fake::markImageValid;
}
