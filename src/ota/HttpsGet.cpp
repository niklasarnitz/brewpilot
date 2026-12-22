#include "ota/HttpsGet.h"

#include <algorithm>
#include <esp_http_client.h>
#include <strings.h>
#include <utility>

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
    config.buffer_size_tx = int(std::max<size_t>(1024, url.size() + 512));
    config.disable_auto_redirect = true;
    config.event_handler = captureLocation;
    config.user_data = &location;
    location.clear();
    client.reset(); // Free the previous TLS session first.
    client.reset(esp_http_client_init(&config));
    if (!client || esp_http_client_set_header(client.get(), "User-Agent", "BrewPilot") != ESP_OK ||
        esp_http_client_open(client.get(), 0) != ESP_OK)
        return Result::Disconnected;
    contentLength = esp_http_client_fetch_headers(client.get());
    return contentLength < 0 ? failure(contentLength) : Result::None;
}

Result HttpsGet::open()
{
    for (unsigned redirects = 0;; ++redirects)
    {
        if (const auto result = request(); result != Result::None)
            return result;
        const auto status = esp_http_client_get_status_code(client.get());
        if (status == 200)
            return Result::None;
        if ((status != 302 && status != 307) || redirects == maxRedirects || location.size() > maxLocation ||
            location.compare(0, 8, "https://") != 0)
            return Result::BadRequest;
        url = std::move(location);
    }
}

int64_t HttpsGet::length() const { return contentLength; }

int HttpsGet::read(char *buffer, size_t size) { return esp_http_client_read(client.get(), buffer, int(size)); }

bool HttpsGet::complete() const { return esp_http_client_is_complete_data_received(client.get()); }

Result HttpsGet::failure(int64_t code)
{
    return code == -ESP_ERR_HTTP_EAGAIN ? Result::Timeout : Result::Disconnected;
}
} // namespace ota
