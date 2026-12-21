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
    // Type 1 is legacy plain MQTT; type 2 explicitly selects plain MQTT; type 0x82 selects TLS.
    // Port zero with a configured SSID means Wi-Fi only.
    // A password field holding only 0xFF keeps the matching password from saved.
    bool decode(Settings &settings, const Settings &saved, bool *missingSaved = nullptr) const;
};
} // namespace network
