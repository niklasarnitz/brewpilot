#pragma once

#include "esp_crt_bundle.h"
#include <cstdint>
#include <functional>

struct esp_http_client_config_t
{
    const char *url;
    int timeout_ms;
    esp_err_t (*crt_bundle_attach)(void *);
    int buffer_size_tx;
    bool disable_auto_redirect;
    bool is_async;
    esp_err_t (*event_handler)(struct esp_http_client_event_t *);
    void *user_data;
};

constexpr int HTTP_EVENT_ON_HEADER = 1;
struct esp_http_client_event_t
{
    int event_id;
    const char *header_key;
    const char *header_value;
    void *user_data;
};

struct esp_http_client {};
using esp_http_client_handle_t = esp_http_client *;
constexpr int ESP_ERR_HTTP_EAGAIN = 0x7007;
constexpr int ESP_ERR_HTTP_CONNECTING = 0x7002;

namespace fake
{
inline esp_http_client_config_t httpConfig{};
inline int httpClients = 0, httpOpens = 0, httpCleanups = 0;
inline int httpTimeout = 0;
inline bool httpInitFails = false;
inline esp_err_t httpOpenResult = ESP_OK;
inline esp_err_t httpHeaderResult = ESP_OK;
inline int64_t httpLength = 0;
inline int httpStatus = 200;
inline std::function<int(char *, int)> httpRead;
inline std::function<void()> httpCleanup;
inline std::function<void()> httpHeaders;
inline std::function<bool()> httpComplete;
} // namespace fake

inline esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config)
{
    fake::httpConfig = *config;
    ++fake::httpClients;
    return fake::httpInitFails ? nullptr : new esp_http_client;
}

inline esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t, int timeout)
{
    fake::httpTimeout = timeout;
    return ESP_OK;
}

inline esp_err_t esp_http_client_open(esp_http_client_handle_t, int)
{
    ++fake::httpOpens;
    return fake::httpOpenResult;
}

inline int64_t esp_http_client_fetch_headers(esp_http_client_handle_t)
{
    if (fake::httpHeaders)
        fake::httpHeaders();
    return fake::httpLength;
}
inline int esp_http_client_get_status_code(esp_http_client_handle_t) { return fake::httpStatus; }
inline int esp_http_client_read(esp_http_client_handle_t, char *buffer, int size) { return fake::httpRead(buffer, size); }
inline bool esp_http_client_is_complete_data_received(esp_http_client_handle_t) { return fake::httpComplete(); }
inline esp_err_t esp_http_client_set_header(esp_http_client_handle_t, const char *, const char *) { return fake::httpHeaderResult; }

inline esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client)
{
    delete client;
    ++fake::httpCleanups;
    if (fake::httpCleanup)
        fake::httpCleanup();
    return ESP_OK;
}
