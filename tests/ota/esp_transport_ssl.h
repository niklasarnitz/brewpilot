#pragma once

#include "esp_crt_bundle.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

struct TestTransport { std::string headers; };
using esp_transport_handle_t = TestTransport *;
constexpr int ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT = 0;

namespace fake
{
inline int httpClients = 0, httpOpens = 0, httpCleanups = 0;
inline bool httpInitFails = false;
inline int connectResult = 1, connectTimeout = 0;
inline esp_err_t (*attachBundle)(void *) = nullptr;
inline std::string httpRequest, httpHost;
inline int httpPort = 0;
inline int httpSocket = 17;
inline bool failRequestWrite = false;
inline int64_t httpLength = 0;
inline int httpStatus = 200;
inline std::string extraHeaders, bufferedBody;
inline std::string rawResponse;
inline std::function<void()> onConnect;
inline std::function<void()> onSocket;
inline std::function<void()> httpHeaders;
inline std::function<int(char *, int)> httpRead;
inline std::function<void()> httpCleanup;
} // namespace fake

inline esp_transport_handle_t esp_transport_ssl_init()
{
    ++fake::httpClients;
    return fake::httpInitFails ? nullptr : new TestTransport;
}

inline void esp_transport_ssl_crt_bundle_attach(esp_transport_handle_t, esp_err_t (*attach)(void *))
{
    fake::attachBundle = attach;
}

inline int esp_transport_connect_async(esp_transport_handle_t, const char *host, int port, int timeout)
{
    ++fake::httpOpens;
    fake::httpHost = host;
    fake::httpPort = port;
    fake::connectTimeout = timeout;
    fake::httpRequest.clear();
    if (fake::onConnect)
        fake::onConnect();
    return fake::connectResult;
}

inline int esp_transport_get_socket(esp_transport_handle_t)
{
    if (fake::onSocket)
        fake::onSocket();
    return fake::httpSocket;
}

inline int esp_transport_write(esp_transport_handle_t transport, const char *data, int bytes, int)
{
    if (fake::failRequestWrite)
        return -1;
    const int written = std::min(bytes, 333); // A long signed request spans several TLS writes.
    fake::httpRequest.append(data, written);
    if (fake::httpRequest.find("\r\n\r\n") != std::string::npos)
        transport->headers = fake::rawResponse.empty()
                                 ? "HTTP/1.1 " + std::to_string(fake::httpStatus) + " Test\r\ncOnTeNt-LeNgTh:\t" +
                                       std::to_string(fake::httpLength) + " \r\n" + fake::extraHeaders + "\r\n" + fake::bufferedBody
                                 : fake::rawResponse + fake::bufferedBody;
    return written;
}

inline int esp_transport_read(esp_transport_handle_t transport, char *buffer, int size, int)
{
    if (transport->headers.empty())
        return fake::httpRead(buffer, size);
    if (fake::httpHeaders)
        fake::httpHeaders();
    if (fake::httpLength < 0)
        return fake::httpLength == -2 ? ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT : -1;
    // Split the terminator by default. When coalescing body bytes, vary the read size so the
    // 8 KiB header boundary need not fall exactly between reads of the 1 KiB buffer.
    const int bytes = std::min({size, fake::bufferedBody.empty() ? 3 : 1000, int(transport->headers.size())});
    std::memcpy(buffer, transport->headers.data(), bytes);
    transport->headers.erase(0, bytes);
    return bytes;
}

inline esp_err_t esp_transport_destroy(esp_transport_handle_t transport)
{
    delete transport;
    ++fake::httpCleanups;
    if (fake::httpCleanup)
        fake::httpCleanup();
    return ESP_OK;
}
