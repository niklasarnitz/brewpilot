#pragma once

#include "esp_http_server.h"

struct mdns_txt_item_t { const char *key, *value; };
esp_err_t mdns_init();
void mdns_free();
esp_err_t mdns_hostname_set(const char *);
esp_err_t mdns_service_add(const char *, const char *, const char *, uint16_t, mdns_txt_item_t *, size_t);
