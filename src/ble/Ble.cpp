#include "Ble.h"
#include "Log.h"
#include "config/SelectedMachine.h"
#include "network/Network.h"

#include <Arduino.h>
#include "NimBLE.h"
#include <algorithm>
#include <atomic>
#include <esp_mac.h>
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
QueueHandle_t scaleRequests;
QueueHandle_t doseRequests;
QueueHandle_t snapshots;
QueueHandle_t histories;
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
    DoseSetting() : NimBLECharacteristic(dosesId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                                                  NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC) {}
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
    ShotLog() : NimBLECharacteristic(historyId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                                                NIMBLE_PROPERTY::WRITE) {}
};

class ScaleSetting : public NimBLECharacteristic
{
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) override
    {
        if (size != scale::Request{}.size() || !data[1]) return;
        xQueueSend(scaleRequests, data, 0);
    }

public:
    ScaleSetting() : NimBLECharacteristic(scaleId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                                                    NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC) {}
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
    BackflushSetting() : NimBLECharacteristic(backflushId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE |
                                                          NIMBLE_PROPERTY::WRITE_ENC)
    {
        refresh();
    }
};

QueueHandle_t lines;
std::atomic subscription{0u}; // Odd while subscribed, changes on disconnect.
std::atomic statusSubscribed{false};
std::atomic scaleSubscribed{false};
std::atomic scaleActivitySubscribed{false};
std::atomic dosesSubscribed{false};
std::atomic historySubscribed{false};

class Subscription : public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks
{
public:
    NimBLECharacteristic *status = nullptr;
    NimBLECharacteristic *scaleSetting = nullptr;
    NimBLECharacteristic *scaleActivity = nullptr;
    NimBLECharacteristic *doseSetting = nullptr;
    NimBLECharacteristic *shotLog = nullptr;

    // Only the NimBLE host task mutates readable values. Notifications use their own bytes.
    void onRead(NimBLECharacteristic *characteristic, NimBLEConnInfo &) override
    {
        Published snapshot;
        if (!latestSnapshot(snapshot))
            return;
        if (characteristic == status)
        {
            const auto bytes = telemetry::encode(snapshot.machine, esp_timer_get_time() / 1000000);
            status->setValue(bytes.data(), bytes.size());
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

    void onSubscribe(NimBLECharacteristic *characteristic, NimBLEConnInfo &, uint16_t value) override
    {
        if (characteristic == status)
            statusSubscribed = value != 0;
        else if (characteristic == scaleSetting)
            scaleSubscribed = value != 0;
        else if (characteristic == scaleActivity)
            scaleActivitySubscribed = value != 0;
        else if (characteristic == doseSetting)
            dosesSubscribed = value != 0;
        else if (characteristic == shotLog)
            historySubscribed = value != 0;
        else if ((value != 0) != bool(subscription.load() & 1))
            ++subscription;
    }

    void onDisconnect(NimBLEServer *, NimBLEConnInfo &connection, int) override
    {
        firmwareUpdate::disconnected(connection.getConnHandle());
        network::disconnected();
        backflushMailbox.disconnect();
        xQueueReset(scaleRequests);
        xQueueReset(doseRequests);
        historyCursor = 0;
        scaleSubscribed = false;
        scaleActivitySubscribed = false;
        dosesSubscribed = false;
        historySubscribed = false;
        statusSubscribed = false;
        if (subscription.load() & 1)
            ++subscription;
    }
};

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
    auto *status = service->createCharacteristic(statusId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
    callbacks.status = status;
    status->setCallbacks(&callbacks);
    service->createCharacteristic(infoId, NIMBLE_PROPERTY::READ)->setValue(std::string_view(telemetry::info().data()));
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
    auto *scaleActivity = service->createCharacteristic(scaleActivityId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
    callbacks.scaleActivity = scaleActivity;
    scaleActivity->setCallbacks(&callbacks);
    auto refresh = [status, scaleSetting, scaleActivity, doseSetting, shotLog]() {
        Published snapshot;
        static shots::Log log; // Too large for this task's stack.
        static uint32_t announced = UINT32_MAX;
        xQueuePeek(snapshots, &snapshot, portMAX_DELAY);
        if (statusSubscribed)
        {
            const auto bytes = telemetry::encode(snapshot.machine, esp_timer_get_time() / 1000000);
            status->notify(bytes.data(), bytes.size());
        }
        if (scaleSubscribed)
            scaleSetting->notify(snapshot.scale.data(), snapshot.scale.size());
        if (scaleActivitySubscribed)
        {
            const auto activity = telemetry::encodeScale(snapshot.machine, snapshot.scale);
            scaleActivity->notify(activity.data(), activity.size());
        }
        if (dosesSubscribed)
            doseSetting->notify(snapshot.doses.data(), doses::statusSize(snapshot.doses));
        // Announce a new shot with the bare header; the app then reads the records.
        latestHistory(log);
        if (const auto newest = shots::newest(log); newest != announced)
        {
            announced = newest;
            unsigned length = 0;
            const auto header = shots::page(log, newest, length);
            // Sent without setValue(): the host task writes this value in readEvent() for the page being read.
            if (historySubscribed)
                shotLog->notify(header.data(), shots::headerSize);
        }
    };
    refresh(); // Wait for the first machine snapshot before advertising.
    firmwareUpdate::start(service);
    network::start(service, name.data());
    auto *advertising = NimBLEDevice::getAdvertising();
    advertising->addServiceUUID(serviceId);
    advertising->enableScanResponse(true);
    NimBLEAdvertisementData response;
    response.setName(name.data());
    advertising->setScanResponseData(response);
    if (advertising->start())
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
            refresh();
            firmwareUpdate::publishPending(); // Update status changes made by the loop, at most 250 ms late.
            continue;
        }
        if (offset >= line.length || subscription.load() != line.session)
        {
            if (xQueueReceive(lines, &line, interval - elapsed) == pdTRUE)
                offset = 0;
            continue;
        }
        // Check the status deadline between default-MTU log fragments.
        tx->setValue(reinterpret_cast<const uint8_t *>(line.bytes + offset), std::min(size_t{20}, line.length - offset));
        tx->notify();
        offset += 20;
        vTaskDelay(pdMS_TO_TICKS(15));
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
    if (!lines || !snapshots || !histories || !scaleRequests || !doseRequests || xTaskCreatePinnedToCore(runBle, "ble", 8192, nullptr, 1, nullptr, 0) != pdPASS)
        appLog("BLE", "BLE unavailable; continuing with USB only");
}
