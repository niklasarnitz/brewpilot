#pragma once

#include "ota/UpdateSession.h"

#include <memory>
#include <string>

struct esp_http_client; // The SDK header clashes with Arduino.h when it comes first.

namespace ota
{
// One HTTPS GET. Follows GitHub's redirects to its asset storage and never retries.
// Every call can block for the stall timeout, so use it only from a worker task.
class HttpsGet
{
public:
    HttpsGet(std::string url, AttachTrust trust);

    // None once a 200 response is ready to read.
    Result open();
    // The limit covers all redirects from start on, and each read from its progressedAt on.
    Result open(uint32_t start, uint32_t limit = stallTimeoutMs);
    // From Content-Length; zero for a chunked response.
    int64_t length() const;
    // Returns the bytes read, zero at the end of the response, or a negative error for failure().
    int read(char *buffer, size_t size);
    int read(char *buffer, size_t size, uint32_t progressedAt);
    bool complete() const;
    static Result failure(int64_t code);

private:
    std::string url;
    AttachTrust trust;
    std::string location;
    uint32_t startedAt = 0;
    uint32_t limitMs = stallTimeoutMs;
    int64_t contentLength = 0;
    struct Cleanup { void operator()(esp_http_client *client) const; };
    std::unique_ptr<esp_http_client, Cleanup> client;

    Result request();
};
} // namespace ota
