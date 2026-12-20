#include <NimBLEDevice.h>
#include <WiFi.h>
#include <mqtt_client.h>
#include "ble/Ble.h"
#include "network/Network.h"
#include "storage/PreferenceHelper.h"

backflush::Mailbox backflushMailbox;
void appLog(const char *, const char *, ...) {}
bool latestSnapshot(Published &) { return false; }
bool latestHistory(shots::Log &) { return false; }
static auto stored = network::encode({1883, "first", "password", "old", "u", "secret"});
static bool failRead;
static unsigned writes;
network::Packet PreferenceHelper::readNetwork() { return failRead ? network::Packet{} : stored; }
bool PreferenceHelper::writeNetwork(const network::Packet &packet)
{
    ++writes;
    stored = packet;
    return true;
}

namespace
{
struct Finished {};
network::Settings saved;

void testFailedRead(NimBLECharacteristic &setting)
{
    NimBLEConnInfo connection(1);
    constexpr uint8_t success = 0, storageError = 2;
    uint8_t id = 0;
    auto submit = [&](bool wifi, bool mqtt, uint8_t expected) {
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
    };
    failRead = true;
    submit(true, true, storageError);
    submit(true, false, storageError);
    submit(false, true, storageError);
    assert(!writes && !strcmp(saved.wifiPassword, "password") && !strcmp(saved.password, "secret"));
    failRead = false;
    submit(true, true, success);
    assert(writes == 1 && !strcmp(saved.wifiPassword, "password") && !strcmp(saved.password, "secret"));
    failRead = true;
    submit(false, false, success);
    assert(writes == 2 && !saved.wifiPassword[0] && !saved.password[0]);
    failRead = false;
}

void sendSetting(const char *key, const char *value)
{
    const auto topic = std::string("brewpilot/test/") + key + "/set";
    const int length = int(strlen(value));
    FakeEvent event{false, length, length, int(topic.size()), topic.c_str(), value};
    broker.event(nullptr, nullptr, MQTT_EVENT_DATA, &event);
}

void testCommandBurst()
{
    using namespace network;
    Command command;
    setCommandBusy(false, false);
    sendSetting("backflush", "8");
    assert(takeCommand(command) && command.value == 8);
    for (int i = 0; i < 4; ++i)
        sendSetting("backflush", "9");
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
    switch (step++)
    {
    case 0:
        *settings = saved;
        return true;
    case 1:
        assert(WiFi.ssid == "first" && broker.host == "old");
        testCommandBurst();
        network::pause(true);
        break;
    case 2:
    case 3:
        // A timeout must not fall through to the 30 s Wi-Fi retry during a long OTA.
        assert(wait > 0 && wait <= 1000 && WiFi.ssid.empty() && broker.host.empty());
        fake::now += 31000;
        break;
    case 4:
        assert(WiFi.starts == 1 && WiFi.ssid.empty() && broker.host.empty());
        *settings = {1883, "second", "", "new"};
        return true;
    case 5:
        assert(wait > 0 && wait <= 1000 && WiFi.starts == 1 && broker.host.empty());
        network::pause(false);
        break;
    case 6:
        assert(WiFi.starts == 2 && WiFi.ssid == "second" && broker.host == "new");
        network::pause(true);
        *settings = {};
        return true;
    default:
        assert(wait == portMAX_DELAY && WiFi.ssid.empty() && broker.host.empty());
        throw Finished{};
    }
    return false;
}

int main()
{
    NimBLEService service;
    network::start(&service, "test");
    assert(networkTask);
    try { networkTask(nullptr); }
    catch (const Finished &)
    {
        testFailedRead(*service.characteristics.front());
        return 0;
    }
    return 1;
}
