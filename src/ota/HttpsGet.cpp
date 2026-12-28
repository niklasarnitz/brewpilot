#include "ota/HttpsGet.h"

#include <Arduino.h>
#include <algorithm>
#include <esp_http_client.h>
#include <esp_transport.h>
#include <strings.h>
#include <utility>

namespace
{
// IDF 5.5 can make many transport reads inside a single fetch_headers or read.
// Only limit reads on this worker, never MQTT or another task's TLS session.
thread_local const uint32_t *readDeadline = nullptr;
}

extern "C" int __real_esp_transport_read(esp_transport_handle_t, char *, int, int);
extern "C" int __wrap_esp_transport_read(esp_transport_handle_t transport, char *buffer, int length, int timeout)
{
    if (!readDeadline)
        return __real_esp_transport_read(transport, buffer, length, timeout);
    // Nonblocking TLS reports WANT_READ as a timeout for a partial record.
    for (;;)
    {
        const int32_t remaining = int32_t(*readDeadline - millis());
        if (remaining <= 0)
            return ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT;
        const int bytes = __real_esp_transport_read(transport, buffer, length, remaining);
        if (bytes != ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT)
            return bytes;
    }
}

namespace ota
{
namespace
{
// releases/latest/download redirects to the tag, then to the signed storage URL.
constexpr unsigned maxRedirects = 2;
constexpr size_t maxLocation = 4096;

esp_err_t captureLocation(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key, "Location"))
        *static_cast<std::string *>(event->user_data) = event->header_value;
    return ESP_OK;
}
} // namespace

void HttpsGet::Cleanup::operator()(esp_http_client *client) const { esp_http_client_cleanup(client); }

HttpsGet::HttpsGet(std::string url, AttachTrust trust) : url(std::move(url)), trust(trust) {}

Result HttpsGet::request()
{
    esp_http_client_config_t config{};
    config.url = url.c_str();
    config.crt_bundle_attach = trust;
    config.timeout_ms = stallTimeoutMs;
    config.is_async = true;
    config.buffer_size_tx = int(std::max<size_t>(1024, url.size() + 512));
    config.disable_auto_redirect = true;
    config.event_handler = captureLocation;
    config.user_data = &location;
    location.clear();
    client.reset(); // Free the previous TLS session first.
    client.reset(esp_http_client_init(&config));
    if (!client || esp_http_client_set_header(client.get(), "User-Agent", "BrewPilot") != ESP_OK)
        return Result::Disconnected;
    const uint32_t deadline = startedAt + limitMs;
    for (;;)
    {
        const int32_t remaining = int32_t(deadline - millis());
        if (remaining <= 0)
            return Result::Timeout;
        esp_http_client_set_timeout_ms(client.get(), remaining);
        const auto result = esp_http_client_open(client.get(), 0);
        if (result == ESP_OK) break;
        // The SDK reports an unfinished asynchronous connection as EAGAIN, not CONNECTING.
        if (result != ESP_ERR_HTTP_EAGAIN) return Result::Disconnected;
        vTaskDelay(1);
    }
    readDeadline = &deadline;
    contentLength = esp_http_client_fetch_headers(client.get());
    readDeadline = nullptr;
    return contentLength < 0 ? failure(contentLength) : Result::None;
}

Result HttpsGet::open() { return open(millis()); }

Result HttpsGet::open(uint32_t start, uint32_t limit)
{
    startedAt = start;
    limitMs = limit;
    for (unsigned redirects = 0;; ++redirects)
    {
        const auto result = request();
        if (uint32_t(millis() - start) >= limitMs)
            return Result::Timeout;
        if (result != Result::None)
            return result;
        const auto status = esp_http_client_get_status_code(client.get());
        if (status == 200)
            return Result::None;
        if ((status != 302 && status != 307) || redirects == maxRedirects || location.size() > maxLocation ||
            location.compare(0, 8, "https://") != 0)
            return Result::BadRequest;
        url.swap(location);
    }
}

int64_t HttpsGet::length() const { return contentLength; }

int HttpsGet::read(char *buffer, size_t size) { return read(buffer, size, millis()); }

int HttpsGet::read(char *buffer, size_t size, uint32_t progressedAt)
{
    const int32_t remaining = int32_t(startedAt + downloadTimeoutMs - progressedAt);
    const uint32_t deadline = progressedAt + std::min<int32_t>(limitMs, remaining);
    readDeadline = &deadline;
    const int bytes = esp_http_client_read(client.get(), buffer, int(size));
    readDeadline = nullptr;
    return bytes;
}

bool HttpsGet::complete() const { return esp_http_client_is_complete_data_received(client.get()); }

Result HttpsGet::failure(int64_t code)
{
    return code == -ESP_ERR_HTTP_EAGAIN ? Result::Timeout : Result::Disconnected;
}
} // namespace ota
