#pragma once

#include <Arduino.h>
#include "Preferences.h"

struct nvs_stats_t
{
    size_t used_entries;
    size_t free_entries;
    size_t total_entries;
};
inline int nvs_get_stats(const char *, nvs_stats_t *stats)
{
    if (testFailOpen)
        return -1;
    *stats = {91, 401, 630};
    return ESP_OK;
}
