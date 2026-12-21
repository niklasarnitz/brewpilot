#include <NimBLEDevice.h>
#include <WiFi.h>
#include <mqtt_client.h>
#include "ble/Ble.h"
#include "network/Network.h"
#include "storage/PreferenceHelper.h"
#include <initializer_list>
#include <string_view>
#include <vector>

backflush::Mailbox backflushMailbox;
void appLog(const char *, const char *, ...) {}
static Published snapshot{};
static bool snapshotReady;
static bool historyReady;
bool latestSnapshot(Published &out) { out = snapshot; return snapshotReady; }
bool latestHistory(shots::Log &out) { out = {}; return historyReady; }
static auto stored = network::encode({1883, "first", "password", "old", "u", "secret"});
static bool failRead;
static bool failWrite;
static unsigned writes;
network::Packet PreferenceHelper::readNetwork(Read *read)
{
    if (read)
    {
        *read = stored.length ? Read::Loaded : Read::Missing;
        if (failRead)
            *read = Read::Unreadable;
    }
    return failRead ? network::Packet{} : stored;
}
bool PreferenceHelper::writeNetwork(const network::Packet &packet)
{
    if (failWrite)
        return false;
    ++writes;
    stored = packet;
    return true;
}

namespace
{
struct Finished {};
network::Settings saved;
NimBLEService service;

void sendCommandTopic(std::string_view topic, const char *value, bool retained = false, bool fragmented = false)
{
    const int length = int(strlen(value));
    FakeEvent event{retained, length, length + (fragmented ? 1 : 0), int(topic.size()), topic.data(), value};
    broker.event(nullptr, nullptr, MQTT_EVENT_DATA, &event);
}

void sendSetting(const char *key, const char *value)
{
    sendCommandTopic(std::string("brewpilot/test/") + key + "/set", value);
}

void submit(bool wifi, bool mqtt, uint8_t expected)
{
    auto &setting = *service.characteristics.front();
    NimBLEConnInfo connection(1);
    static uint8_t id = 0;
    network::Settings next{1883, "new", "", "ha", "u", ""};
    if (wifi)
        next.wifiPassword[0] = '\xff';
    if (mqtt)
        next.password[0] = '\xff';
    const auto packet = network::encode(next);
    uint8_t chunk[20]{1, ++id, 0x80};
    assert(packet.length <= sizeof(chunk) - 3);
    memcpy(chunk + 3, packet.bytes, packet.length);
    setting.writeEvent(chunk, 3 + packet.length, connection);
    network::processSettings(false);
    setting.readEvent(connection);
    const auto &status = setting.getValue();
    assert(status.size() == 4 && status[0] == 1 && status[1] == id && status[2] == expected);
}

void testReconfiguration()
{
    using namespace network;
    Command command;
    constexpr uint8_t success = 0, storageError = 2;
    sendSetting("backflush", "8");
    failRead = true;
    submit(true, true, storageError);
    submit(true, false, storageError);
    submit(false, true, storageError);
    assert(!writes && !strcmp(saved.wifiPassword, "password") && !strcmp(saved.password, "secret"));
    assert(takeCommand(command) && command.value == 8);
    failRead = false;
    sendSetting("scale_mode", "Volumetric");
    sendSetting("backflush", "7");
    // Save while another command is halfway through enqueueing on the old client.
    beforeSend = [] { submit(true, true, success); };
    sendSetting("backflush", "9");
    beforeSend = nullptr;
    assert(writes == 1 && !strcmp(saved.wifiPassword, "password") && !strcmp(saved.password, "secret"));
    setCommandBusy(false, false);
    assert(!takeCommand(command));
    sendSetting("scale_mode", "Volumetric");
    sendSetting("backflush", "8");
    assert(!takeCommand(command));
}

void testCommandBurst()
{
    using namespace network;
    Command command;
    setCommandBusy(false, false);
    broker.event(nullptr, nullptr, MQTT_EVENT_ANY, nullptr);
    sendCommandTopic("brewpilot/test/backflush/set", "8", true);
    sendCommandTopic("brewpilot/test/backflush/set", "8", false, true);
    sendCommandTopic("brewpilot/test/backflush/state", "8");
    sendSetting("backflush", "11");
    assert(!takeCommand(command));
    sendSetting("backflush", "8");
    assert(takeCommand(command) && command.value == 8);
    for (int i = 0; i < 4; ++i)
        sendSetting("backflush", "9");
    sendSetting("backflush", "10");
    assert(pending.size() == 4);
    setCommandBusy(true, false);
    setCommandBusy(false, false);
    assert(!takeCommand(command) && pending.empty());
    sendSetting("scale_mode", "Volumetric");
    sendSetting("backflush", "7");
    setCommandBusy(true, false);
    for (int i = 0; i < 8; ++i)
        sendSetting("backflush", "6");
    assert(!takeCommand(command));
    sendSetting("scale_mode", "Volumetric");
    setCommandBusy(false, false);
    assert(!takeCommand(command));

    // The MQTT task resumes an interrupted enqueue after STOP.
    beforeSend = [] { setCommandBusy(true, false); setCommandBusy(false, false); };
    sendSetting("backflush", "7");
    beforeSend = nullptr;
    assert(!takeCommand(command));

    sendSetting("scale_mode", "Volumetric");
    setCommandBusy(false, true);
    sendSetting("backflush", "8");
    assert(takeCommand(command) && command.kind == Command::Kind::Cycles && command.value == 8);
    sendSetting("scale_mode", "Volumetric");
    setCommandBusy(false, false);
    assert(!takeCommand(command));
    sendSetting("scale_mode", "Volumetric");
    assert(takeCommand(command) && command.kind == Command::Kind::Mode);
}

void testBleSettings()
{
    using backflush::Result;
    auto &setting = *service.characteristics[0];
    auto &config = *service.characteristics[1];
    NimBLEConnInfo connection(1);
    auto status = [&](uint8_t id, Result result) {
        setting.readEvent(connection);
        assert((setting.getValue() == std::vector<uint8_t>{1, id, uint8_t(result), 3}));
    };
    auto write = [&](std::initializer_list<uint8_t> bytes) {
        setting.writeEvent(bytes.begin(), bytes.size(), connection);
    };
    const auto before = writes;
    network::processSettings(false);
    config.readEvent(connection);
    const std::vector<uint8_t> expected{1, 3, 0x5b, 7, 'f', 'i', 'r', 's', 't', 0, 'o', 'l', 'd', 0, 'u', 0};
    assert(config.getValue() == expected);

    write({1});
    status(0, Result::Invalid);
    write({1, 71, 0, 0});
    status(0, Result::Invalid); // A partial transfer does not replace the last reply.
    network::disconnected();
    write({1, 71, 0x81, 0});
    status(71, Result::Invalid);
    write({1, 72, 0x80, 2});
    network::processSettings(false);
    status(72, Result::Invalid);
    write({1, 73, 0x80, 0});
    write({1, 74, 0x80, 0});
    status(74, Result::Busy);
    network::processSettings(true);
    status(73, Result::Busy);
    write({1, 75, 0x80, 0});
    failWrite = true;
    network::processSettings(false);
    failWrite = false;
    status(75, Result::StorageError);
    assert(writes == before);
    config.readEvent(connection);
    assert(config.getValue() == expected);
}

void testSettingsReplacement(network::Settings &settings)
{
    assert(WiFi.ssid == "first" && broker.host == "old");
    testBleSettings();
    testCommandBurst();
    testReconfiguration();
    settings = saved;
    // A second save supersedes the first after dequeue but before client startup.
    failRead = true;
    submit(false, false, 0);
    assert(writes == 2 && !saved.wifiPassword[0] && !saved.password[0]);
    failRead = false;
}
}

void xQueueOverwrite(QueueHandle_t queue, const network::Settings *settings)
{
    assert(*queue == sizeof(saved));
    saved = *settings;
}

// Each queue wait gives the test control between iterations of the real FreeRTOS task.
bool xQueueReceive(QueueHandle_t queue, network::Settings *settings, TickType_t wait)
{
    assert(*queue == sizeof(saved));
    static unsigned step = 0;
    network::Command command;
    switch (step++)
    {
    case 0:
        *settings = saved;
        return true;
    case 1:
        testSettingsReplacement(*settings);
        return true;
    case 2:
        assert(broker.host == "ha");
        sendSetting("backflush", "9");
        assert(!network::takeCommand(command));
        *settings = saved;
        return true;
    case 3:
        assert(broker.host == "ha");
        testCommandBurst();
        network::pause(true);
        break;
    case 4:
    case 5:
        // A timeout must not fall through to the 30 s Wi-Fi retry during a long OTA.
        assert(wait > 0 && wait <= 1000 && WiFi.ssid.empty() && broker.host.empty());
        fake::now += 31000;
        break;
    case 6:
        assert(WiFi.starts == 3 && WiFi.ssid.empty() && broker.host.empty());
        *settings = {1883, "second", "", "new"};
        return true;
    case 7:
        assert(wait > 0 && wait <= 1000 && WiFi.starts == 3 && broker.host.empty());
        network::pause(false);
        break;
    case 8:
        assert(WiFi.starts == 4 && WiFi.ssid == "second" && broker.host == "new");
        network::pause(true);
        *settings = {};
        return true;
    case 9:
        // Re-enable the link and work through Wi-Fi, broker and discovery failures in order.
        assert(wait == portMAX_DELAY && WiFi.ssid.empty() && broker.host.empty());
        network::pause(false);
        WiFi.available = false;
        *settings = saved;
        return true;
    case 10:
        assert(wait == 1000 && WiFi.starts == 5 && broker.host.empty());
        fake::now += 29999;
        break;
    case 11:
        assert(wait == 1000 && WiFi.starts == 5);
        ++fake::now;
        break;
    case 12:
        assert(wait == 1000 && WiFi.starts == 6);
        broker.destroys = 0;
        broker.subscriptions = 0;
        WiFi.available = true;
        broker.failure = FakeBroker::Failure::Init;
        break;
    case 13:
        assert(wait == 1000 && broker.host.empty() && !broker.destroys);
        broker.failure = FakeBroker::Failure::Register;
        break;
    case 14:
        assert(wait == 1000 && broker.host.empty() && !broker.event && broker.destroys == 1);
        broker.failure = FakeBroker::Failure::Start;
        break;
    case 15:
        assert(wait == 1000 && broker.host.empty() && !broker.event && broker.destroys == 2);
        broker.failure = FakeBroker::Failure::Subscribe;
        break;
    case 16:
        assert(wait == 1000 && broker.host == "ha" && broker.availability == "offline");
        broker.failure = FakeBroker::Failure::None;
        broker.failedTopic = "homeassistant/binary_sensor/test/filling/config";
        break;
    case 17:
        assert(wait == 1000 && broker.availability == "offline");
        broker.failedTopic = "homeassistant/sensor/test/programming/config";
        break;
    case 18:
        assert(wait == 1000 && broker.availability == "offline");
        broker.failedTopic = "brewpilot/test/availability";
        break;
    case 19:
        assert(wait == 1000 && broker.availability == "offline" && !broker.states);
        broker.failedTopic.clear();
        snapshotReady = true;
        break;
    case 20:
        assert(wait == 100 && broker.availability == "online" && broker.subscriptions == 5 && !broker.states);
        historyReady = true;
        break;
    case 21:
        assert(wait == 100 && broker.states == 1 && broker.lastState.find(R"("pump":"OFF")") != std::string::npos);
        assert(broker.lastState.find(R"("scale_mode":"Volumetric")") != std::string::npos);
        sendSetting("scale_mode", "Brew by weight");
        assert(network::takeCommand(command) && command.kind == network::Command::Kind::Mode && command.value == 1);
        // The firmware loop refuses legacy mode changes, so its committed snapshot does not change.
        fake::now += 999;
        break;
    case 22:
        assert(wait == 100 && broker.states == 1);
        ++fake::now;
        break;
    case 23:
        assert(wait == 100 && broker.states == 2 && broker.lastState.find(R"("scale_mode":"Volumetric")") != std::string::npos);
        snapshot.machine.flags = 2;
        break;
    case 24:
        assert(wait == 100 && broker.states == 3 && broker.lastState.find(R"("pump":"ON")") != std::string::npos);
        WiFi.available = false;
        break;
    case 25:
        assert(wait == 1000 && broker.states == 3);
        WiFi.available = true;
        broker.event(nullptr, nullptr, MQTT_EVENT_DISCONNECTED, nullptr);
        break;
    case 26:
        assert(wait == 1000 && broker.states == 3);
        network::pause(true);
        break;
    default:
        assert(wait == 250 && broker.host.empty() && WiFi.ssid.empty() && broker.states == 3);
        throw Finished{};
    }
    return false;
}

int main()
{
    network::Command command;
    network::processSettings(false);
    assert(!network::takeCommand(command));
    for (auto allocation : {QueueAllocation::Transfer, QueueAllocation::Settings, QueueAllocation::Commands})
    {
        failQueue = allocation;
        network::start(&service, "test");
        assert(!networkTask && service.characteristics.empty());
    }
    failQueue = QueueAllocation::None;
    failNetworkTask = true;
    network::start(&service, "test");
    assert(!networkTask && service.characteristics.empty());
    failNetworkTask = false;

    NimBLEService inactive;
    failRead = true;
    network::start(&inactive, "test");
    assert(networkTask && inactive.characteristics.size() == 2 && !saved.port && network::settingsUnreadable());
    failRead = false;
    const auto enabled = stored;
    stored = {};
    NimBLEService unconfigured;
    network::start(&unconfigured, "test");
    assert(!network::settingsUnreadable() && !saved.port);
    stored = {{99}, 1};
    NimBLEService corrupt;
    network::start(&corrupt, "test");
    assert(network::settingsUnreadable() && !saved.port && stored.bytes[0] == 99);
    stored = network::encode({});
    NimBLEService disabled;
    network::start(&disabled, "test");
    assert(networkTask && disabled.characteristics.size() == 2 && !saved.port && !network::settingsUnreadable());
    stored = enabled;
    network::start(&service, "test");
    assert(networkTask && service.characteristics.size() == 2 && saved.port == 1883);
    try { networkTask(nullptr); }
    catch (const Finished &)
    {
        return 0;
    }
    return 1;
}
