#include <NimBLEDevice.h>
#include <WiFi.h>
#include <mqtt_client.h>
#include "ble/Ble.h"
#include "network/Network.h"
#include "storage/PreferenceHelper.h"
#include "storage/ShotHistory.h"

backflush::Mailbox backflushMailbox;
void appLog(const char *, const char *, ...) {}
bool latestSnapshot(Published &) { return false; }
uint32_t shots::newest(const shots::Log &) { return 0; }
network::Packet PreferenceHelper::readNetwork() { return network::encode({1883, "first", "", "old"}); }
bool PreferenceHelper::writeNetwork(const network::Packet &) { return true; }

namespace
{
struct Finished {};
network::Settings saved;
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
    catch (const Finished &) { return 0; }
    return 1;
}
