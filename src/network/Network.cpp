#include "Network.h"
#include "Settings.h"
#include "HomeAssistant.h"
#include "Log.h"
#include "ble/Ble.h"
#include "ble/NimBLE.h"
#include "storage/PreferenceHelper.h"
#include <WiFi.h>
#include <esp_timer.h>
#include <mqtt_client.h>

namespace network
{
namespace
{
enum class Link : uint8_t { Off, Wifi, Broker, Online };
std::atomic<Link> link{Link::Off};
std::atomic<uint8_t> cycles{0};
std::atomic<bool> paused{false};
std::atomic<QueueHandle_t> requests{nullptr};
QueueHandle_t configurations;
Transfer transfer;
struct Reply
{
    uint8_t id;
    backflush::Result result;
};
std::atomic<Reply> reply{Reply{}};

class NetworkSetting : public NimBLECharacteristic
{
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) override
    {
        const auto chunk = transfer.append(data, size);
        if (chunk == Chunk::More)
            return;
        if (chunk == Chunk::Invalid)
            reply.store({uint8_t(size >= 2 ? data[1] : 0), backflush::Result::Invalid});
        else if (!xQueueSend(requests.load(), &transfer, 0))
            reply.store({transfer.id, backflush::Result::Busy});
        transfer = {};
    }

    void readEvent(NimBLEConnInfo &) override
    {
        const auto last = reply.load();
        const uint8_t status[]{1, last.id, uint8_t(last.result), uint8_t(link.load())};
        setValue(status, sizeof(status));
    }

public:
    NetworkSetting() : NimBLECharacteristic("6E40000A-B5A3-F393-E0A9-E50E24DCCA9E",
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC) {}
};

// Lets the app prefill the form. Passwords never leave the machine.
class NetworkConfig : public NimBLECharacteristic
{
    void readEvent(NimBLEConnInfo &) override
    {
        Settings settings;
        PreferenceHelper::readNetwork().decode(settings, {});
        const auto packet = describe(settings);
        setValue(packet.bytes, packet.length);
    }

public:
    NetworkConfig() : NimBLECharacteristic("6E40000B-B5A3-F393-E0A9-E50E24DCCA9E",
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC) {}
};

std::string device, commandTopic, availability;
std::atomic<bool> connected{false}, announce{false};

void onMqttEvent(void *, esp_event_base_t, int32_t type, void *raw)
{
    const auto message = static_cast<esp_mqtt_event_handle_t>(raw);
    if (type == MQTT_EVENT_CONNECTED)
    {
        announce = true;
        connected = true;
        appLog("MQTT", "Broker connected");
    }
    else if (type == MQTT_EVENT_DISCONNECTED)
    {
        connected = false;
        appLog("MQTT", "Broker disconnected");
    }
    else if (type == MQTT_EVENT_DATA && !message->retain && message->data_len == message->total_data_len &&
             size_t(message->topic_len) == commandTopic.size() && !memcmp(message->topic, commandTopic.data(), commandTopic.size()))
    {
        if (const auto count = command(message->data, message->data_len))
            cycles = count;
    }
}

esp_mqtt_client_handle_t startBroker(const Settings &settings)
{
    esp_mqtt_client_config_t config{};
    config.broker.address.hostname = settings.host;
    config.broker.address.port = settings.port;
    config.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
    config.credentials.client_id = device.c_str();
    if (settings.username[0])
    {
        config.credentials.username = settings.username;
        config.credentials.authentication.password = settings.password;
    }
    config.session.last_will.topic = availability.c_str();
    config.session.last_will.msg = "offline";
    config.session.last_will.retain = true;
    config.session.keepalive = 30;
    config.network.timeout_ms = 3000;
    auto client = esp_mqtt_client_init(&config);
    if (client && (esp_mqtt_client_register_event(client, MQTT_EVENT_ANY, onMqttEvent, nullptr) != ESP_OK ||
                   esp_mqtt_client_start(client) != ESP_OK))
    {
        esp_mqtt_client_destroy(client);
        return nullptr;
    }
    return client;
}

struct Connection
{
    esp_mqtt_client_handle_t client = nullptr;
    Settings settings;
    uint32_t retry = 0, lastPublish = 0;
    std::array<uint8_t, 8> previous{};

    bool publishRetained(const char *topic, const char *payload) const
    {
        return connected && esp_mqtt_client_publish(client, topic, payload, 0, 0, true) >= 0;
    }

    void connectWifi()
    {
        WiFi.begin(settings.ssid, settings.wifiPassword);
        retry = millis();
    }

    void restart(bool held)
    {
        if (client)
        {
            publishRetained(availability.c_str(), "offline");
            esp_mqtt_client_destroy(client);
            client = nullptr;
            connected = false;
            cycles = 0;
        }
        WiFi.mode(WIFI_OFF);
        if (!settings.port || held)
        {
            link = Link::Off;
            appLog("WIFI", settings.port ? "Paused for the firmware update" : "Disabled");
            return;
        }
        appLog("WIFI", "Connecting");
        link = Link::Wifi;
        connectWifi();
    }

    bool ready()
    {
        if (!WiFi.isConnected())
        {
            if (link != Link::Wifi)
                appLog("WIFI", "Disconnected");
            link = Link::Wifi;
            if (millis() - retry >= 30000)
                connectWifi();
            return false;
        }
        if (link == Link::Wifi)
        {
            appLog("WIFI", "Connected");
            // Shot history records the wall clock once SNTP has set it.
            configTime(0, 0, "pool.ntp.org", "time.google.com");
        }
        if (!client)
            client = startBroker(settings);
        if (!connected)
        {
            link = Link::Broker;
            return false;
        }
        if (announce.exchange(false))
        {
            const auto publish = [this](const char *topic, const char *payload) { return publishRetained(topic, payload); };
            if (esp_mqtt_client_subscribe(client, commandTopic.c_str(), 0) < 0 ||
                !homeAssistant::discovery(device.c_str(), publish) || !publishRetained(availability.c_str(), "online"))
            {
                announce = true;
                return false;
            }
            lastPublish = millis() - 1000;
        }
        link = Link::Online;
        return true;
    }

    void publishState(const char *topic)
    {
        static Published latest; // Too large for this task's stack.
        if (!latestSnapshot(latest))
            return;
        const auto &machine = latest.machine;
        const auto &scaleStatus = latest.scale;
        // Send transitions promptly, but sample changing weights and pulse counters at 1 Hz.
        const auto count = backflushMailbox.read().count;
        const std::array<uint8_t, 8> current{machine.flags, machine.programming, machine.one.button,
            machine.two.button, machine.updatingFirmware, scaleStatus[3], scaleStatus[4], count};
        if (current == previous && millis() - lastPublish < 1000)
            return;
        previous = current;
        lastPublish = millis();
        const auto payload = homeAssistant::state(machine, scaleStatus, esp_timer_get_time() / 1000000, count);
        esp_mqtt_client_publish(client, topic, payload.c_str(), 0, 0, false);
    }
};

[[noreturn]] void run(void *)
{
    WiFi.persistent(false); // Only our single NVS record owns the credentials.
    const auto base = "brewpilot/" + device;
    availability = base + "/availability";
    commandTopic = base + "/backflush/set";
    const auto stateTopic = base + "/state";
    Connection connection;
    TickType_t wait = portMAX_DELAY;
    bool held = false;
    for (;;)
    {
        const bool reconfigured = xQueueReceive(configurations, &connection.settings, wait);
        const bool pauseRequested = paused.load();
        if (reconfigured || held != pauseRequested)
        {
            held = pauseRequested;
            connection.restart(held);
        }
        if (!connection.settings.port || held)
        {
            // Nothing to resume without settings; otherwise look for the end of the pause.
            wait = connection.settings.port ? pdMS_TO_TICKS(250) : portMAX_DELAY;
            continue;
        }
        if (!connection.ready())
        {
            wait = pdMS_TO_TICKS(1000);
            continue;
        }
        connection.publishState(stateTopic.c_str());
        wait = pdMS_TO_TICKS(100);
    }
}
} // namespace

void start(NimBLEService *service, const char *name)
{
    device = name;
    configurations = xQueueCreate(1, sizeof(Settings));
    auto queue = xQueueCreate(1, sizeof(Transfer));
    if (!queue || !configurations || xTaskCreatePinnedToCore(run, "network", 6144, nullptr, 1, nullptr, 0) != pdPASS)
        return;
    Settings settings;
    if (PreferenceHelper::readNetwork().decode(settings, {}) && settings.port)
        xQueueOverwrite(configurations, &settings);
    requests = queue;
    service->addCharacteristic(new NetworkSetting());
    service->addCharacteristic(new NetworkConfig());
}

void disconnected() { transfer = {}; }
void pause(bool value) { paused = value; }
uint8_t takeCycles() { return cycles.exchange(0); }

void processSettings(bool busy)
{
    using backflush::Result;
    const auto queue = requests.load();
    Transfer request;
    if (!queue || !xQueueReceive(queue, &request, 0))
        return;
    Settings saved, settings;
    PreferenceHelper::readNetwork().decode(saved, {});
    if (!request.packet.decode(settings, saved))
        reply.store({request.id, Result::Invalid});
    else if (busy)
        reply.store({request.id, Result::Busy});
    else if (!PreferenceHelper::writeNetwork(encode(settings)))
        reply.store({request.id, Result::StorageError});
    else
    {
        xQueueOverwrite(configurations, &settings);
        reply.store({request.id, Result::Saved});
    }
}
} // namespace network
