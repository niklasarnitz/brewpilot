#pragma once

#include <cstdint>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr int MBEDTLS_ERR_X509_CERT_VERIFY_FAILED = -1;
struct mbedtls_x509_time { int year, mon, day, hour, min, sec; };
struct mbedtls_x509_crt { mbedtls_x509_time valid_from, valid_to; };
struct mbedtls_ssl_config
{
    int (*verify)(void *, mbedtls_x509_crt *, int, uint32_t *) = nullptr;
    void *context = nullptr;
};
inline bool bundleAvailable = true;
inline bool issuerTrusted = true;
inline esp_err_t esp_crt_bundle_attach(void *) { return bundleAvailable ? ESP_OK : -1; }
inline void mbedtls_ssl_conf_verify(mbedtls_ssl_config *config, decltype(config->verify) verify, void *context)
{
    config->verify = verify;
    config->context = context;
}
extern "C" int esp_crt_verify_callback(void *, mbedtls_x509_crt *, int, uint32_t *);
inline int esp_crt_verify_callback(void *, mbedtls_x509_crt *, int, uint32_t *)
{
    return issuerTrusted ? ESP_OK : MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
}
