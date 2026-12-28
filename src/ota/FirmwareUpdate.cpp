#include "ota/FirmwareUpdate.h"
#include "Log.h"

#include <Arduino.h>
#include "ble/NimBLE.h"
#include <Update.h>
#include <algorithm>
#include <atomic>
#include <esp_ota_ops.h>
#include <optional>

#include "ota/HttpsGet.h"
#include "ota/Signature.h"
#include "config/BuildIdentity.h"
#include <ota/SigningKey.h>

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
    StaticSemaphore_t admissionBuffer;
    StaticSemaphore_t lockBuffer;
    SemaphoreHandle_t admission = xSemaphoreCreateMutexStatic(&admissionBuffer);
    SemaphoreHandle_t lock = xSemaphoreCreateMutexStatic(&lockBuffer);
    ota::SignatureVerifier verifier{ota::signingKey};
    ota::Session session{flash, verifier, brewpilotImageTarget, updateCapacity()};
    // Covers preflight, transport cleanup and (on success) the wait for a safe restart.
    std::atomic<bool> directOwnsSession{false};
    bool ready = false;

    bool takeUnlessDirect()
    {
        // Check ownership and acquire the session lock as one step with respect to reservation.
        xSemaphoreTake(admission, portMAX_DELAY);
        const bool available = !directOwnsSession;
        if (available)
            xSemaphoreTake(lock, portMAX_DELAY);
        xSemaphoreGive(admission);
        return available;
    }
};

// Created on first use at runtime, not during static initialisation.
Shared &shared()
{
    static Shared instance;
    return instance;
}

std::atomic<NimBLECharacteristic *> control{nullptr};
constexpr uint16_t noPeer = UINT16_MAX;
constexpr ota::Status busyStatus{1, uint8_t(ota::Phase::Idle), uint8_t(ota::Result::Busy)};
std::atomic statusPeer{noPeer};
std::atomic<bool> statusPending{false}; // The loop changed BLE status.
bool updateMode = false;                // Only the loop uses it.
bool bootIsConfirmed = false;           // Only the loop uses it.
bool bleRadioNeeded = false;            // Only the loop uses it.
std::atomic<bool> reachable{false};     // BLE advertises; an image without that must not be kept.

// Only BLE tasks send, one at a time. Created on first use, like the session.
SemaphoreHandle_t publishing()
{
    static StaticSemaphore_t buffer;
    static SemaphoreHandle_t lock = xSemaphoreCreateMutexStatic(&buffer);
    return lock;
}

std::optional<ota::Status> bleStatus()
{
    // A legacy BLE client must not mistake the HTTPS offset or success for its own.
    auto &update = shared();
    if (!update.takeUnlessDirect())
        return std::nullopt;
    const auto status = update.session.status();
    xSemaphoreGive(update.lock);
    return status;
}

// Sends the current status. Reading it inside the publishing lock keeps notifications in order: a task
// that changed the status earlier can never send an older status after a later one.
void publish()
{
    xSemaphoreTake(publishing(), portMAX_DELAY);
    const auto peer = statusPeer.load();
    if (peer != noPeer && NimBLEDevice::getServer()->getPeerInfoByHandle(peer).isEncrypted())
    {
        // Only a registered Control can set statusPeer.
        if (const auto status = bleStatus())
            control.load()->notify(status->data(), status->size(), peer);
    }
    xSemaphoreGive(publishing());
}

// Runs fn under the lock, then sends the status when fn reports a change. False means HTTPS owns OTA.
template <typename Fn> bool changeSession(Fn fn)
{
    auto &update = shared();
    if (!update.takeUnlessDirect())
        return false;
    const bool changed = fn(update.session);
    xSemaphoreGive(update.lock);
    if (changed)
        publish();
    return true;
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
        const auto status = bleStatus().value_or(busyStatus);
        setValue(status.data(), status.size());
    }

    void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &connection) override
    {
        const bool handled = changeSession([data, size, &connection](ota::Session &session) {
            return session.control(data, size, connection.getConnHandle());
        });
        if (!handled && size == ota::enterSize && data[0] == ota::enterCommand && connection.isEncrypted())
        {
            xSemaphoreTake(publishing(), portMAX_DELAY);
            const auto peer = connection.getConnHandle();
            if (statusPeer == peer)
                notify(busyStatus.data(), busyStatus.size(), peer);
            xSemaphoreGive(publishing());
        }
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

ota::Result reserveDownload(uint32_t size)
{
    auto &update = shared();
    xSemaphoreTake(update.admission, portMAX_DELAY);
    auto result = ota::Result::Busy;
    if (!update.directOwnsSession)
    {
        xSemaphoreTake(update.lock, portMAX_DELAY);
        if (update.ready && update.session.progress().phase == ota::Phase::Idle)
        {
            result = update.session.sizeError(size);
            update.directOwnsSession = result == ota::Result::None;
        }
        xSemaphoreGive(update.lock);
    }
    xSemaphoreGive(update.admission);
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

ota::Result admitDownload(uint32_t size, const uint8_t *signature, uint32_t start)
{
    auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    const uint32_t requestedAt = millis();
    update.session.requestDownload(size, signature, start, requestedAt);
    xSemaphoreGive(update.lock);

    auto status = progress();
    while (status.phase == ota::Phase::Waiting && millis() - requestedAt < ota::stallTimeoutMs)
    {
        vTaskDelay(1);
        status = progress();
    }
    return status.phase == ota::Phase::Waiting ? ota::Result::Timeout : status.result;
}

ota::Result receiveDownload(const char *url, uint32_t size, const uint8_t *signature, ota::AttachTrust trust, uint32_t start)
{
    ota::HttpsGet response(url, trust);
    if (const auto opened = response.open(start); opened != ota::Result::None)
        return opened;
    if (response.length() != size)
        return ota::Result::BadRequest;
    if (const auto admitted = admitDownload(size, signature, start); admitted != ota::Result::None)
        return admitted;
    char chunk[1024];
    for (auto status = progress(); status.phase == ota::Phase::Receiving; status = progress())
    {
        const int bytes = response.read(chunk, std::min<size_t>(sizeof(chunk), size - status.received), status.progressedAt);
        if (bytes <= 0)
            return ota::HttpsGet::failure(bytes);
        writeDownload(reinterpret_cast<const uint8_t *>(chunk), bytes);
    }
    return progress().result;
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
std::array<NimBLECharacteristic *, 2> characteristics()
{
    auto *characteristic = new Control();
    control = characteristic;
    return {characteristic, new Data()};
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
                     const std::array<uint8_t, ota::Verifier::signatureSize> &signature, ota::AttachTrust trust)
{
    const uint32_t startedAt = millis();
    auto result = reserveDownload(size);
    if (result != ota::Result::None)
        return result;

    result = receiveDownload(url, size, signature.data(), trust, startedAt);

    auto &update = shared();
    xSemaphoreTake(update.lock, portMAX_DELAY);
    if (update.session.isDownload())
        result = update.session.finishDownload(result); // Keeps a terminal result already recorded by the loop.
    if (result != ota::Result::Installed)
        update.directOwnsSession = false;
    xSemaphoreGive(update.lock);
    return result;
}

bool canWriteNewShotSlots() { return bootImage == BootImage::Confirmed; }

bool loop(UpdateReadiness readiness, bool directRestartAllowed)
{
    const bool settled = readiness == UpdateReadiness::Ready;
    if (bootImage == BootImage::Unchecked)
        bootImage = readRunningImage();
    // A new image must run for 30 s with Bluetooth before an update may overwrite the previous one.
    static ota::Probation probation;
    bootIsConfirmed = probation.poll(settled, bootImage == BootImage::Confirmed, reachable, millis(), confirmRunningImage);

    // Never wait on flash writes or TLS I/O. Only the BLE task sends notifications.
    auto &update = shared();
    if (xSemaphoreTake(update.lock, 0) != pdTRUE)
        return updateMode;
    // Read the clock under the lock, so it is never older than the latest write's progress time.
    const uint32_t now = millis();
    // An image still on probation must not be replaced; the next request is refused as busy.
    const bool ready = settled && bootIsConfirmed;
    const bool waitForProbe = readiness == UpdateReadiness::Sampling && bootIsConfirmed;
    update.ready = ready || waitForProbe; // Direct HTTPS preflight cannot change flash.
    const bool direct = update.session.isDownload();
    const bool defer = waitForProbe && update.session.progress().phase == ota::Phase::Waiting;
    if (!defer && update.session.poll(ready, now) && !direct)
        statusPending = true;
    updateMode = update.session.active();
    bleRadioNeeded = updateMode && !update.session.isDownload();
    // A dry overfill reading or ADC error can close the valve without confirming fullness.
    const bool restart = update.session.restartDue(now) && settled && (!direct || directRestartAllowed);
    xSemaphoreGive(update.lock);
    if (restart)
        ESP.restart();
    return updateMode;
}

bool needsBleRadio() { return bleRadioNeeded; }
bool bootConfirmed() { return bootIsConfirmed; }
uint32_t slotCapacity() { return updateCapacity(); }
} // namespace firmwareUpdate
