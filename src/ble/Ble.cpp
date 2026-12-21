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

backflush::Mailbox backflushMailbox;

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
constexpr auto statusId = "6E400004-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto infoId = "6E400005-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto backflushId = "6E400006-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto scaleId = "6E400007-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto dosesId = "6E40000C-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto historyId = "6E40000D-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto scaleActivityId = "6E40000E-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto commandsId = "6E40000F-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto statusV2Id = "6E400012-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr uint16_t noPeer = UINT16_MAX;
constexpr auto secureRead = NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC;
constexpr auto secureWrite = NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC;
QueueHandle_t scaleRequests;
QueueHandle_t doseRequests;
QueueHandle_t snapshots;
QueueHandle_t histories;
QueueHandle_t protocolRequests;
QueueHandle_t protocolReplies;
std::atomic<uint32_t> protocolToken{0};
// The newest shot the app has already read; every connection starts at 0.
std::atomic<uint32_t> historyCursor{0};

class DoseSetting : public NimBLECharacteristic
{
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) override
    {
        if (size < 2 || !data[1] || size != doses::requestSize(data[0]))
            return;
        doses::Request request{};
        std::copy(data, data + size, request.begin());
        xQueueSend(doseRequests, &request, 0);
    }

public:
    DoseSetting() : NimBLECharacteristic(dosesId, secureRead | secureWrite | NIMBLE_PROPERTY::NOTIFY) {}
};

class ShotLog : public NimBLECharacteristic
{
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) override
    {
        if (size == 5 && data[0] == 1)
            historyCursor = data[1] | (data[2] << 8) | (data[3] << 16) | (uint32_t(data[4]) << 24);
    }

    void readEvent(NimBLEConnInfo &) override
    {
        static shots::Log log; // Too large for the host task's stack.
        if (!latestHistory(log))
            return;
        unsigned length = 0;
        const auto page = shots::page(log, historyCursor, length);
        setValue(page.data(), length);
    }

public:
    ShotLog() : NimBLECharacteristic(historyId, secureRead | secureWrite | NIMBLE_PROPERTY::NOTIFY) {}
};

class ScaleSetting : public NimBLECharacteristic
{
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) override
    {
        if (size != scale::Request{}.size() || !data[1]) return;
        xQueueSend(scaleRequests, data, 0);
    }

public:
    ScaleSetting() : NimBLECharacteristic(scaleId, secureRead | secureWrite | NIMBLE_PROPERTY::NOTIFY) {}
};

class BackflushSetting : public NimBLECharacteristic
{
    // The default writeEvent replaces the readable value BEFORE onWrite.
    // Bypass it so even reads which skip readEvent cannot echo a request.
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) override
    {
        backflushMailbox.enqueue(data, size);
    }

    void refresh()
    {
        const auto reply = backflushMailbox.read();
        setValue(reinterpret_cast<const uint8_t *>(&reply), sizeof(reply));
    }

    void readEvent(NimBLEConnInfo &) override { refresh(); }

public:
    BackflushSetting() : NimBLECharacteristic(backflushId, secureRead | secureWrite)
    {
        refresh();
    }
};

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
std::atomic statusV2Peer{noPeer};
std::atomic scalePeer{noPeer};
std::atomic activityPeer{noPeer};
std::atomic dosesPeer{noPeer};
std::atomic historyPeer{noPeer};

void notify(const NimBLEServer &server, NimBLECharacteristic &characteristic, uint16_t peer, const uint8_t *data, size_t size)
{
    if (peer != noPeer && server.getPeerInfoByHandle(peer).isEncrypted())
        characteristic.notify(data, size, peer);
}

class Subscription : public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks
{
public:
    NimBLECharacteristic *status = nullptr;
    NimBLECharacteristic *statusV2 = nullptr;
    NimBLECharacteristic *scaleSetting = nullptr;
    NimBLECharacteristic *scaleActivity = nullptr;
    NimBLECharacteristic *doseSetting = nullptr;
    NimBLECharacteristic *shotLog = nullptr;
    MachineCommands *commands = nullptr;

    // Only the NimBLE host task mutates readable values. Notifications use their own bytes.
    void onRead(NimBLECharacteristic *characteristic, NimBLEConnInfo &) override
    {
        Published snapshot;
        if (!latestSnapshot(snapshot))
            return;
        if (characteristic == status || characteristic == statusV2)
        {
            const auto version = characteristic == statusV2 ? telemetry::StatusVersion::FullCycles : telemetry::StatusVersion::Legacy;
            const auto bytes = telemetry::encode(snapshot.machine, esp_timer_get_time() / 1000000, version);
            characteristic->setValue(bytes.data(), bytes.size());
        }
        else if (characteristic == scaleSetting)
            scaleSetting->setValue(snapshot.scale.data(), snapshot.scale.size());
        else if (characteristic == scaleActivity)
        {
            const auto activity = telemetry::encodeScale(snapshot.machine, snapshot.scale);
            scaleActivity->setValue(activity.data(), activity.size());
        }
        else if (characteristic == doseSetting)
            doseSetting->setValue(snapshot.doses.data(), doses::statusSize(snapshot.doses));
    }

    void onSubscribe(NimBLECharacteristic *characteristic, NimBLEConnInfo &connection, uint16_t value) override
    {
        auto *stream = &logPeer;
        if (characteristic == status)
            stream = &statusPeer;
        else if (characteristic == statusV2)
            stream = &statusV2Peer;
        else if (characteristic == scaleSetting)
            stream = &scalePeer;
        else if (characteristic == scaleActivity)
            stream = &activityPeer;
        else if (characteristic == doseSetting)
            stream = &dosesPeer;
        else if (characteristic == shotLog)
            stream = &historyPeer;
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
        backflushMailbox.disconnect();
        xQueueReset(scaleRequests);
        xQueueReset(doseRequests);
        historyCursor = 0;
        for (auto *stream : {&scalePeer, &activityPeer, &dosesPeer, &historyPeer, &statusPeer, &statusV2Peer})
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
    static shots::Log log; // Too large for this task's stack.
    static uint32_t announced = UINT32_MAX;
    xQueuePeek(snapshots, &snapshot, portMAX_DELAY);
    const auto uptime = esp_timer_get_time() / 1000000;
    const auto publishStatus = [&](NimBLECharacteristic *stream, uint16_t peer, telemetry::StatusVersion version) {
        // Startup publishes before statusV2 exists, and nobody can subscribe until advertising.
        if (peer == noPeer)
            return;
        const auto bytes = telemetry::encode(snapshot.machine, uptime, version);
        notify(server, *stream, peer, bytes.data(), bytes.size());
    };
    publishStatus(streams.status, statusPeer.load(), telemetry::StatusVersion::Legacy);
    publishStatus(streams.statusV2, statusV2Peer.load(), telemetry::StatusVersion::FullCycles);
    notify(server, *streams.scaleSetting, scalePeer.load(), snapshot.scale.data(), snapshot.scale.size());
    if (const auto peer = activityPeer.load(); peer != noPeer)
    {
        const auto activity = telemetry::encodeScale(snapshot.machine, snapshot.scale);
        notify(server, *streams.scaleActivity, peer, activity.data(), activity.size());
    }
    notify(server, *streams.doseSetting, dosesPeer.load(), snapshot.doses.data(), doses::statusSize(snapshot.doses));
    // Announce a new shot with the bare header; the app then reads the records.
    latestHistory(log);
    if (const auto newest = shots::newest(log); newest != announced)
    {
        announced = newest;
        unsigned length = 0;
        const auto header = shots::page(log, newest, length);
        // Sent without setValue(): the host task writes this value in readEvent() for the page being read.
        notify(server, *streams.shotLog, historyPeer.load(), header.data(), shots::headerSize);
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
    NimBLEDevice::init(name.data());
    // Keep the keys after the first pairing. Without bonding, every encrypted read
    // or write (Wi-Fi, scale, backflush, doses, firmware update) makes the phone pair again.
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
    service->addCharacteristic(new BackflushSetting());
    auto *scaleSetting = new ScaleSetting();
    callbacks.scaleSetting = scaleSetting;
    scaleSetting->setCallbacks(&callbacks);
    service->addCharacteristic(scaleSetting);
    auto *doseSetting = new DoseSetting();
    callbacks.doseSetting = doseSetting;
    doseSetting->setCallbacks(&callbacks);
    service->addCharacteristic(doseSetting);
    auto *shotLog = new ShotLog();
    callbacks.shotLog = shotLog;
    shotLog->setCallbacks(&callbacks);
    service->addCharacteristic(shotLog);
    auto *scaleActivity = service->createCharacteristic(scaleActivityId, secureRead | NIMBLE_PROPERTY::NOTIFY);
    callbacks.scaleActivity = scaleActivity;
    scaleActivity->setCallbacks(&callbacks);
    publishTelemetry(*server, callbacks); // Wait for the first snapshot before starting OTA and network.
    firmwareUpdate::start(service);
    network::start(service, name.data(), telemetry::factoryId(mac).data());
    // Keep the protocol 2 handle prefix, including the OTA and network characteristics.
    callbacks.commands = new MachineCommands();
    service->addCharacteristic(callbacks.commands);
    callbacks.statusV2 = service->createCharacteristic(statusV2Id, secureRead | NIMBLE_PROPERTY::NOTIFY);
    callbacks.statusV2->setCallbacks(&callbacks);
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

bool takeScaleRequest(scale::Request &request)
{
    return scaleRequests && xQueueReceive(scaleRequests, &request, 0) == pdTRUE;
}

bool takeDoseRequest(doses::Request &request)
{
    return doseRequests && xQueueReceive(doseRequests, &request, 0) == pdTRUE;
}

uint32_t takeProtocolRequest(protocol::Request &request)
{
    return protocolRequests && xQueueReceive(protocolRequests, &request, 0) == pdTRUE ? protocolToken.load() : 0;
}

void publishProtocolReply(const protocol::Reply &reply)
{
    // A disconnect may race a claimed request. The host ignores reply headers from the previous session.
    xQueueOverwrite(protocolReplies, &reply);
}

void publishSnapshot(const Published &published)
{
    if (snapshots)
        xQueueOverwrite(snapshots, &published);
}

bool latestHistory(shots::Log &log)
{
    return histories && xQueuePeek(histories, &log, 0) == pdTRUE;
}

void publishHistory(const shots::Log &log)
{
    if (histories)
        xQueueOverwrite(histories, &log);
}

void startBle()
{
    lines = xQueueCreate(16, sizeof(LogLine));
    snapshots = xQueueCreate(1, sizeof(Published));
    histories = xQueueCreate(1, sizeof(shots::Log));
    scaleRequests = xQueueCreate(1, sizeof(scale::Request));
    doseRequests = xQueueCreate(1, sizeof(doses::Request));
    protocolRequests = xQueueCreate(1, sizeof(protocol::Request));
    protocolReplies = xQueueCreate(1, sizeof(protocol::Reply));
    if (!lines || !snapshots || !histories || !scaleRequests || !doseRequests || !protocolRequests || !protocolReplies ||
        xTaskCreatePinnedToCore(runBle, "ble", 8192, nullptr, 1, nullptr, 0) != pdPASS)
        appLog("BLE", "BLE unavailable; continuing with USB only");
}
