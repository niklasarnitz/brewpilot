#include "FirmwareUpdate.h"
#include "Log.h"

#include <Arduino.h>
#include "NimBLE.h"
#include <Update.h>
#include <atomic>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_ota_ops.h>
#include <memory>
#include <string_view>
#include <type_traits>

#include "FirmwareSignature.h"
#include "Telemetry.h"
#include <ble/FirmwareSigningKey.h>

#if !defined(CONFIG_APP_ROLLBACK_ENABLE)
#error "Firmware updates need a framework built with CONFIG_APP_ROLLBACK_ENABLE"
#endif

// This image's target field. ESP-IDF links .rodata_custom_desc right after its app description, at image
// offset ota::targetOffset; an update installs only an image whose field matches this one byte for byte.
#if defined(ARDUINO_ARCH_ESP32)
#define IMAGE_TARGET_SECTION __attribute__((section(".rodata_custom_desc"), used))
#else
#define IMAGE_TARGET_SECTION // Host tests
#endif
extern "C" const char brewpilotImageTarget[ota::targetSize] IMAGE_TARGET_SECTION = BREWPILOT_IMAGE_TARGET;

// The Arduino core confirms a new image right at boot unless this returns true; loop() confirms it later.
extern "C" bool verifyRollbackLater()
{
    return true;
}

namespace
{
constexpr auto controlId = "6E400008-B5A3-F393-E0A9-E50E24DCCA9E";
constexpr auto dataId = "6E400009-B5A3-F393-E0A9-E50E24DCCA9E";

// Update erases sector by sector while writing and writes the image's first bytes only in end(),
// after the signature check, so an interrupted or rejected image can never boot.
class UpdateFlash final : public ota::Flash
{
    bool begin(uint32_t size) override { return Update.begin(size, U_FLASH); }

    bool write(const uint8_t *data, size_t size) override
    {
        return Update.write(const_cast<uint8_t *>(data), size) == size;
    }

    bool finish() override { return Update.end(); }

    void abort() override { Update.abort(); }
};
UpdateFlash flash;

uint32_t updateCapacity()
{
    const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
    return next ? next->size : 0;
}

// Both transports and the machine loop use the same session under this lock.
struct Shared
{
    SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    ota::SignatureVerifier verifier{ota::signingKey};
    ota::Session session{flash, verifier, brewpilotImageTarget, updateCapacity()};
    // Keep the terminal status stable until the download worker has closed its client and read it.
    bool downloadInProgress = false;
};

// Created on first use at runtime, not during static initialisation.
Shared &shared()
{
    static Shared instance;
    return instance;
}

std::atomic<NimBLECharacteristic *> control{nullptr};
constexpr uint16_t noPeer = UINT16_MAX;
std::atomic statusPeer{noPeer};
std::atomic<bool> statusPending{false}; // The loop or download worker changed the status.
bool updateMode = false;                // Only the loop uses it.
bool bleRadioNeeded = false;            // Only the loop uses it.
std::atomic<bool> reachable{false};     // BLE advertises; an image without that must not be kept.

// Only BLE tasks send, one at a time. Created on first use, like the session.
SemaphoreHandle_t publishing()
{
    static SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    return lock;
}

ota::Status currentStatus()
{
    const auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    // A legacy BLE client must not mistake the HTTPS offset or success for its own.
    const bool direct = update.downloadInProgress ||
                        (update.session.progress().phase == ota::Phase::Restarting && update.session.isDownload());
    const auto status = direct ? ota::Status{1, uint8_t(ota::Phase::Idle), uint8_t(ota::Result::Busy)}
                               : update.session.status();
    xSemaphoreGive(update.lock);
    return status;
}

// Sends the current status. Reading it inside the publishing lock keeps notifications in order: a task
// that changed the status earlier can never send an older status after a later one.
void publish()
{
    auto *characteristic = control.load();
    if (!characteristic)
        return;
    xSemaphoreTake(publishing(), portMAX_DELAY);
    const auto peer = statusPeer.load();
    if (peer != noPeer && NimBLEDevice::getServer()->getPeerInfoByHandle(peer).isEncrypted())
    {
        const auto status = currentStatus();
        characteristic->notify(status.data(), status.size(), peer);
    }
    xSemaphoreGive(publishing());
}

// Runs fn under the lock, then sends the status when fn reports a change. BLE tasks only.
template <typename Fn> void changeSession(Fn fn)
{
    auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    const bool changed = !update.downloadInProgress && fn(update.session);
    xSemaphoreGive(update.lock);
    if (changed)
        publish();
}

class Control : public NimBLECharacteristic, public NimBLECharacteristicCallbacks
{
    void onSubscribe(NimBLECharacteristic *, NimBLEConnInfo &connection, uint16_t flags) override
    {
        const auto peer = connection.getConnHandle();
        if (flags)
        {
            if (statusPeer == noPeer || connection.isEncrypted())
                statusPeer = peer;
        }
        else if (statusPeer == peer)
            statusPeer = noPeer;
    }

    void readEvent(NimBLEConnInfo &) override
    {
        const auto status = currentStatus();
        setValue(status.data(), status.size());
    }

    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &connection) override
    {
        changeSession([data, size, &connection](ota::Session &session) {
            return session.control(data, size, connection.getConnHandle());
        });
    }

public:
    Control()
        : NimBLECharacteristic(controlId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::WRITE |
                                              NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::WRITE_ENC)
    {
        setCallbacks(this);
    }
};

class Data : public NimBLECharacteristic
{
    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &connection) override
    {
        changeSession([data, size, &connection](ota::Session &session) {
            return session.data(data, size, connection.getConnHandle(), millis);
        });
    }

public:
    Data() : NimBLECharacteristic(dataId, NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC) {}
};

ota::Result reserveDownload(uint32_t size, const uint8_t *signature)
{
    auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    auto result = ota::Result::Busy;
    if (!update.downloadInProgress && update.session.progress().phase == ota::Phase::Idle)
    {
        update.session.request(size, signature, ota::downloadOwner);
        result = update.session.progress().result;
        update.downloadInProgress = result == ota::Result::None;
        statusPending = true;
    }
    xSemaphoreGive(update.lock);
    return result;
}

void writeDownload(const uint8_t *data, size_t length)
{
    auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    // The loop can expire the transfer while the HTTP worker is blocked in read().
    if (update.session.progress().phase == ota::Phase::Receiving)
        update.session.append(data, length, millis);
    xSemaphoreGive(update.lock);
}

ota::Progress progress()
{
    const auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    const auto snapshot = update.session.progress();
    xSemaphoreGive(update.lock);
    return snapshot;
}

ota::Result streamDownload(const char *url, uint32_t size)
{
    esp_http_client_config_t config{};
    config.url = url;
    config.timeout_ms = ota::stallTimeoutMs;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    // Use the streaming API, which never follows a redirect or retries a request.
    std::unique_ptr<std::remove_pointer_t<esp_http_client_handle_t>, decltype(&esp_http_client_cleanup)>
        client(esp_http_client_init(&config), esp_http_client_cleanup);
    if (!client || esp_http_client_open(client.get(), 0) != ESP_OK)
        return ota::Result::Disconnected;
    const auto length = esp_http_client_fetch_headers(client.get());
    if (length == -ESP_ERR_HTTP_EAGAIN)
        return ota::Result::Timeout;
    if (length < 0)
        return ota::Result::Disconnected;
    if (length != size || esp_http_client_get_status_code(client.get()) != 200)
        return ota::Result::BadRequest;

    uint8_t chunk[1024];
    for (;;)
    {
        const auto status = progress();
        if (status.phase != ota::Phase::Receiving)
            return status.result;
        const int bytes = esp_http_client_read(client.get(), reinterpret_cast<char *>(chunk),
                                              std::min<size_t>(sizeof(chunk), size - status.received));
        if (bytes == -ESP_ERR_HTTP_EAGAIN)
            return ota::Result::Timeout;
        if (bytes <= 0)
            return ota::Result::Disconnected;
        writeDownload(chunk, bytes);
    }
}

enum class BootImage { Unchecked, Unreadable, Pending, Confirmed };
BootImage bootImage = BootImage::Unchecked; // Machine task only.

BootImage readRunningImage()
{
    esp_ota_img_states_t state;
    const esp_err_t read = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state);
    if (read == ESP_ERR_NOT_FOUND || read == ESP_ERR_NOT_SUPPORTED)
        return BootImage::Confirmed; // No OTA state yet or running from a non-OTA partition.
    if (read == ESP_OK)
        return state == ESP_OTA_IMG_PENDING_VERIFY ? BootImage::Pending : BootImage::Confirmed;
    appLog("OTA", "Reading the image state FAILED (0x%x)", unsigned(read));
    return BootImage::Unreadable;
}

bool confirmRunningImage()
{
    if (bootImage == BootImage::Unreadable)
        bootImage = readRunningImage();
    if (bootImage != BootImage::Pending)
        return bootImage == BootImage::Confirmed;
    const esp_err_t marked = esp_ota_mark_app_valid_cancel_rollback();
    appLog("OTA", "Confirming new image %s (0x%x)", marked == ESP_OK ? "succeeded" : "FAILED", unsigned(marked));
    if (marked == ESP_OK)
        bootImage = BootImage::Confirmed;
    return marked == ESP_OK;
}
} // namespace

namespace firmwareUpdate
{
void start(NimBLEService *service)
{
    NimBLEDevice::setMTU(517); // Up to 508 firmware bytes per write.
    auto *characteristic = new Control();
    service->addCharacteristic(characteristic);
    service->addCharacteristic(new Data());
    control = characteristic;
}

void disconnected(uint16_t connection)
{
    if (statusPeer == connection)
        statusPeer = noPeer;
    changeSession([connection](ota::Session &session) { return session.disconnected(connection); });
}

void advertising()
{
    reachable = true;
}

void publishPending()
{
    if (statusPending.exchange(false))
        publish();
}

bool tryProgress(ota::Progress &snapshot)
{
    const auto &update = shared();
    if (xSemaphoreTake(update.lock, 0) != pdTRUE)
        return false;
    snapshot = update.session.progress();
    xSemaphoreGive(update.lock);
    return true;
}

ota::Result download(const char *url, uint32_t size,
                     const std::array<uint8_t, ota::Verifier::signatureSize> &signature)
{
    if (std::string_view(url).substr(0, 8) != "https://")
        return ota::Result::BadRequest;
    auto result = reserveDownload(size, signature.data());
    if (result != ota::Result::None)
        return result;

    const uint32_t requestedAt = millis();
    auto status = progress();
    while (status.phase == ota::Phase::Waiting && uint32_t(millis() - requestedAt) < ota::stallTimeoutMs)
    {
        vTaskDelay(1);
        status = progress();
    }
    result = status.phase == ota::Phase::Receiving ? streamDownload(url, size) : ota::Result::Timeout;

    auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    update.session.stopDownload(result); // Does not overwrite an existing terminal result.
    result = update.session.progress().result;
    update.downloadInProgress = false;
    statusPending = true;
    xSemaphoreGive(update.lock);
    return result;
}

bool canWriteNewShotSlots() { return bootImage == BootImage::Confirmed; }

bool loop(bool settled, bool boilerFilling)
{
    if (bootImage == BootImage::Unchecked)
        bootImage = readRunningImage();
    static ota::Probation probation;
    const bool confirmed = probation.poll(settled && !boilerFilling, reachable, millis(), confirmRunningImage);

    // Never wait on flash writes or TLS I/O. Only the BLE task sends notifications.
    auto &update = shared();
    if (xSemaphoreTake(update.lock, 0) != pdTRUE)
        return updateMode;
    // Read the clock under the lock, so it is never older than the latest write's progress time.
    const uint32_t now = millis();
    // An image still on probation must not be replaced; the next request is refused as busy.
    if (update.session.poll(settled && confirmed, now))
        statusPending = true;
    updateMode = update.session.active();
    bleRadioNeeded = updateMode && !update.session.isDownload();
    // A dry overfill reading or ADC error can close the valve without confirming fullness.
    const bool restart = update.session.restartDue(now) && settled && !boilerFilling;
    xSemaphoreGive(update.lock);
    if (restart)
        ESP.restart();
    return updateMode;
}

bool needsBleRadio() { return bleRadioNeeded; }
} // namespace firmwareUpdate
