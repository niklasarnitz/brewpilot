#pragma once

#include "Packet.h"
#include <string.h>

namespace network
{
enum class SettingResult : uint8_t { Saved, Busy, StorageError, Invalid };
struct Settings
{
    uint16_t port = 0; // Zero disables MQTT. An empty SSID disables Wi-Fi.
    char ssid[33]{};
    char wifiPassword[64]{};
    char host[129]{};
    char username[65]{};
    char password[129]{};
    uint32_t generation = 0; // Runtime only: travels with the configuration through the restart queue.
    bool tls = false;
};

constexpr uint8_t keep = 0xff;
constexpr uint8_t legacyPacket = 1;
constexpr uint8_t plainPacket = 2;
constexpr uint8_t tlsPacket = 0x82;

template <size_t N> inline bool keepPassword(char (&out)[N], const char (&saved)[N])
{
    const size_t size = strnlen(saved, N);
    if (size == N)
        return false;
    memcpy(out, saved, size + 1);
    return true;
}

inline bool Packet::decode(Settings &settings, const Settings &saved, bool *missingSaved) const
{
    settings = {};
    if (missingSaved)
        *missingSaved = false;
    if (length == 1 && bytes[0] == 0)
        return true;
    if (length < 3 || length > sizeof(bytes))
        return false;
    const auto type = bytes[0];
    if (type != legacyPacket && type != plainPacket && type != tlsPacket)
        return false;
    settings.tls = type == tlsPacket;
    settings.port = bytes[1] | (bytes[2] << 8);
    // A client that cannot select TLS must not replace a TLS broker with plain MQTT.
    if (type == legacyPacket && settings.port && saved.tls)
        return false;
    size_t offset = 3;
    auto field = [&](auto &out) {
        const auto *start = bytes + offset;
        const auto *end = static_cast<const uint8_t *>(memchr(start, 0, length - offset));
        if (!end || size_t(end - start) >= sizeof(out))
            return false;
        offset = end - bytes + 1;
        memcpy(out, start, end - start);
        return true;
    };
    if (!field(settings.ssid) || !settings.ssid[0] || !field(settings.wifiPassword) || !field(settings.host) ||
        !field(settings.username) || !field(settings.password) || offset != length)
        return false;
    if (!settings.port && (settings.tls || settings.host[0] || settings.username[0] || settings.password[0]))
        return false;
    if (settings.port && (!settings.host[0] ||
        settings.host[strspn(settings.host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")]))
        return false;

    const auto isKeep = [](const char *value) { return uint8_t(value[0]) == keep && !value[1]; };
    const bool keepWifi = isKeep(settings.wifiPassword);
    const bool keepMqtt = isKeep(settings.password);
    if ((keepWifi || keepMqtt) && !saved.ssid[0])
    {
        if (missingSaved)
            *missingSaved = true;
        return false;
    }
    if (keepWifi && (strcmp(settings.ssid, saved.ssid) || !keepPassword(settings.wifiPassword, saved.wifiPassword)))
        return false;
    if (keepMqtt && (settings.port != saved.port || strcmp(settings.host, saved.host) ||
        strcmp(settings.username, saved.username) || (saved.tls && !settings.tls) ||
        !keepPassword(settings.password, saved.password)))
        return false;
    return (settings.username[0] || !settings.password[0]) &&
           (!settings.wifiPassword[0] || strnlen(settings.wifiPassword, 8) == 8);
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
    if (!settings.ssid[0])
    {
        packet.length = 1;
        return packet;
    }
    packet.bytes[0] = settings.tls ? tlsPacket : legacyPacket;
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
    // Use the saved packet type so an old client cannot display TLS as plain MQTT.
    packet.bytes[0] = settings.tls ? tlsPacket : legacyPacket;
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
