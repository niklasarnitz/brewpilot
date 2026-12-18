#pragma once

#include <cassert>
#include <cstdint>
#include <string>

enum { MQTT_EVENT_ANY, MQTT_EVENT_CONNECTED, MQTT_EVENT_DISCONNECTED, MQTT_EVENT_DATA };
constexpr int ESP_OK = 0, MQTT_TRANSPORT_OVER_TCP = 1;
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
    struct { struct { const char *hostname; int port, transport; } address; } broker;
    struct { const char *client_id, *username; struct { const char *password; } authentication; } credentials;
    struct { struct { const char *topic, *msg; bool retain; } last_will; int keepalive; } session;
    struct { int timeout_ms; } network;
};

struct FakeBroker
{
    std::string host;
    void (*event)(void *, esp_event_base_t, int32_t, void *);
};
inline FakeBroker broker;
using esp_mqtt_client_handle_t = FakeBroker *;
inline FakeBroker *esp_mqtt_client_init(const esp_mqtt_client_config_t *config)
{
    assert(broker.host.empty());
    broker.host = config->broker.address.hostname;
    return &broker;
}
inline int esp_mqtt_client_register_event(FakeBroker *client, int, decltype(FakeBroker::event) event, void *)
{
    client->event = event;
    return ESP_OK;
}
inline int esp_mqtt_client_start(FakeBroker *client)
{
    client->event(nullptr, nullptr, MQTT_EVENT_CONNECTED, nullptr);
    return ESP_OK;
}
inline void esp_mqtt_client_destroy(FakeBroker *client) { client->host.clear(); }
inline int esp_mqtt_client_subscribe(FakeBroker *, const char *, int) { return 0; }
inline int esp_mqtt_client_publish(FakeBroker *, const char *, const char *, int, int, bool) { return 0; }
