#pragma once

#include "Packet.h"
#include <string.h>

namespace network
{
struct Settings
{
    uint16_t port = 0; // Zero means off.
    char ssid[33]{}, wifiPassword[64]{}, host[129]{}, username[65]{}, password[129]{};
    uint32_t generation = 0; // Runtime only: travels with the configuration through the restart queue.
};

constexpr uint8_t keep = 0xff;

inline bool Packet::decode(Settings &settings, const Settings &saved, bool *missingSaved) const
{
    settings = {};
    if (missingSaved)
        *missingSaved = false;
    if (length == 1 && bytes[0] == 0)
        return true;
    if (length < 3 || length > sizeof(bytes) || bytes[0] != 1)
        return false;
    settings.port = bytes[1] | (bytes[2] << 8);
    size_t offset = 3;
    auto field = [&](auto &out, const char (*previous)[sizeof(out)] = nullptr) {
        const auto *start = bytes + offset;
        const auto *end = static_cast<const uint8_t *>(memchr(start, 0, length - offset));
        if (!end || size_t(end - start) >= sizeof(out))
            return false;
        offset = end - bytes + 1;
        if (previous && end - start == 1 && *start == keep)
        {
            if (!saved.port)
            {
                if (missingSaved)
                    *missingSaved = true;
                return false;
            }
            const size_t size = strnlen(*previous, sizeof(out));
            if (size == sizeof(out))
                return false;
            memcpy(out, *previous, size);
        }
        else
            memcpy(out, start, end - start);
        return true;
    };
    return settings.port && field(settings.ssid) && settings.ssid[0] && field(settings.wifiPassword, &saved.wifiPassword) &&
           (!settings.wifiPassword[0] || strnlen(settings.wifiPassword, 8) == 8) && field(settings.host) &&
           settings.host[0] && settings.host[strspn(settings.host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")] == 0 &&
           field(settings.username) && field(settings.password, &saved.password) && (settings.username[0] || !settings.password[0]) &&
           offset == length;
}

template <size_t N> inline void appendField(Packet &packet, const char (&field)[N])
{
    const size_t size = strnlen(field, N - 1);
    memcpy(packet.bytes + packet.length, field, size);
    packet.length += size;
    packet.bytes[packet.length++] = 0;
}

// The record saved to flash: the decoded settings with every kept password resolved.
inline Packet encode(const Settings &settings)
{
    Packet packet;
    static_assert(3 + sizeof(settings.ssid) + sizeof(settings.wifiPassword) + sizeof(settings.host) +
                  sizeof(settings.username) + sizeof(settings.password) <= sizeof(packet.bytes));
    if (!settings.port)
    {
        packet.length = 1;
        return packet;
    }
    packet.bytes[0] = 1;
    packet.bytes[1] = settings.port & 0xff;
    packet.bytes[2] = settings.port >> 8;
    packet.length = 3;
    appendField(packet, settings.ssid);
    appendField(packet, settings.wifiPassword);
    appendField(packet, settings.host);
    appendField(packet, settings.username);
    appendField(packet, settings.password);
    return packet;
}

// What BLE may read back: everything except the passwords, which only report whether they are set.
inline Packet describe(const Settings &settings)
{
    Packet packet;
    packet.bytes[0] = 1;
    packet.bytes[1] = (settings.wifiPassword[0] ? 1 : 0) | (settings.password[0] ? 2 : 0);
    packet.bytes[2] = settings.port & 0xff;
    packet.bytes[3] = settings.port >> 8;
    packet.length = 4;
    appendField(packet, settings.ssid);
    appendField(packet, settings.host);
    appendField(packet, settings.username);
    return packet;
}

enum class Chunk { More, Complete, Invalid };

struct Transfer
{
    Packet packet;
    uint8_t id = 0, next = 0;

    Chunk append(const uint8_t *data, size_t size)
    {
        if (size < 4 || size > 20 || data[0] != 1 || !data[1])
            return Chunk::Invalid;
        const uint8_t index = data[2] & 0x7f;
        if (!index)
        {
            packet = {};
            id = data[1];
            next = 0;
        }
        if (id != data[1] || index != next || packet.length + size - 3 > sizeof(packet.bytes))
            return Chunk::Invalid;
        memcpy(packet.bytes + packet.length, data + 3, size - 3);
        packet.length += size - 3;
        ++next;
        return data[2] & 0x80 ? Chunk::Complete : Chunk::More;
    }
};
} // namespace network
