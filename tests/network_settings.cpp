#include "network/Settings.h"
#include <cassert>
#include <string>
#include <string_view>
#include <vector>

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
    const Settings unset;
    assert(!transfer.packet.decode(config, &unset));
    transfer.packet.bytes[0] = plainPacket;
    assert(!transfer.packet.decode(config));
    assert(transfer.packet.decode(config, &unset));
    assert(config.port == 1883 && !strcmp(config.ssid, "A") && !strcmp(config.wifiPassword, "12345678"));
    assert(!strcmp(config.host, "ha") && !strcmp(config.username, "u") && !strcmp(config.password, "p"));
    const uint8_t off[]{1, 8, 0x80, 0};
    assert(transfer.append(off, sizeof(off)) == Chunk::Complete);
    assert(transfer.packet.decode(config, {}) && !config.port && !config.password[0]);

    for (const auto &invalid : {std::vector<uint8_t>{1, 8, 0}, std::vector<uint8_t>(21, 1),
                                {2, 8, 0, 0}, {1, 0, 0, 0}, {1, 8, 2, 0}})
        assert(transfer.append(invalid.data(), invalid.size()) == Chunk::Invalid);
    uint8_t oversized[20]{1, 9};
    for (unsigned i = 0; i < 24; ++i)
    {
        oversized[2] = i;
        assert(transfer.append(oversized, sizeof(oversized)) == Chunk::More);
    }
    oversized[2] = 0x80 | 24;
    assert(transfer.append(oversized, sizeof(oversized)) == Chunk::Invalid);
    assert(transfer.packet.length == 408);

    auto valid = [&](const std::string &ssid, const std::string &wifi, const std::string &host,
                     const std::string &user, const std::string &password) {
        std::string bytes("\1\xff\xff", 3);
        for (const auto *field : {&ssid, &wifi, &host, &user, &password})
            bytes.append(*field).push_back('\0');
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
    const auto full = encode(config);
    assert(full.length == 423 && full.bytes[0] == 1 && full.bytes[full.length - 1] == 0);
    config.tls = true;
    const auto fullTls = encode(config);
    assert(fullTls.length == sizeof(fullTls.bytes) && fullTls.bytes[0] == 0x82 && fullTls.decode(config, {}) && config.tls);
    const auto description = describe(config);
    assert(description.length == 4 + 33 + 129 + 65 && description.bytes[0] == 0x82 && description.bytes[1] == 3);
    assert(!valid(std::string(33, 'a'), "", "ha", "", ""));
    assert(!valid("A", std::string(64, 'b'), "ha", "", ""));
    assert(!valid("A", "", std::string(129, 'c'), "", ""));
    assert(!valid("A", "", "ha", std::string(65, 'd'), ""));
    assert(!valid("", "", "ha", "", ""));
    assert(!valid("A", "", "", "", ""));
    assert(!valid("A", "p", "ha", "", ""));
    assert(!valid("A", "short", "ha", "", ""));
    assert(!valid("A", "", "mqtt://ha", "", ""));
    assert(!valid("A", "", "ha", "", "secret"));
    assert(!valid("A", "", "ha", "u", std::string(129, 'e')));
    for (size_t length = 1; length < full.length; ++length)
    {
        auto truncated = full;
        truncated.length = length;
        assert(!truncated.decode(config, {}));
    }
    auto malformed = full;
    malformed.length++;
    assert(!malformed.decode(config, {}));
    malformed = full;
    malformed.bytes[0] = 3;
    assert(!malformed.decode(config, {}));
    malformed = full;
    malformed.bytes[1] = malformed.bytes[2] = 0;
    assert(!malformed.decode(config, {}));
    malformed = encode({1883, "A", "", "ha"});
    malformed.length++;
    assert(!malformed.decode(config, {}));

    // Kept passwords come from the saved settings, and validation applies to the merged result.
    Settings saved{1883, "Old", "oldsecret", "ha", "u", "mqttsecret"};
    auto merge = [&](std::string_view wifi, std::string_view user, std::string_view password, bool *missing = nullptr) {
        std::string bytes("\2\x5b\7", 3);
        bytes.append("Old", 4).append(wifi).push_back('\0');
        bytes.append("ha", 3).append(user).push_back('\0');
        bytes.append(password).push_back('\0');
        Packet packet;
        memcpy(packet.bytes, bytes.data(), bytes.size());
        packet.length = bytes.size();
        return packet.decode(config, &saved, missing);
    };
    assert(merge("\xff", "u", "\xff"));
    assert(!strcmp(config.ssid, "Old") && !strcmp(config.wifiPassword, "oldsecret") && !strcmp(config.password, "mqttsecret"));
    const auto original = saved;
    saved = {};
    assert(!merge("\xff", "u", ""));
    bool missing = false;
    assert(!merge("", "u", "\xff", &missing) && missing);
    assert(!merge("", "u", "\xff"));
    saved = original;
    assert(merge("", "u", "") && !config.wifiPassword[0] && !config.password[0]);
    assert(merge(std::string(8, '\xff'), "u", "") && config.wifiPassword == std::string(8, '\xff'));
    assert(!merge("\xff", "", "\xff"));
    memset(saved.wifiPassword, 'x', sizeof(saved.wifiPassword));
    assert(!merge("\xff", "u", "\xff"));
    saved.wifiPassword[sizeof(saved.wifiPassword) - 1] = 0;
    assert(merge("\xff", "u", "\xff") && config.wifiPassword == std::string(63, 'x'));
    saved.wifiPassword[0] = 0;
    assert(merge("\xff", "", "") && !config.wifiPassword[0]);
    assert(merge("", "u", "p", &missing) && !missing && !strcmp(config.password, "p"));
    memset(saved.password, 'y', sizeof(saved.password));
    assert(!merge("", "u", "\xff", &missing) && !missing);
    saved.password[sizeof(saved.password) - 1] = 0;
    assert(merge("\xff", "u", "\xff"));
    assert(config.password == std::string(128, 'y'));

    // Only persisted fields round-trip. The broker generation belongs to the running machine.
    config.generation = 42;
    Settings restored;
    const auto stored = encode(config);
    assert(stored.decode(restored, {}));
    assert(restored.generation == 0 && restored.port == config.port);
    assert(!strcmp(restored.ssid, config.ssid) && !strcmp(restored.wifiPassword, config.wifiPassword));
    assert(!strcmp(restored.host, config.host) && !strcmp(restored.username, config.username) &&
           !strcmp(restored.password, config.password));
    assert(!memchr(stored.bytes, 0xff, stored.length));
    const auto disabled = encode(Settings{});
    assert(disabled.length == 1 && !disabled.bytes[0]);

    // The readable description omits passwords and reports whether they are set.
    const auto public_ = describe(config);
    const uint8_t expected[]{1, 2, 0x5b, 7, 'O', 'l', 'd', 0, 'h', 'a', 0, 'u', 0};
    assert(public_.length == sizeof(expected) && !memcmp(public_.bytes, expected, sizeof(expected)));
    const auto empty = describe(Settings{});
    assert(empty.length == 7 && empty.bytes[0] == 1 && !empty.bytes[1]);

    // Wi-Fi without a broker keeps its own credentials and leaves all MQTT fields empty.
    saved = original;
    auto wifiOnly = encode({0, "Old", "\xff"});
    assert(!wifiOnly.decode(config));
    wifiOnly.bytes[0] = plainPacket;
    assert(wifiOnly.decode(config, &saved) && !config.port && !config.tls && !config.host[0]);
    const uint8_t wifiReadback[]{1, 1, 0, 0, 'O', 'l', 'd', 0, 0, 0};
    const auto wifiDescription = describe(config);
    assert(wifiDescription.length == sizeof(wifiReadback) && !memcmp(wifiDescription.bytes, wifiReadback, sizeof(wifiReadback)));
    assert(encode(config).decode(restored, {}) && !strcmp(restored.wifiPassword, saved.wifiPassword));
    assert(wifiOnly.decode(config, &restored));
    assert(!encode({0, "A", "", "", "u"}).decode(config, {}));
    assert(!encode({0, "A", "", "", "", "p"}).decode(config, {}));
    assert(!encode({0, "A", "", "", "", "", 0, true}).decode(config, {}));

    // Each endpoint field independently binds a retained secret.
    auto provisionPlain = [](const Settings &settings) {
        auto packet = encode(settings);
        packet.bytes[0] = plainPacket;
        return packet;
    };
    assert(!provisionPlain({1883, "New", "\xff", "ha", "u", "p"}).decode(config, &saved));
    for (const auto &changed : {Settings{8883, "Old", "", "ha", "u", "\xff"},
                               Settings{1883, "Old", "", "other", "u", "\xff"},
                               Settings{1883, "Old", "", "ha", "other", "\xff"}})
        assert(!provisionPlain(changed).decode(config, &saved, &missing) && !missing);
    const auto retained = encode({1883, "Old", "", "ha", "u", "\xff", 0, true});
    assert(retained.decode(config, &saved) && config.tls && !strcmp(config.password, "mqttsecret"));
    const auto configuredTls = config;
    assert(retained.decode(config, &configuredTls) && config.tls && !strcmp(config.password, "mqttsecret"));
    auto downgrade = retained;
    downgrade.bytes[0] = 2;
    assert(!downgrade.decode(saved, &config, &missing) && !missing);
    assert(!retained.decode(config, &restored, &missing) && !missing); // Saved Wi-Fi-only record.
    assert(!provisionPlain({0, "Old", "", "", "", "\xff"}).decode(config, &unset, &missing) && !missing);
    const Settings anonymous{1883, "Old", "", "ha"};
    assert(provisionPlain({1883, "Old", "", "ha", "", "\xff"}).decode(config, &anonymous) && !config.password[0]);

    // Only a client that can explicitly choose the transport can downgrade a configured TLS broker.
    assert(fullTls.decode(saved, {}));
    assert(!full.decode(config, &saved));
    auto explicitPlain = fullTls;
    explicitPlain.bytes[0] = 2;
    assert(explicitPlain.decode(config, &saved) && !config.tls && config.port == 65535);
    assert(encode(config).bytes[0] == 1);
}
