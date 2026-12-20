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

    // A password field holding only 0xFF keeps the matching password from saved.
    bool decode(Settings &settings, const Settings &saved, bool *missingSaved = nullptr) const;
};
} // namespace network
