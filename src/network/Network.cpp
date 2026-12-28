#include "Network.h"
#include "Settings.h"
#include "HomeAssistant.h"
#include "network/HomeAssistantUpdate.h"
#include "Log.h"
#include "ble/NimBLE.h"
#include "ota/ReleaseService.h"
#include "protocol/Published.h"
#include "storage/Diagnostics.h"
#include "storage/PreferenceHelper.h"
#include "storage/RetryDelay.h"
#include <atomic>
#include <algorithm>
#include <WiFi.h>
#include <cstdio>
#include <ctime>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_sntp.h>
#include <esp_timer.h>
#include <memory>
#include <mqtt_client.h>
#include <mutex>
#include <sys/time.h>
#include <utility>

// The pinned ESP-IDF bundle exports its chain verifier, but its prebuilt mbedTLS
// omits validity-date checks. Wrap that verifier rather than replacing trust checks.
extern "C" int esp_crt_verify_callback(void *, mbedtls_x509_crt *, int, uint32_t *);

namespace network
{
namespace
{
constexpr auto networkSettingId = "6E40000A-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto networkConfigId = "6E40000B-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto networkTlsIssueId = "6E400011-B5A3-F393-E0A9-E50E24DCCA9E";

enum class Link : uint8_t { Off, Wifi, Broker, Online };
enum class TlsIssue : uint8_t { None = 0, Clock = 1, Dates = 2, Certificate = 3, TrustBundle = 4 };
std::atomic<Link> link{Link::Off};
std::atomic<TlsIssue> tlsIssue{TlsIssue::None};
constexpr int commandDepth = 4;
struct QueuedCommand
{
    Command command;
    uint32_t epoch;
    uint32_t generation;
    uint32_t connection;
};
// Settings from MQTT cross three tasks. Each counter catches something that changed on the way,
// even if it looks the same again now.
//
// Counter           | Changes when                        | Changed by         | Blocks
// savedGeneration   | network settings are saved          | machine loop       | nothing itself; the next two compare with it
// clientGeneration  | a broker client starts              | network task       | commands from a client with older settings
// appliedGeneration | the connection restarts             | network task       | showing the app the old connection's status
// cancelEpoch       | water starts or ends                | machine loop       | CancelArm sent before the change
// settingEpoch      | water or programming starts or ends | machine loop       | other commands sent before the change
// connectionEpoch   | the broker connects or disconnects  | MQTT, network task | commands and messages of an earlier session
// actionSerial      | a destructive action is confirmed   | MQTT task          | using the same confirmation twice
//
// cancelEpoch and settingEpoch: odd while busy, which refuses commands right away.
// connectionEpoch: odd while connected.
// ReleaseService.cpp has three more for updates.
std::atomic<uint32_t> savedGeneration{0};
std::atomic<uint32_t> clientGeneration{0};
std::atomic<uint32_t> appliedGeneration{0};
std::atomic<uint32_t> cancelEpoch{1};
std::atomic<uint32_t> settingEpoch{1};
std::atomic<uint32_t> connectionEpoch{0};
std::atomic<uint32_t> actionSerial{0};
QueueHandle_t commands;
std::atomic<bool> paused{false};
std::atomic<bool> wifiDisconnected{false};
// Machine loop only.
bool configPending = false; // The network task still waits for the stored settings.
RetryDelay configRetry;
std::atomic<QueueHandle_t> requests{nullptr};
QueueHandle_t configurations;
Transfer transfer;
using Read = PreferenceHelper::Read;
struct Reply
{
    uint8_t id;
    CommandResult result; // On the BLE wire, too.
};
std::atomic<Reply> reply{Reply{}};

Read loadSettings(Settings &settings)
{
    Read read;
    const auto packet = PreferenceHelper::readNetwork(&read);
    if (read == Read::Loaded && !packet.decode(settings))
        read = Read::Unreadable;
    if (read != Read::Loaded)
        settings = {}; // Never merge passwords from a partially decoded record.
    if (read == Read::Unreadable)
        read = PreferenceHelper::dropNetwork();
    if (read == Read::Unavailable)
        configRetry.start();
    else
        configRetry.clear();
    return read;
}

void applyStored(Read read, Settings &settings)
{
    if (!configPending || read == Read::Unavailable)
        return;
    configPending = false;
    settings.generation = savedGeneration.load();
    xQueueOverwrite(configurations, &settings); // Empty means confirmed disabled, distinct from a pending read.
}

class NetworkSetting : public NimBLECharacteristic
{
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) override
    {
        const auto chunk = transfer.append(data, size);
        if (chunk == Chunk::More)
            return;
        if (chunk == Chunk::Invalid)
            reply.store({uint8_t(size >= 2 ? data[1] : 0), CommandResult::Invalid});
        else if (!xQueueSend(requests.load(), &transfer, 0))
            reply.store({transfer.id, CommandResult::Busy});
        transfer = {};
    }

    void readEvent(NimBLEConnInfo &) override
    {
        const auto last = reply.load();
        const auto applied = appliedGeneration.load();
        const auto current = link.load();
        const auto reported = applied == savedGeneration.load() ? current : Link::Wifi;
        const uint8_t status[]{1, last.id, uint8_t(last.result), uint8_t(reported)};
        setValue(status, sizeof(status));
    }

public:
    NetworkSetting() : NimBLECharacteristic(networkSettingId,
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC) {}
};

// Lets the app prefill the form. Passwords never leave the machine.
class NetworkConfig : public NimBLECharacteristic
{
    void readEvent(NimBLEConnInfo &) override
    {
        Settings settings;
        PreferenceHelper::Read read;
        const auto stored = PreferenceHelper::readNetwork(&read);
        if (!stored.decode(settings) && read != PreferenceHelper::Read::Missing)
        {
            // An inaccessible or corrupt record is not an empty network configuration.
            const uint8_t unavailable[]{0};
            setValue(unavailable, sizeof(unavailable));
            return;
        }
        const auto packet = describe(settings);
        setValue(packet.bytes, packet.length);
    }

public:
    NetworkConfig() : NimBLECharacteristic(networkConfigId,
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC) {}
};

// Keep the original four-byte settings acknowledgement readable by older apps.
class NetworkTlsIssue : public NimBLECharacteristic
{
    void readEvent(NimBLEConnInfo &) override
    {
        const auto applied = appliedGeneration.load();
        const auto issue = tlsIssue.load();
        const auto status = uint8_t(applied == savedGeneration.load() ? issue : TlsIssue::None);
        setValue(&status, sizeof(status));
    }

public:
    NetworkTlsIssue() : NimBLECharacteristic(networkTlsIssueId,
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC) {}
};

std::string device;
std::string displayName; // Written only by the machine loop, which therefore reads it without the lock.
std::mutex nameLock;
RetryDelay nameRetry; // Machine loop only.
std::atomic<bool> nameChanged{false};
std::string commandPrefix;
std::string availability;
std::atomic<bool> sampleDetails{false};
QueueHandle_t details;

void loadName()
{
    std::string stored;
    if (PreferenceHelper::readMachineName(stored) == Read::Unavailable)
    {
        appLog("Network", "Could not load saved display name");
        nameRetry.start();
        if (!displayName.empty())
            return; // Keep the last known name.
    }
    else
        nameRetry.clear();
    const auto &resolved = stored.empty() ? device : stored;
    if (displayName == resolved)
        return;
    std::lock_guard guard(nameLock);
    displayName = resolved;
    nameChanged = true;
}

auto actionTicket(uint32_t connection, uint32_t serial)
{
    // First use follows MQTT setup with Wi-Fi up, when ESP RNG has a live entropy source.
    static const std::array bootNonce{esp_random(), esp_random()};
    std::array<char, 33> ticket{};
    snprintf(ticket.data(), ticket.size(), "%08lx%08lx%08lx%08lx", static_cast<unsigned long>(bootNonce[0]),
             static_cast<unsigned long>(bootNonce[1]), static_cast<unsigned long>(connection), static_cast<unsigned long>(serial));
    return ticket;
}

bool destructiveKey(std::string_view key)
{
    return key.substr(0, 6) == "reset_" || key == "clear_diagnostics" ||
           key.substr(0, 13) == "confirm_mode_" || key.substr(0, 13) == "clear_target_";
}

void queueSetting(const esp_mqtt_event_handle_t message)
{
    const auto connection = connectionEpoch.load();
    const auto generation = clientGeneration.load();
    if (!(connection & 1) || paused.load() || generation != savedGeneration.load())
        return;
    const auto cancel = cancelEpoch.load();
    const auto settings = settingEpoch.load();
    const auto key = homeAssistant::topicKey({message->topic, size_t(message->topic_len)}, commandPrefix);
    if (key.empty())
        return;
    std::string_view value{message->data_len ? message->data : "", size_t(message->data_len)};
    if (key == homeAssistant::firmware::installKey)
        return releaseService::mqttInstall(value);
    const bool destructive = destructiveKey(key);
    if (destructive)
    {
        const auto ticket = actionTicket(connection, actionSerial.load());
        const auto size = ticket.size() - 1;
        if (value.size() <= size || value[size] != ':' || value.substr(0, size) != ticket.data())
        {
            appLog("MQTT", "Setting %s ignored; confirmation outdated", key.c_str());
            return;
        }
        value.remove_prefix(size + 1);
    }
    const auto setting = homeAssistant::command(key, value.data(), value.size());
    const QueuedCommand queued{setting, setting.kind == Command::Kind::CancelArm ? cancel : settings, generation, connection};
    if (setting.kind == Command::Kind::None)
    {
        appLog("MQTT", "Setting %s ignored; not a valid value", key.c_str());
        return;
    }
    // MQTT invokes these callbacks serially. A valid press spends the ticket even if busy or the queue is full.
    if (destructive)
        ++actionSerial;
    if (queued.epoch & 1)
    {
        appLog("MQTT", "Setting %s ignored; machine busy", key.c_str());
        return;
    }
    if (!xQueueSend(commands, &queued, 0))
        appLog("MQTT", "Setting %s dropped; machine busy", key.c_str());
}

void onMqttEvent(void *, esp_event_base_t, int32_t type, void *raw)
{
    const auto message = static_cast<esp_mqtt_event_handle_t>(raw);
    if (type == MQTT_EVENT_CONNECTED)
    {
        tlsIssue = TlsIssue::None;
        releaseService::resetMqtt();
        connectionEpoch = (connectionEpoch.load() | 1u) + 2;
        appLog("MQTT", "Broker connected");
    }
    else if (type == MQTT_EVENT_DISCONNECTED)
    {
        connectionEpoch.fetch_and(~1u);
        releaseService::resetMqtt();
        appLog("MQTT", "Broker disconnected");
    }
    else if (type == MQTT_EVENT_DATA && !message->retain && message->data_len == message->total_data_len)
        queueSetting(message);
}

int verifyBrokerCertificate(void *context, mbedtls_x509_crt *cert, int depth, uint32_t *flags)
{
    const auto date = [](const mbedtls_x509_time &t) {
        return std::array{t.year, t.mon, t.day, t.hour, t.min, t.sec};
    };
    const auto now = diagnostics::synchronizedTime();
    std::tm utc{};
    if (now <= 0 || !gmtime_r(&now, &utc))
    {
        tlsIssue = TlsIssue::Clock;
        appLog("MQTT", "TLS needs a synchronized clock");
        return MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
    }
    const std::array current{utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec};
    if (current < date(cert->valid_from) || current > date(cert->valid_to))
    {
        tlsIssue = TlsIssue::Dates;
        appLog("MQTT", "TLS certificate outside its validity dates");
        return MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
    }
    const auto result = esp_crt_verify_callback(context, cert, depth, flags);
    if (result != ESP_OK || *flags)
    {
        tlsIssue = TlsIssue::Certificate;
        appLog("MQTT", "TLS certificate verification failed");
    }
    return result;
}

esp_err_t attachBrokerTrust(void *config)
{
    const auto result = esp_crt_bundle_attach(config);
    if (result == ESP_OK)
        mbedtls_ssl_conf_verify(static_cast<mbedtls_ssl_config *>(config), verifyBrokerCertificate, nullptr);
    else
    {
        tlsIssue = TlsIssue::TrustBundle;
        appLog("MQTT", "TLS trust bundle unavailable");
    }
    return result;
}

esp_mqtt_client_handle_t startBroker(const Settings &settings)
{
    constexpr int plainStackBytes = 4096; // About 2 KB used. TLS handshakes keep the SDK default of 6 KB.
    // The previous client and its callbacks have stopped. A newer save may already be pending.
    clientGeneration = settings.generation;
    esp_mqtt_client_config_t config{};
    config.broker.address.hostname = settings.host;
    config.broker.address.port = settings.port;
    config.broker.address.transport = settings.tls ? MQTT_TRANSPORT_OVER_SSL : MQTT_TRANSPORT_OVER_TCP;
    if (settings.tls)
        config.broker.verification.crt_bundle_attach = attachBrokerTrust;
    config.credentials.client_id = device.c_str();
    if (settings.username[0])
    {
        config.credentials.username = settings.username;
        config.credentials.authentication.password = settings.password;
    }
    config.session.last_will.topic = availability.c_str();
    config.session.last_will.msg = "offline";
    config.session.last_will.retain = true;
    config.session.disable_clean_session = false; // Drop broker-side subscriptions and queued deliveries on reconnect.
    config.session.keepalive = 30;
    config.network.timeout_ms = 3000;
    config.task.priority = 1; // The SDK default (5) can preempt the Arduino control loop during TLS handshakes.
    if (!settings.tls)
        config.task.stack_size = plainStackBytes;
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
    uint32_t retry = 0;
    uint32_t lastPublish = 0;
    uint32_t announcedConnection = 0;
    uint32_t announcedSerial = 0;
    uint32_t announcedRevision = 0;
    bool fullDiscoveryPending = false;
    time_t boot = 0;
    std::string name;
    struct Sample
    {
        std::string last;
        uint32_t sentAt = 0;
    } detailsState;
    struct
    {
        bool sent = false;
        bool skipped = false;
        uint32_t hash = 0;
    } diagnosticState; // A hash instead of a copy: a full journal takes several kilobytes.
    std::array<uint8_t, 12> previous{};
    releaseService::Publication publishedFirmware;

    bool publishRetained(const char *topic, const char *payload) const
    {
        return (connectionEpoch.load() & 1) && esp_mqtt_client_publish(client, topic, payload, 0, 0, true) >= 0;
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
            connectionEpoch.fetch_and(~1u);
            esp_mqtt_client_destroy(client);
            client = nullptr;
            connectionEpoch.fetch_and(~1u);
            releaseService::resetMqtt();
            xQueueReset(commands);
        }
        tlsIssue = TlsIssue::None;
        WiFi.mode(WIFI_OFF);
        if (!settings.ssid[0] || held)
        {
            link = Link::Off;
            appLog("WIFI", settings.ssid[0] ? "Paused for the firmware update" : "Disabled");
            return;
        }
        appLog("WIFI", "Connecting");
        link = Link::Wifi;
        connectWifi();
    }

    bool wifiReady()
    {
        // The event also catches a disconnect and reconnect between network task polls.
        if (wifiDisconnected.exchange(false))
            releaseService::poll(false, false, attachBrokerTrust);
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
            if (esp_sntp_enabled())
                esp_sntp_stop();
            esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
            esp_sntp_setservername(0, "pool.ntp.org");
            esp_sntp_setservername(1, "time.google.com");
            esp_sntp_setservername(2, nullptr);
            esp_sntp_init();
            link = settings.port ? Link::Broker : Link::Online;
        }
        return true;
    }

    bool publishFirmware(bool announceUpdate, uint32_t connection)
    {
        const auto update = releaseService::mqttStatus();
        const auto publish = [this, connection](const char *topic, const char *payload) {
            return connection == connectionEpoch.load() && publishRetained(topic, payload);
        };
        using namespace homeAssistant::firmware;
        if ((announceUpdate || update.ticket != publishedFirmware.ticket) &&
            !discovery(device, name, availability, update.ticket, publish))
            return false;
        const auto base = commandPrefix.substr(0, commandPrefix.size() - 1);
        if ((announceUpdate || update.state != publishedFirmware.state) &&
            !publish((base + stateSuffix).c_str(), update.state.c_str()))
            return false;
        if ((announceUpdate || update.attributes != publishedFirmware.attributes) &&
            !publish((base + attributesSuffix).c_str(), update.attributes.c_str()))
            return false;
        publishedFirmware = update;
        return true;
    }

    bool brokerReady(const std::string &subscription)
    {
        // Memory doesn't allow two TLS connections. Only a plain broker connection shows the install progress.
        if (!settings.port || (settings.tls && releaseService::installing()))
            return false;
        if (!client)
            client = startBroker(settings);
        const auto connection = connectionEpoch.load();
        if (!(connection & 1))
        {
            link = Link::Broker;
            return false;
        }
        const bool reconnect = connection != announcedConnection;
        fullDiscoveryPending |= nameChanged.exchange(false);
        const auto serial = actionSerial.load();
        Published latest;
        const auto revision = latestSnapshot(latest) ? latest.doseFreshness : announcedRevision;
        if (reconnect || fullDiscoveryPending || serial != announcedSerial || revision != announcedRevision)
        {
            const bool full = reconnect || fullDiscoveryPending;
            if (full)
            {
                std::lock_guard guard(nameLock);
                name = displayName;
            }
            const auto ticket = actionTicket(connection, serial);
            const auto publish = [this, connection](const char *topic, const char *payload) {
                return connection == connectionEpoch.load() && publishRetained(topic, payload);
            };
            if (reconnect && esp_mqtt_client_subscribe(client, subscription.c_str(), 0) < 0)
                return false;
            const auto scope = serial != announcedSerial ? homeAssistant::Discovery::Ticket : homeAssistant::Discovery::Revision;
            const bool discovered = full ? homeAssistant::discovery(device.c_str(), name.c_str(), publish, ticket.data(), revision)
                                         : homeAssistant::discoverDetails(device, name, publish, ticket.data(), revision, scope);
            if (!discovered || (full && !publishFirmware(true, connection)) || (reconnect && !publish(availability.c_str(), "online")))
                return false;
            fullDiscoveryPending = false;
            announcedConnection = connection;
            announcedSerial = serial;
            announcedRevision = revision;
            if (reconnect)
            {
                lastPublish = millis() - 1000;
                detailsState.last.clear();
                diagnosticState.sent = false;
            }
        }
        else
            publishFirmware(false, connection);
        link = Link::Online;
        return true;
    }

    void publishState(const char *topic)
    {
        Published latest;
        if (!latestSnapshot(latest))
            return;
        const auto &machine = latest.machine;
        const auto &activity = latest.activity;
        // Send transitions promptly, but sample changing weights and pulse counters at 1 Hz.
        const std::array<uint8_t, 12> current{machine.flags, machine.programming, machine.one.button,
            machine.two.button, machine.updatingFirmware, uint8_t(latest.mode),
            uint8_t(activity.groups[0].link), uint8_t(activity.groups[1].link),
            uint8_t(activity.groups[0].phase), uint8_t(activity.groups[1].phase),
            uint8_t(latest.doseFreshness), uint8_t(latest.shot.seq)};
        if (current == previous && millis() - lastPublish < 1000)
            return;
        previous = current;
        lastPublish = millis();
        const auto uptimeUs = esp_timer_get_time();
        if (!boot)
        {
            timeval now{};
            gettimeofday(&now, nullptr);
            boot = homeAssistant::bootTime(int64_t(now.tv_sec) * 1000000 + now.tv_usec, uptimeUs);
        }
        const auto payload = homeAssistant::state(machine, latest.mode, latest.targets, activity, latest.shot,
                                                  uptimeUs / 1000000, latest.names, boot);
        esp_mqtt_client_publish(client, topic, payload.c_str(), 0, 0, false);
    }

    void publishSample(const char *topic, std::string &payload, Sample &sample) const
    {
        const auto now = millis();
        if ((payload != sample.last || now - sample.sentAt >= 60000) &&
            esp_mqtt_client_publish(client, topic, payload.c_str(), int(payload.size()), 0, false) >= 0)
        {
            payload.swap(sample.last);
            sample.sentAt = now;
        }
    }

    // Retained, so new subscribers get the journal without repeats that need a large block of memory.
    void publishDiagnostics(const char *topic, const diagnostics::Log &log)
    {
        size_t size = 0;
        uint32_t hash = 2166136261u; // FNV-1a
        homeAssistant::diagnosticState(log, [&](std::string_view part) {
            size += part.size();
            for (const char c : part)
                hash = (hash ^ uint8_t(c)) * 16777619u;
        });
        if (diagnosticState.sent && hash == diagnosticState.hash)
            return;
        // Exceptions are off, so a failed new or string growth would abort. The next sample retries.
        const std::unique_ptr<char, decltype(&heap_caps_free)> payload(
            static_cast<char *>(heap_caps_malloc(size, MALLOC_CAP_8BIT)), heap_caps_free);
        if (!payload)
        {
            if (!std::exchange(diagnosticState.skipped, true))
                appLog("MQTT", "Diagnostic history skipped; no %u byte block free", unsigned(size));
            return;
        }
        diagnosticState.skipped = false;
        homeAssistant::diagnosticState(log, [out = payload.get()](std::string_view part) mutable {
            out = std::copy(part.begin(), part.end(), out);
        });
        if (esp_mqtt_client_publish(client, topic, payload.get(), int(size), 0, true) >= 0)
        {
            diagnosticState.sent = true;
            diagnosticState.hash = hash;
        }
    }

    void publishDetails(const char *topic, const char *diagnosticTopic)
    {
        static homeAssistant::Details snapshot; // Keep the journal off the network task stack.
        if (xQueueReceive(details, &snapshot, 0))
        {
            static std::string payload;
            homeAssistant::detailsState(snapshot, payload, name);
            publishSample(topic, payload, detailsState);
            publishDiagnostics(diagnosticTopic, snapshot.diagnostics);
        }
    }
};

[[noreturn]] void run(void *)
{
    WiFi.persistent(false); // Only our single NVS record owns the credentials.
    WiFi.onEvent([](arduino_event_id_t) { wifiDisconnected = true; }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    const auto base = "brewpilot/" + device;
    availability = base + "/availability";
    commandPrefix = base + "/";
    const auto subscription = base + "/+/set";
    const auto stateTopic = base + "/state";
    const auto detailsTopic = base + "/maintenance";
    const auto diagnosticTopic = base + "/diagnostics";
    Connection connection;
    uint32_t lastSample = millis() - 1000;
    TickType_t wait = pdMS_TO_TICKS(250);
    bool held = false;
    for (;;)
    {
        const bool reconfigured = xQueueReceive(configurations, &connection.settings, wait);
        const bool pauseRequested = paused.load();
        if (reconfigured || held != pauseRequested)
        {
            held = pauseRequested;
            releaseService::poll(false, false, attachBrokerTrust);
            connection.restart(held);
            appliedGeneration = connection.settings.generation;
        }
        if (!connection.settings.ssid[0] || held)
        {
            releaseService::poll(false, false, attachBrokerTrust);
            if (reconfigured || held)
                releaseService::skipCheck();
            wait = pdMS_TO_TICKS(250);
            continue;
        }
        const bool wifi = connection.wifiReady();
        releaseService::poll(wifi, diagnostics::synchronizedTime() > 0, attachBrokerTrust);
        if (releaseService::checking())
        {
            wait = pdMS_TO_TICKS(100); // The broker connection needs memory too.
            continue;
        }
        if (!wifi || !connection.brokerReady(subscription))
        {
            wait = pdMS_TO_TICKS(1000);
            continue;
        }
        connection.publishState(stateTopic.c_str());
        connection.publishDetails(detailsTopic.c_str(), diagnosticTopic.c_str());
        const auto now = millis();
        if (now - lastSample >= 1000)
        {
            sampleDetails = true;
            lastSample = now;
        }
        wait = pdMS_TO_TICKS(100);
    }
}
} // namespace

void start(const char *name)
{
    device = name;
    loadName();
    configurations = xQueueCreate(1, sizeof(Settings));
    commands = xQueueCreate(commandDepth, sizeof(QueuedCommand));
    details = xQueueCreate(1, sizeof(homeAssistant::Details));
    auto queue = xQueueCreate(1, sizeof(Transfer));
    if (!queue || !configurations || !commands || !details ||
        xTaskCreatePinnedToCore(run, "network", 8192, nullptr, 1, nullptr, 0) != pdPASS)
    {
        for (auto allocated : {queue, configurations, commands, details})
            if (allocated)
                vQueueDelete(allocated);
        configurations = commands = details = nullptr;
        appLog("Network", "Could not start network task");
        return;
    }
    Settings settings;
    configPending = true;
    const auto stored = loadSettings(settings);
    applyStored(stored, settings);
    requests = queue;
}

std::array<NimBLECharacteristic *, 3> characteristics()
{
    if (!requests.load())
        return {};
    return {new NetworkSetting(), new NetworkConfig(), new NetworkTlsIssue()};
}

bool detailsRequested() { return sampleDetails.exchange(false); }
void publishDetails(const homeAssistant::Details &snapshot)
{
    if (requests.load())
        xQueueOverwrite(details, &snapshot);
}

std::string_view displayedName() { return nameRetry.pending() ? std::string_view{} : displayName; }

CommandResult setDisplayName(std::string_view name, bool busy)
{
    if (!DoseSettings::validName(name))
        return CommandResult::Invalid;
    if (busy)
        return CommandResult::Busy;
    if (nameRetry.pending())
        return CommandResult::StorageError;
    if (name.find_first_not_of(' ') == std::string_view::npos)
        name = {};
    const auto resolved = name.empty() ? std::string_view(device) : name;
    if (displayName == resolved)
        return CommandResult::Ok;
    PreferenceHelper::writeMachineName(name);
    loadName(); // A failed write may have replaced the record anyway.
    return displayName == resolved ? CommandResult::Ok : CommandResult::StorageError;
}

void disconnected() { transfer = {}; }
void pause(bool value) { paused = value; }
bool settingsUnreadable() { return configRetry.pending(); }
void setCommandAccess(CommandAccess access)
{
    if ((cancelEpoch.load() & 1) != remoteDisarmBlocked(access))
        ++cancelEpoch;
    if ((settingEpoch.load() & 1) != editsBlocked(access))
        ++settingEpoch;
}

bool takeCommand(Command &command)
{
    // start() publishes requests only after initializing both queues.
    if (!requests.load())
        return false;
    QueuedCommand queued;
    for (int i = 0; i < commandDepth && xQueueReceive(commands, &queued, 0) == pdTRUE; ++i)
    {
        const auto kind = queued.command.kind;
        const auto &epoch = kind == Command::Kind::CancelArm ? cancelEpoch : settingEpoch;
        if (!paused.load() && queued.connection == connectionEpoch.load() &&
            queued.generation == savedGeneration.load() && queued.epoch == epoch.load())
        {
            command = queued.command;
            return true;
        }
        appLog("MQTT", "Setting dropped; machine or connection changed");
    }
    return false;
}

void processSettings(bool busy)
{
    if (!busy && nameRetry.due())
        loadName();
    const auto queue = requests.load();
    if (!queue)
        return;
    Transfer received;
    const bool edit = xQueueReceive(queue, &received, 0);
    if (busy)
    {
        // Loading can delete an unreadable record, so wait until the machine is idle.
        if (edit)
            reply.store({received.id, CommandResult::Busy});
        return;
    }
    if (!edit && !configRetry.due())
        return;
    Settings saved;
    Settings settings;
    const auto stored = loadSettings(saved);
    if (!edit)
        return applyStored(stored, saved);
    bool missingSaved;
    if (!received.packet.decode(settings, &saved, &missingSaved))
    {
        reply.store({received.id, missingSaved ? CommandResult::StorageError : CommandResult::Invalid});
        applyStored(stored, saved); // A rejected edit can be the first successful read.
    }
    else if (stored == Read::Unavailable || !PreferenceHelper::writeNetwork(encode(settings)))
    {
        if (configPending)
            configRetry.start(); // The write may have replaced the startup snapshot.
        reply.store({received.id, CommandResult::StorageError});
    }
    else
    {
        configPending = false; // The edit replaces the stored settings.
        settings.generation = ++savedGeneration;
        releaseService::resetMqtt();
        xQueueOverwrite(configurations, &settings);
        reply.store({received.id, CommandResult::Ok});
    }
}
} // namespace network
