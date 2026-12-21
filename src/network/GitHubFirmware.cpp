#include "network/GitHubFirmware.h"

#include <algorithm>
#include <cJSON.h>
#include <cmath>
#include <esp_http_client.h>
#include <esp_timer.h>
#include <memory>
#include <strings.h>
#include <utility>

namespace firmware_releases
{
namespace
{
constexpr auto api = "https://api.github.com/repos/niklasarnitz/brewpilot/releases?per_page=4&page=";
constexpr auto assets = "https://github.com/niklasarnitz/brewpilot/releases/download/";
constexpr unsigned maxPages = 40;
constexpr size_t maxPageBytes = 32 * 1024;
constexpr size_t maxLocationBytes = 4096;
constexpr int requestTimeoutMs = 3000;
constexpr int64_t responseTimeoutUs = 15000000;
constexpr int64_t scanTimeoutUs = 30000000;

using Client = std::unique_ptr<std::remove_pointer_t<esp_http_client_handle_t>, decltype(&esp_http_client_cleanup)>;
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

esp_err_t header(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key, "Location"))
    {
        auto &location = *static_cast<std::string *>(event->user_data);
        const std::string_view value(event->header_value);
        location = value.size() <= maxLocationBytes ? value : std::string_view{};
    }
    return ESP_OK;
}

Client open(const std::string &url, AttachTrust trust, std::string &location)
{
    esp_http_client_config_t config{};
    config.url = url.c_str();
    config.crt_bundle_attach = trust;
    config.timeout_ms = requestTimeoutMs;
    config.buffer_size_tx = int(std::max<size_t>(1024, url.size() + 512));
    config.disable_auto_redirect = true;
    config.event_handler = header;
    config.user_data = &location;
    Client client(esp_http_client_init(&config), esp_http_client_cleanup);
    if (client && esp_http_client_set_header(client.get(), "User-Agent", "BrewPilot") == ESP_OK &&
        esp_http_client_open(client.get(), 0) == ESP_OK)
        return client;
    return Client(nullptr, esp_http_client_cleanup);
}

std::optional<std::string> readBody(esp_http_client_handle_t client, int64_t length, size_t limit)
{
    if (length < 0 || uint64_t(length) > limit || esp_http_client_get_status_code(client) != 200)
        return std::nullopt;
    std::string body;
    body.reserve(size_t(length));
    const auto started = esp_timer_get_time();
    char buffer[768];
    // Fetching headers can already receive the entire body and leave it in the read buffer.
    while (esp_timer_get_time() - started < responseTimeoutUs)
    {
        const auto count = esp_http_client_read(client, buffer, sizeof(buffer));
        if (count < 0 || size_t(count) > limit - body.size())
            return std::nullopt;
        if (count == 0)
        {
            if (esp_http_client_is_complete_data_received(client))
                return body;
            break;
        }
        body.append(buffer, size_t(count));
    }
    return std::nullopt;
}

const cJSON *get(const cJSON *object, const char *key) { return cJSON_GetObjectItemCaseSensitive(object, key); }

std::string_view text(const cJSON *value)
{
    return cJSON_IsString(value) ? std::string_view(value->valuestring) : std::string_view{};
}

void consider(Selector &selector, const cJSON *candidate)
{
    const auto *draft = get(candidate, "draft");
    const auto *prerelease = get(candidate, "prerelease");
    const auto *files = get(candidate, "assets");
    if (!cJSON_IsFalse(draft) || !cJSON_IsFalse(prerelease) || !cJSON_IsArray(files))
        return;
    Release release{text(get(candidate, "tag_name")), false, false, text(get(candidate, "body")), {}};
    for (const cJSON *file = files->child; file; file = file->next)
    {
        const auto *size = get(file, "size");
        if (!cJSON_IsNumber(size))
            continue;
        const double bytes = size->valuedouble;
        if (bytes >= 1 && bytes <= UINT32_MAX && std::trunc(bytes) == bytes && text(get(file, "state")) == "uploaded")
            release.assets.push_back({text(get(file, "name")), uint32_t(bytes), true});
    }
    selector.consider(release);
}

std::optional<std::string> page(unsigned number, AttachTrust trust)
{
    const auto url = std::string(api) + std::to_string(number);
    std::string unusedLocation;
    const auto client = open(url, trust, unusedLocation);
    if (!client)
        return std::nullopt;
    return readBody(client.get(), esp_http_client_fetch_headers(client.get()), maxPageBytes);
}

bool assetLocation(std::string_view url)
{
    constexpr std::string_view hosts[] = {"https://release-assets.githubusercontent.com/",
                                         "https://objects.githubusercontent.com/"};
    const bool knownHost = std::any_of(std::begin(hosts), std::end(hosts), [url](auto host) {
        return url.size() > host.size() && url.substr(0, host.size()) == host;
    });
    return knownHost && std::all_of(url.begin(), url.end(), [](unsigned char byte) {
        return byte > ' ' && byte < 127 && byte != '\\' && byte != '#';
    });
}

struct Response
{
    std::string url;
    std::string body;
};

// Follow at most one GitHub storage redirect, never a URL supplied in release JSON.
std::optional<Response> asset(std::string url, uint32_t size, bool read, AttachTrust trust)
{
    bool redirected = false;
    for (;;)
    {
        std::string location;
        const auto client = open(url, trust, location);
        if (!client)
            return std::nullopt;
        const auto length = esp_http_client_fetch_headers(client.get());
        const auto status = esp_http_client_get_status_code(client.get());
        if (status == 200 && length == size)
        {
            if (!read)
                return Response{std::move(url), {}};
            auto body = readBody(client.get(), length, size);
            if (body && body->size() == size)
                return Response{std::move(url), std::move(*body)};
            return std::nullopt;
        }
        if (redirected || length < 0 || (status != 302 && status != 307) || !assetLocation(location))
            return std::nullopt;
        if (!read)
            return Response{std::move(location), {}}; // Slice 19 validates the final response before admission.
        url = std::move(location);
        redirected = true;
    }
}
} // namespace

bool scanGitHub(Selector &selector, AttachTrust trust, unsigned &requests, const std::function<bool()> &canContinue)
{
    requests = 0;
    const auto started = esp_timer_get_time();
    for (unsigned i = 1; i <= maxPages; ++i)
    {
        if (!canContinue() || esp_timer_get_time() - started >= scanTimeoutUs)
            return false;
        ++requests;
        const auto body = page(i, trust);
        if (!body)
            return false;
        const Json releases(cJSON_ParseWithOpts(body->c_str(), nullptr, true), cJSON_Delete);
        if (!cJSON_IsArray(releases.get()))
            return false;
        for (const cJSON *release = releases->child; release; release = release->next)
            consider(selector, release);
        if (cJSON_GetArraySize(releases.get()) < 4)
            return true;
    }
    return false;
}

std::optional<Download> prepareGitHubDownload(const Update &update, AttachTrust trust)
{
    const auto root = std::string(assets).append(update.tag).append("/");
    const auto signature = asset(root + update.signatureName, ota::Verifier::signatureSize, true, trust);
    if (!signature)
        return std::nullopt;
    const auto image = asset(root + update.imageName, update.imageSize, false, trust);
    if (!image)
        return std::nullopt;
    Download download{image->url, {}};
    std::copy(signature->body.begin(), signature->body.end(), download.signature.begin());
    return download;
}
} // namespace firmware_releases
