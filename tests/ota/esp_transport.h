#pragma once

#include <functional>

using esp_transport_handle_t = void *;
constexpr int ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT = 0;
namespace fake
{
inline std::function<int(int)> transportRead;
}
extern "C" inline int __real_esp_transport_read(esp_transport_handle_t, char *, int, int timeout)
{
    return fake::transportRead(timeout);
}
extern "C" int __wrap_esp_transport_read(esp_transport_handle_t, char *, int, int);
