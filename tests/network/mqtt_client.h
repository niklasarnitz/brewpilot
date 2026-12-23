#pragma once

#include <cassert>
#include <cstdint>
#include <map>
#include <string>
#include "esp_crt_bundle.h"

enum { MQTT_EVENT_ANY, MQTT_EVENT_CONNECTED, MQTT_EVENT_DISCONNECTED, MQTT_EVENT_DATA };
constexpr int MQTT_TRANSPORT_OVER_TCP = 1, MQTT_TRANSPORT_OVER_SSL = 2;
using esp_event_base_t = const char *;
struct FakeEvent
{
    bool retain;
    int data_len, total_data_len, topic_len;
    const char *topic, *data;
};
using esp_mqtt_event_handle_t = FakeEvent *;
struct esp_mqtt_client_config_t
{
    struct
    {
        struct { const char *hostname; int port, transport; } address;
        struct { esp_err_t (*crt_bundle_attach)(void *); bool skip_cert_common_name_check; } verification;
    } broker;
    struct { const char *client_id, *username; struct { const char *password; } authentication; } credentials;
    struct { struct { const char *topic, *msg; bool retain; } last_will; int keepalive; bool disable_clean_session; } session;
    struct { int timeout_ms; } network;
    struct { int priority, stack_size; } task;
};

struct FakeBroker
{
    enum class Failure { None, Init, Register, Start, Subscribe };
    Failure failure = Failure::None;
    unsigned subscriptions = 0, destroys = 0, states = 0;
    unsigned configs = 0, details = 0, diagnostics = 0;
    std::string failedTopic, reconnectAfterTopic, lastState, lastDetails, lastDiagnostics, availability;
    std::map<std::string, std::string> discovery;
    std::string firmwareState, firmwareStatus;
    std::string host;
    unsigned plainClients = 0, tlsClients = 0;
    esp_err_t (*attachTrust)(void *) = nullptr;
    bool hostnameMatches = true;
    mbedtls_x509_crt certificate{{2000, 1, 1, 0, 0, 0}, {2099, 12, 31, 23, 59, 59}};
    void (*event)(void *, esp_event_base_t, int32_t, void *);

    void connect()
    {
        mbedtls_ssl_config config;
        uint32_t flags = hostnameMatches ? 0 : 1;
        const bool verified = !attachTrust ||
            (attachTrust(&config) == ESP_OK && config.verify &&
             config.verify(config.context, &certificate, 0, &flags) == ESP_OK && !flags);
        event(nullptr, nullptr, verified ? MQTT_EVENT_CONNECTED : MQTT_EVENT_DISCONNECTED, nullptr);
    }
};
inline FakeBroker broker;
using esp_mqtt_client_handle_t = FakeBroker *;
inline FakeBroker *esp_mqtt_client_init(const esp_mqtt_client_config_t *config)
{
    assert(broker.host.empty());
    assert(config->task.priority == 1); // MQTT setup and TLS must not outrank the control loop.
    assert(!config->session.disable_clean_session);
    if (broker.failure == FakeBroker::Failure::Init)
        return nullptr;
    broker.host = config->broker.address.hostname;
    broker.attachTrust = config->broker.verification.crt_bundle_attach;
    if (config->broker.address.transport == MQTT_TRANSPORT_OVER_SSL)
    {
        assert(broker.attachTrust && !config->broker.verification.skip_cert_common_name_check);
        assert(!config->task.stack_size); // The SDK default leaves room for the handshake.
        ++broker.tlsClients;
    }
    else
    {
        assert(config->broker.address.transport == MQTT_TRANSPORT_OVER_TCP && !broker.attachTrust);
        assert(config->task.stack_size == 4096);
        ++broker.plainClients;
    }
    return &broker;
}
inline int esp_mqtt_client_register_event(FakeBroker *client, int, decltype(FakeBroker::event) event, void *)
{
    if (client->failure == FakeBroker::Failure::Register)
        return -1;
    client->event = event;
    return ESP_OK;
}
inline int esp_mqtt_client_start(FakeBroker *client)
{
    if (client->failure == FakeBroker::Failure::Start)
        return -1;
    client->connect();
    return ESP_OK;
}
inline void esp_mqtt_client_destroy(FakeBroker *client)
{
    ++client->destroys;
    client->host.clear();
    client->event = nullptr;
}
inline int esp_mqtt_client_subscribe(FakeBroker *client, const char *topic, int qos)
{
    assert(std::string(topic) == "brewpilot/test/+/set");
    assert(qos == 0);
    ++client->subscriptions;
    return client->failure == FakeBroker::Failure::Subscribe ? -1 : 0;
}
inline int esp_mqtt_client_publish(FakeBroker *client, const char *topic, const char *payload, int length, int, bool retained)
{
    if (client->failedTopic == topic)
        return -1;
    if (std::string(topic) == "brewpilot/test/state")
    {
        assert(!retained);
        ++client->states;
        client->lastState = payload;
    }
    else if (std::string(topic) == "brewpilot/test/maintenance")
    {
        assert(!retained && length > 0);
        ++client->details;
        client->lastDetails.assign(payload, length);
    }
    else if (std::string(topic) == "brewpilot/test/diagnostics")
    {
        assert(retained && length > 0 && std::string_view(payload, length).find("diagnostic_history") != std::string_view::npos);
        ++client->diagnostics;
        client->lastDiagnostics.assign(payload, length);
    }
    else
    {
        assert(retained);
        if (std::string(topic) == "brewpilot/test/availability")
            client->availability = payload;
        else if (std::string_view(topic) == "brewpilot/test/firmware/state")
            client->firmwareState = payload;
        else if (std::string_view(topic) == "brewpilot/test/firmware/status")
            client->firmwareStatus = payload;
        else
        {
            ++client->configs;
            client->discovery[topic] = payload;
            if (client->reconnectAfterTopic == topic)
            {
                client->reconnectAfterTopic.clear();
                client->event(nullptr, nullptr, MQTT_EVENT_DISCONNECTED, nullptr);
                client->connect();
            }
        }
    }
    return 0;
}
