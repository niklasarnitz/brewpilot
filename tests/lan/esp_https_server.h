#pragma once

#include "esp_http_server.h"

enum { HTTPD_SSL_TRANSPORT_SECURE, HTTPD_SSL_TRANSPORT_INSECURE };
struct httpd_ssl_config_t
{
    struct { int core_id, max_open_sockets, recv_wait_timeout, send_wait_timeout; } httpd;
    int transport_mode;
    uint16_t port_secure;
    unsigned tls_handshake_timeout_ms;
    const uint8_t *servercert, *prvtkey_pem;
    size_t servercert_len, prvtkey_len;
};
#define HTTPD_SSL_CONFIG_DEFAULT() httpd_ssl_config_t{}

esp_err_t httpd_ssl_start(httpd_handle_t *, httpd_ssl_config_t *);
esp_err_t httpd_ssl_stop(httpd_handle_t);
