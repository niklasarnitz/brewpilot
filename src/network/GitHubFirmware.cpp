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
constexpr auto api = "https://api.github.com/repos/niklasarnitz/brewpilot/releases?per_page=1&page=";
constexpr auto assets = "https://github.com/niklasarnitz/brewpilot/releases/download/";
constexpr unsigned maxPages = 40;
constexpr unsigned maxTotalPages = 160;
constexpr size_t maxPageBytes = 24 * 1024;
constexpr size_t maxLocationBytes = 4096;
constexpr int requestTimeoutMs = 3000;
constexpr int64_t responseTimeoutUs = 15000000;
constexpr int64_t scanTimeoutUs = 30000000;

using Client = std::unique_ptr<std::remove_pointer_t<esp_http_client_handle_t>, decltype(&esp_http_client_cleanup)>;
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

struct Headers
{
    std::string location;
    bool next = false;
    bool invalidLink = false;
};

esp_err_t header(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_HEADER)
    {
        auto &headers = *static_cast<Headers *>(event->user_data);
        const std::string_view value(event->header_value);
        if (!strcasecmp(event->header_key, "Location"))
            headers.location = value.size() <= maxLocationBytes ? value : std::string_view{};
        else if (!strcasecmp(event->header_key, "Link"))
        {
            headers.invalidLink |= value.size() > maxLocationBytes;
            // GitHub emits one relation per link. Only use the relation, never the returned URL.
            headers.next |= value.find(">; rel=\"next\"") != std::string_view::npos;
        }
    }
    return ESP_OK;
}

Client open(const std::string &url, AttachTrust trust, Headers &headers)
{
    esp_http_client_config_t config{};
    config.url = url.c_str();
    config.crt_bundle_attach = trust;
    config.timeout_ms = requestTimeoutMs;
    config.buffer_size_tx = int(std::max<size_t>(1024, url.size() + 512));
    config.disable_auto_redirect = true;
    config.event_handler = header;
    config.user_data = &headers;
    Client client(esp_http_client_init(&config), esp_http_client_cleanup);
    if (client && esp_http_client_set_header(client.get(), "User-Agent", "BrewPilot") == ESP_OK &&
        esp_http_client_open(client.get(), 0) == ESP_OK)
        return client;
    return Client(nullptr, esp_http_client_cleanup);
}

ScanResult readBody(esp_http_client_handle_t client, int64_t length, size_t limit, std::string &body)
{
    if (length < 0)
        return ScanResult::Transport;
    if (uint64_t(length) > limit)
        return ScanResult::Format;
    // IDF returns zero for chunked and close-delimited bodies. Drain and require parser completion.
    if (length > 0)
        limit = size_t(length);
    body.reserve(limit);
    const auto started = esp_timer_get_time();
    char buffer[768];
    // Fetching headers can already receive the entire body and leave it in the read buffer.
    while (esp_timer_get_time() - started < responseTimeoutUs)
    {
        const auto count = esp_http_client_read(client, buffer, sizeof(buffer));
        if (count < 0)
            break;
        if (size_t(count) > limit - body.size())
            return ScanResult::Format;
        if (count == 0)
        {
            if (esp_http_client_is_complete_data_received(client) && (length == 0 || body.size() == size_t(length)))
                return ScanResult::Complete;
            break;
        }
        body.append(buffer, size_t(count));
    }
    return ScanResult::Transport;
}

// Bound cJSON's allocations and recursion even for a page made of tiny values. A
// valid document needs at most one node per comma or open container, plus the root.
bool withinJsonBudget(std::string_view body)
{
    unsigned nodes = 1, depth = 0;
    bool quoted = false, escaped = false;
    for (const char byte : body)
    {
        if (byte == '\0')
            return false;
        if (quoted)
        {
            if (escaped)
                escaped = false;
            else if (byte == '\\')
                escaped = true;
            else if (byte == '"')
                quoted = false;
        }
        else if (byte == '"')
            quoted = true;
        else if (byte == '[' || byte == '{')
        {
            if (++depth > 24 || ++nodes > 384)
                return false;
        }
        else if (byte == ']' || byte == '}')
        {
            if (!depth)
                return false;
            --depth;
        }
        else if (byte == ',' && ++nodes > 384)
            return false;
    }
    return true;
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
    // Keep only enough of the notes for the wire limit and UTF-8 boundary check.
    Release release{text(get(candidate, "tag_name")), false, false, text(get(candidate, "body")).substr(0, 256), {}};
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

ScanResult page(unsigned number, AttachTrust trust, Headers &headers, std::string &body)
{
    std::string url(api);
    url.append(std::to_string(number));
    const auto client = open(url, trust, headers);
    if (!client)
        return ScanResult::Transport;
    const auto length = esp_http_client_fetch_headers(client.get());
    if (esp_http_client_get_status_code(client.get()) != 200)
        return ScanResult::Transport;
    if (headers.invalidLink)
        return ScanResult::Format;
    return readBody(client.get(), length, maxPageBytes, body);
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
        Headers headers;
        const auto client = open(url, trust, headers);
        if (!client)
            return std::nullopt;
        const auto length = esp_http_client_fetch_headers(client.get());
        const auto status = esp_http_client_get_status_code(client.get());
        if (status == 200 && length == size)
        {
            if (!read)
                return Response{std::move(url), {}};
            std::string body;
            if (readBody(client.get(), length, size, body) == ScanResult::Complete)
                return Response{std::move(url), std::move(body)};
            return std::nullopt;
        }
        if (redirected || length < 0 || (status != 302 && status != 307) || !assetLocation(headers.location))
            return std::nullopt;
        if (!read)
            return Response{std::move(headers.location), {}}; // Slice 19 validates the final response before admission.
        url = std::move(headers.location);
        redirected = true;
    }
}
} // namespace

ScanResult scanGitHub(Selector &selector, unsigned &nextPage, AttachTrust trust, unsigned &requests,
                     const std::function<ScanResult()> &beforePage)
{
    requests = 0;
    const auto started = esp_timer_get_time();
    while (requests < maxPages)
    {
        if (const auto gate = beforePage(); gate != ScanResult::Complete)
            return gate;
        ++requests;
        Headers headers;
        std::string body;
        const auto result = page(nextPage, trust, headers, body);
        if (result != ScanResult::Complete)
            return result;
        if (!withinJsonBudget(body))
            return ScanResult::Format;
        const Json releases(cJSON_ParseWithOpts(body.c_str(), nullptr, true), cJSON_Delete);
        if (!cJSON_IsArray(releases.get()) || cJSON_GetArraySize(releases.get()) > 1)
            return ScanResult::Format;
        if (releases->child)
            consider(selector, releases->child);
        if (!headers.next)
            return ScanResult::Complete;
        if (nextPage == maxTotalPages)
            return ScanResult::Limit;
        ++nextPage;
        if (esp_timer_get_time() - started >= scanTimeoutUs)
            break;
    }
    return ScanResult::Incomplete;
}

std::optional<Download> prepareGitHubDownload(const Update &update, AttachTrust trust)
{
    std::string url(assets);
    url.append(update.tag).append("/");
    const auto rootSize = url.size();
    url.append(update.signatureName);
    const auto signature = asset(url, ota::Verifier::signatureSize, true, trust);
    if (!signature)
        return std::nullopt;
    url.resize(rootSize);
    url.append(update.imageName);
    const auto image = asset(std::move(url), update.imageSize, false, trust);
    if (!image)
        return std::nullopt;
    Download download{image->url, {}};
    std::copy(signature->body.begin(), signature->body.end(), download.signature.begin());
    return download;
}
} // namespace firmware_releases
