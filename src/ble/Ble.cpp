#include "Ble.h"
#include "Log.h"
#include "config/SelectedMachine.h"
#include "network/Network.h"

#include <Arduino.h>
#include "NimBLE.h"
#include <algorithm>
#include <atomic>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <string_view>

namespace
{
#ifdef ARDUINO_ARCH_ESP32
static_assert(CONFIG_BT_NIMBLE_MAX_CONNECTIONS >= 1 + groupCount, "NimBLE needs room for a phone and every scale");
static_assert(CONFIG_BTDM_CTRL_BLE_MAX_CONN_EFF >= CONFIG_BT_NIMBLE_MAX_CONNECTIONS,
              "The ESP32 controller must support the NimBLE connection budget");
#endif

// Nordic UART Service with status and settings extensions.
constexpr auto serviceId = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto txId = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto statusId = "6E400012-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto infoId = "6E400005-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto scaleActivityId = "6E40000E-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto commandsId = "6E40000F-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr uint16_t noPeer = UINT16_MAX;
constexpr auto secureRead = NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC;
constexpr auto secureWrite = NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC;
QueueHandle_t snapshots;
QueueHandle_t lastShots;
QueueHandle_t protocolRequests;
QueueHandle_t protocolReplies;
std::atomic<uint32_t> protocolToken{0};

// Host-task owned. The connection must read its nonce before submitting one request at a time.
class MachineCommands final : public NimBLECharacteristic
{
    uint16_t peer = noPeer;
    bool pending = false;
    protocol::Reply current{};

    void readEvent(NimBLEConnInfo &connection) override
    {
        if (!connection.isEncrypted() || (peer != noPeer && peer != connection.getConnHandle()))
        {
            const uint8_t unavailable = 0;
            setValue(&unavailable, 1);
            return;
        }
        if (peer == noPeer)
        {
            peer = connection.getConnHandle();
            uint32_t nonce;
            do { nonce = esp_random(); } while (!nonce);
            protocolToken = nonce;
            current = protocol::hello(nonce);
        }
        if (protocol::Reply ready; pending && xQueueReceive(protocolReplies, &ready, 0) == pdTRUE &&
            std::equal(current.bytes.begin(), current.bytes.begin() + protocol::headerSize, ready.bytes.begin()))
        {
            pending = false;
            current = ready;
        }
        setValue(current.bytes.data(), current.size);
    }

    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &connection) override
    {
        if (!connection.isEncrypted() || peer != connection.getConnHandle() || pending)
            return;
        protocol::Request request;
        request.size = size;
        std::copy_n(data, std::min<size_t>(size, request.bytes.size()), request.bytes.begin());
        if (size < protocol::headerSize || size > request.bytes.size())
        {
            current = protocol::replyTo(request, protocol::Result::Invalid);
            return;
        }
        if (protocol::token(request) != protocolToken.load())
        {
            current = protocol::replyTo(request, protocol::Result::Stale);
            return;
        }
        xQueueOverwrite(protocolRequests, &request);
        pending = true;
        current = protocol::replyTo(request, protocol::Result::Pending);
    }

public:
    MachineCommands() : NimBLECharacteristic(commandsId, secureRead | secureWrite) {}

    void disconnect(uint16_t handle)
    {
        if (peer != handle)
            return;
        protocolToken = 0;
        peer = noPeer;
        pending = false;
        xQueueReset(protocolRequests);
        xQueueReset(protocolReplies);
    }
};

QueueHandle_t lines;
std::atomic<unsigned> subscription{0}; // Odd while subscribed, changes on disconnect.
std::atomic logPeer{noPeer};
std::atomic statusPeer{noPeer};
std::atomic activityPeer{noPeer};

void notify(const NimBLEServer &server, NimBLECharacteristic &characteristic, uint16_t peer, const uint8_t *data, size_t size)
{
    if (peer != noPeer && server.getPeerInfoByHandle(peer).isEncrypted())
        characteristic.notify(data, size, peer);
}

class Subscription : public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks
{
public:
    NimBLECharacteristic *status = nullptr;
    NimBLECharacteristic *scaleActivity = nullptr;
    MachineCommands *commands = nullptr;

    // Only the NimBLE host task mutates readable values. Notifications use their own bytes.
    void onRead(NimBLECharacteristic *characteristic, NimBLEConnInfo &) override
    {
        Published snapshot;
        if (!latestSnapshot(snapshot))
            return;
        if (characteristic == status)
        {
            const auto bytes = telemetry::encode(snapshot.machine, esp_timer_get_time() / 1000000);
            characteristic->setValue(bytes.data(), bytes.size());
        }
        else if (characteristic == scaleActivity)
        {
            const auto activity = telemetry::encodeActivity(snapshot.activity);
            scaleActivity->setValue(activity.data(), activity.size());
        }
    }

    void onSubscribe(NimBLECharacteristic *characteristic, NimBLEConnInfo &connection, uint16_t value) override
    {
        auto *stream = &logPeer;
        if (characteristic == status)
            stream = &statusPeer;
        else if (characteristic == scaleActivity)
            stream = &activityPeer;
        const auto peer = connection.getConnHandle();
        const auto previous = stream->load();
        if (value)
        {
            // Remember an early CCCD write without replacing another subscriber before authentication.
            if (previous == noPeer || connection.isEncrypted())
                *stream = peer;
        }
        else if (previous == peer)
            *stream = noPeer;
        if (stream == &logPeer && previous != stream->load())
        {
            if (subscription.load() & 1)
                ++subscription;
            if (value)
                ++subscription;
        }
    }

    void onDisconnect(NimBLEServer *, NimBLEConnInfo &connection, int) override
    {
        const auto peer = connection.getConnHandle();
        firmwareUpdate::disconnected(peer);
        commands->disconnect(peer);
        network::disconnected();
        for (auto *stream : {&activityPeer, &statusPeer})
            if (stream->load() == peer)
                *stream = noPeer;
        if (logPeer.load() == peer)
        {
            logPeer = noPeer;
            ++subscription;
        }
    }
};

void publishTelemetry(const NimBLEServer &server, const Subscription &streams)
{
    Published snapshot;
    xQueuePeek(snapshots, &snapshot, portMAX_DELAY);
    const auto uptime = esp_timer_get_time() / 1000000;
    const auto bytes = telemetry::encode(snapshot.machine, uptime);
    notify(server, *streams.status, statusPeer.load(), bytes.data(), bytes.size());
    if (const auto peer = activityPeer.load(); peer != noPeer)
    {
        const auto activity = telemetry::encodeActivity(snapshot.activity);
        notify(server, *streams.scaleActivity, peer, activity.data(), activity.size());
    }
}

void runBle(void *)
{
    static Subscription callbacks;
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) != ESP_OK)
    {
        appLog("BLE", "Factory MAC unavailable; continuing with USB only");
        vTaskDelete(nullptr);
        return;
    }
    const auto name = telemetry::deviceName(mac);
    if (!NimBLEDevice::init(name.data()))
    {
        appLog("BLE", "BLE init failed; continuing with the local panel and USB");
        vTaskDelete(nullptr);
        return;
    }
    // Keep the keys after the first pairing. Without bonding, every encrypted read
    // or write makes the phone pair again.
    NimBLEDevice::setSecurityAuth(true, false, true);
    auto *server = NimBLEDevice::createServer();
    server->setCallbacks(&callbacks);
    server->advertiseOnDisconnect(true);
    auto *service = server->createService(serviceId);
    // NimBLE adds the 0x2902 descriptor to NOTIFY characteristics and reports writes through onSubscribe.
    auto *tx = service->createCharacteristic(txId, NIMBLE_PROPERTY::NOTIFY);
    tx->setCallbacks(&callbacks);
    callbacks.status = service->createCharacteristic(statusId, secureRead | NIMBLE_PROPERTY::NOTIFY);
    callbacks.status->setCallbacks(&callbacks);
    service->createCharacteristic(infoId, NIMBLE_PROPERTY::READ)->setValue(std::string_view(telemetry::info(mac).data()));
    auto *scaleActivity = service->createCharacteristic(scaleActivityId, secureRead | NIMBLE_PROPERTY::NOTIFY);
    callbacks.scaleActivity = scaleActivity;
    scaleActivity->setCallbacks(&callbacks);
    publishTelemetry(*server, callbacks); // Wait for the first snapshot before starting OTA and network.
    NimBLEDevice::setMTU(517); // Up to 508 firmware bytes per write.
    for (auto *endpoint : firmwareUpdate::characteristics())
        service->addCharacteristic(endpoint);
    for (auto *endpoint : network::start(name.data(), telemetry::factoryId(mac).data()))
        if (endpoint)
            service->addCharacteristic(endpoint);
    callbacks.commands = new MachineCommands();
    service->addCharacteristic(callbacks.commands);
    auto *advertising = NimBLEDevice::getAdvertising();
    advertising->addServiceUUID(serviceId);
    advertising->enableScanResponse(true);
    NimBLEAdvertisementData response;
    response.setName(name.data());
    advertising->setScanResponseData(response);
    const bool gattReady = server->start();
    // NimBLE's automatic indication covers live changes, not a new database after reboot.
    if (gattReady)
        server->sendServiceChangedIndication();
    if (gattReady && advertising->start())
    {
        firmwareUpdate::advertising();
        appLog("BLE", "Advertising as %s", name.data());
    }
    else
        appLog("BLE", "Advertising failed");
    scale::startClient(groupCount == 2);

    constexpr TickType_t interval = pdMS_TO_TICKS(250);
    TickType_t last = xTaskGetTickCount();
    LogLine line{};
    size_t offset = 0;
    for (;;)
    {
        const TickType_t elapsed = xTaskGetTickCount() - last;
        if (elapsed >= interval)
        {
            last += interval;
            publishTelemetry(*server, callbacks);
            firmwareUpdate::publishPending(); // Update status changes made by the loop, at most 250 ms late.
            continue;
        }
        if (offset >= line.length)
        {
            if (xQueueReceive(lines, &line, interval - elapsed) == pdTRUE)
                offset = 0;
            continue;
        }
        // Check the status deadline between default-MTU log fragments.
        const auto peer = logPeer.load();
        if (subscription.load() == line.session)
        {
            notify(*server, *tx, peer, reinterpret_cast<const uint8_t *>(line.bytes + offset),
                   std::min(size_t{20}, line.length - offset));
            offset += 20;
            vTaskDelay(pdMS_TO_TICKS(15));
        }
        else
            offset = line.length;
    }
}
} // namespace

void queueBleLog(LogLine &line)
{
    line.session = subscription.load();
    if (line.session & 1)
        xQueueSend(lines, &line, 0);
}

bool latestSnapshot(Published &published)
{
    return snapshots && xQueuePeek(snapshots, &published, 0) == pdTRUE;
}

uint32_t takeProtocolRequest(protocol::Request &request)
{
    return protocolRequests && xQueueReceive(protocolRequests, &request, 0) == pdTRUE ? protocolToken.load() : 0;
}

void publishProtocolReply(const protocol::Reply &reply)
{
    // A disconnect may race a claimed request. The host ignores reply headers from the previous session.
    if (protocolReplies)
        xQueueOverwrite(protocolReplies, &reply);
}

void publishSnapshot(const Published &published)
{
    if (snapshots)
        xQueueOverwrite(snapshots, &published);
}

bool latestShot(shots::Record &shot)
{
    return lastShots && xQueuePeek(lastShots, &shot, 0) == pdTRUE;
}

void publishHistory(const shots::Log &log)
{
    if (lastShots)
    {
        const auto seq = shots::newest(log);
        const auto shot = seq ? log.records[seq % shots::capacity] : shots::Record{};
        xQueueOverwrite(lastShots, &shot);
    }
}

void startBle()
{
    lines = xQueueCreate(16, sizeof(LogLine));
    snapshots = xQueueCreate(1, sizeof(Published));
    lastShots = xQueueCreate(1, sizeof(shots::Record));
    protocolRequests = xQueueCreate(1, sizeof(protocol::Request));
    protocolReplies = xQueueCreate(1, sizeof(protocol::Reply));
    if (!lines || !snapshots || !lastShots || !protocolRequests || !protocolReplies ||
        xTaskCreatePinnedToCore(runBle, "ble", 8192, nullptr, 1, nullptr, 0) != pdPASS)
    {
        for (auto allocated : {lines, snapshots, lastShots, protocolRequests, protocolReplies})
            if (allocated)
                vQueueDelete(allocated);
        lines = snapshots = lastShots = protocolRequests = protocolReplies = nullptr;
        appLog("BLE", "BLE unavailable; continuing with USB only");
    }
}
