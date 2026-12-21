#pragma once

#include <stddef.h>
#include <stdint.h>

namespace network
{
struct Settings;

struct Packet
{
    uint8_t bytes[423]{};
    size_t length = 0;

    // 0 alone disables Wi-Fi. Otherwise: [type, portLE, five NUL-terminated fields].
    // Type 1 is stored plain/Wi-Fi only; type 2 requests plain/Wi-Fi only; type 0x82 selects TLS.
    // Port zero with a configured SSID means Wi-Fi only.
    // Supplying saved selects provisioning, where 0xFF may retain a matching password.
    bool decode(Settings &settings, const Settings *saved = nullptr, bool *missingSaved = nullptr) const;
};
} // namespace network
