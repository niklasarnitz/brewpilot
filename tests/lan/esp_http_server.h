#pragma once

#include <Arduino.h>
#include <cstddef>
#include <cstdint>
#include <utility>

constexpr esp_err_t ESP_FAIL = -1;
constexpr esp_err_t ESP_ERR_INVALID_STATE = 0x103;
using httpd_handle_t = void *;
using httpd_req_t = struct httpd_req;
enum httpd_err_code_t { HTTPD_401_UNAUTHORIZED, HTTPD_404_NOT_FOUND, HTTPD_405_METHOD_NOT_ALLOWED,
                       HTTPD_400_BAD_REQUEST, HTTPD_408_REQ_TIMEOUT, HTTPD_413_CONTENT_TOO_LARGE };
struct httpd_req
{
    explicit httpd_req(std::string authorization, std::vector<uint8_t> data = {}) :
        auth(std::move(authorization)), body(std::move(data)), content_len(body.size()) {}

    std::string auth;
    std::string statusVersion;
    std::vector<uint8_t> body;
    size_t content_len;
    size_t offset = 0;
    std::vector<uint8_t> reply;
    bool binary = false;
    bool noStore = false;
    bool challenge = false;
    int statusCode = 200;
    httpd_err_code_t result = HTTPD_405_METHOD_NOT_ALLOWED;
};
using httpd_err_handler_func_t = esp_err_t (*)(httpd_req_t *, httpd_err_code_t);
enum httpd_method_t { HTTP_GET, HTTP_POST };
struct httpd_uri_t
{
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *);
};

esp_err_t httpd_register_err_handler(httpd_handle_t, httpd_err_code_t, httpd_err_handler_func_t);
esp_err_t httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t *);
size_t httpd_req_get_hdr_value_len(httpd_req_t *, const char *);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *, const char *, char *, size_t);
int httpd_req_recv(httpd_req_t *, char *, size_t);
esp_err_t httpd_resp_set_hdr(httpd_req_t *, const char *, const char *);
esp_err_t httpd_resp_set_type(httpd_req_t *, const char *);
esp_err_t httpd_resp_set_status(httpd_req_t *, const char *);
esp_err_t httpd_resp_send(httpd_req_t *, const char *, size_t);
esp_err_t httpd_resp_send_err(httpd_req_t *, httpd_err_code_t, const char *);

inline uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
inline uint32_t xTaskGetTickCount() { return millis(); }
inline void vTaskDelay(uint32_t ticks) { delay(ticks); }
