#include "network/Settings.h"
#include <cassert>
#include <string>

using namespace network;

int main()
{
    Transfer transfer;
    Settings config;
    const uint8_t start[]{1, 7, 0, 1, 0x5b, 7, 'A', 0, '1', '2', '3'};
    const uint8_t finish[]{1, 7, 0x81, '4', '5', '6', '7', '8', 0, 'h', 'a', 0, 'u', 0, 'p', 0};
    assert(transfer.append(finish, sizeof(finish)) == Chunk::Invalid);
    assert(transfer.append(start, sizeof(start)) == Chunk::More);
    assert(!transfer.packet.decode(config, {}));
    assert(transfer.append(finish, sizeof(finish)) == Chunk::Complete);
    assert(transfer.packet.decode(config, {}));
    assert(config.port == 1883 && !strcmp(config.ssid, "A") && !strcmp(config.wifiPassword, "12345678"));
    assert(!strcmp(config.host, "ha") && !strcmp(config.username, "u") && !strcmp(config.password, "p"));
    const uint8_t off[]{1, 8, 0x80, 0};
    assert(transfer.append(off, sizeof(off)) == Chunk::Complete);
    assert(transfer.packet.decode(config, {}) && !config.port && !config.password[0]);

    auto valid = [&](std::string ssid, std::string wifi, std::string host, std::string user, std::string password) {
        std::string bytes("\1\xff\xff", 3);
        for (const auto &field : {ssid, wifi, host, user, password})
            bytes += field + '\0';
        for (size_t offset = 0; offset < bytes.size(); offset += 17)
        {
            const size_t n = std::min<size_t>(17, bytes.size() - offset);
            const bool last = offset + n == bytes.size();
            uint8_t chunk[20]{1, 9, uint8_t(offset / 17 + (last ? 128 : 0))};
            memcpy(chunk + 3, bytes.data() + offset, n);
            if (transfer.append(chunk, n + 3) != (last ? Chunk::Complete : Chunk::More))
                return false;
        }
        return transfer.packet.decode(config, {});
    };
    assert(valid("café", "", "192.168.1.8", "", ""));
    assert(valid(std::string(32, 'a'), std::string(63, 'b'), std::string(128, 'c'),
                 std::string(64, 'd'), std::string(128, 'e')));
    assert(config.port == 65535 && strlen(config.password) == 128);
    assert(!valid(std::string(33, 'a'), "", "ha", "", ""));
    assert(!valid("A", "short", "ha", "", ""));
    assert(!valid("A", "", "mqtt://ha", "", ""));
    assert(!valid("A", "", "ha", "", "secret"));
    assert(!valid("A", "", "ha", "u", std::string(129, 'e')));
    // Kept passwords come from the saved settings, and validation applies to the merged result.
    Settings saved;
    strcpy(saved.wifiPassword, "oldsecret");
    strcpy(saved.password, "mqttsecret");
    auto merge = [&](std::string wifi, std::string user, std::string password) {
        std::string bytes("\1\x5b\7", 3);
        for (const auto &field : {std::string("New"), wifi, std::string("ha"), user, password})
            bytes += field + '\0';
        Packet packet;
        memcpy(packet.bytes, bytes.data(), bytes.size());
        packet.length = bytes.size();
        return packet.decode(config, saved);
    };
    assert(merge("\xff", "u", "\xff"));
    assert(!strcmp(config.ssid, "New") && !strcmp(config.wifiPassword, "oldsecret") && !strcmp(config.password, "mqttsecret"));
    assert(merge("", "u", "") && !config.wifiPassword[0] && !config.password[0]);
    assert(merge(std::string(8, '\xff'), "u", "") && config.wifiPassword == std::string(8, '\xff'));
    assert(!merge("\xff", "", "\xff"));
    strcpy(saved.wifiPassword, "");
    assert(merge("\xff", "", "") && !config.wifiPassword[0]);
    assert(merge("\xff", "u", "\xff"));

    // The stored record round-trips and contains no keep markers.
    Settings restored;
    const auto stored = encode(config);
    assert(stored.decode(restored, {}) && !memcmp(&restored, &config, sizeof(config)));
    assert(!memchr(stored.bytes, 0xff, stored.length));
    const auto disabled = encode(Settings{});
    assert(disabled.length == 1 && !disabled.bytes[0]);

    // The readable description omits passwords and reports whether they are set.
    const auto public_ = describe(config);
    const uint8_t expected[]{1, 2, 0x5b, 7, 'N', 'e', 'w', 0, 'h', 'a', 0, 'u', 0};
    assert(public_.length == sizeof(expected) && !memcmp(public_.bytes, expected, sizeof(expected)));
    const auto empty = describe(Settings{});
    assert(empty.length == 7 && empty.bytes[0] == 1 && !empty.bytes[1]);

    assert(command("1", 1) == 1 && command("9", 1) == 9 && command("10", 2) == 10);
    for (auto bad : {"", "0", "11", "-1", "1.2", "3x", "01"})
        assert(!command(bad, strlen(bad)));
}
