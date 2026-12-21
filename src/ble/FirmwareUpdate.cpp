#include "FirmwareUpdate.h"
#include "Log.h"

#include <Arduino.h>
#include "NimBLE.h"
#include <Update.h>
#include <atomic>
#include <charconv>
#include <esp_crt_bundle.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <esp_transport_ssl.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

#include "FirmwareSignature.h"
#include "config/BuildIdentity.h"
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

// The SDK applies timeouts to individual socket operations. A peer can keep a TLS read blocked
// by trickling a record, so interrupt the socket independently of the worker.
struct DownloadDeadline
{
    StaticSemaphore_t lockBuffer;
    SemaphoreHandle_t lock = xSemaphoreCreateMutexStatic(&lockBuffer);
    esp_timer_handle_t timer = nullptr;
    int socket = -1;
    uint32_t startedAt = 0;
    uint32_t lastProgress = 0;
    bool preflight = true;

    bool expired(uint32_t now) const
    {
        if (preflight)
            return now - startedAt >= ota::stallTimeoutMs;
        return now - startedAt >= ota::downloadTimeoutMs || now - lastProgress > ota::stallTimeoutMs;
    }

    static void expire(void *context)
    {
        auto &deadline = *static_cast<DownloadDeadline *>(context);
        xSemaphoreTake(deadline.lock, portMAX_DELAY);
        // A callback already dispatched when disarming must not touch a later request's socket.
        if (deadline.socket >= 0 && deadline.expired(millis()))
        {
            lwip_shutdown(deadline.socket, SHUT_RDWR);
            deadline.socket = -1;
        }
        xSemaphoreGive(deadline.lock);
    }

    ota::Result arm(int fd, uint32_t start)
    {
        if (millis() - start >= ota::stallTimeoutMs)
            return ota::Result::Timeout;
        if (!timer)
        {
            esp_timer_create_args_t args{};
            args.callback = expire;
            args.arg = this;
            if (esp_timer_create(&args, &timer) != ESP_OK)
                return ota::Result::Disconnected;
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        socket = fd;
        startedAt = start;
        preflight = true;
        const bool armed = esp_timer_start_periodic(timer, 100000) == ESP_OK;
        if (!armed)
            socket = -1;
        xSemaphoreGive(lock);
        return armed ? ota::Result::None : ota::Result::Disconnected;
    }

    bool beginBody()
    {
        xSemaphoreTake(lock, portMAX_DELAY);
        const auto now = millis();
        const bool ready = !expired(now);
        if (ready)
        {
            lastProgress = now;
            preflight = false;
        }
        xSemaphoreGive(lock);
        return ready;
    }

    void wrote()
    {
        xSemaphoreTake(lock, portMAX_DELAY);
        lastProgress = millis();
        xSemaphoreGive(lock);
    }

    bool disarm()
    {
        xSemaphoreTake(lock, portMAX_DELAY);
        esp_timer_stop(timer);
        const bool timedOut = socket < 0 || expired(millis());
        socket = -1;
        xSemaphoreGive(lock);
        return timedOut;
    }
};

template <typename Number> bool decimal(std::string_view text, Number &value)
{
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

bool matchesHeader(std::string_view name, std::string_view lowercase)
{
    return name.size() == lowercase.size() && std::equal(name.begin(), name.end(), lowercase.begin(), [](char c, char l) {
        return (c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) == l;
    });
}

bool matchesLength(std::string_view value, uint32_t size)
{
    const auto start = value.find_first_not_of(" \t");
    if (start == std::string_view::npos)
        return false;
    value = value.substr(start, value.find_last_not_of(" \t") - start + 1);
    uint32_t length = 0;
    return decimal(value, length) && length == size;
}

bool validResponse(std::string_view headers, uint32_t size)
{
    const auto status = headers.substr(0, headers.find("\r\n"));
    if ((status.substr(0, 9) != "HTTP/1.1 " && status.substr(0, 9) != "HTTP/1.0 ") ||
        status.substr(9, 3) != "200" || (status.size() > 12 && status[12] != ' '))
        return false;
    headers.remove_prefix(status.size() + 2);
    bool hasLength = false;
    for (;;) // The caller supplies the full header block, including the final blank line.
    {
        const auto line = headers.substr(0, headers.find("\r\n"));
        if (line.empty())
            break;
        const auto colon = line.find(':');
        const auto name = line.substr(0, colon);
        if (colon == std::string_view::npos || name.empty() || name.find_first_of(" \t\r\n") != std::string_view::npos ||
            matchesHeader(name, "transfer-encoding"))
            return false;
        if (matchesHeader(name, "content-length"))
        {
            if (hasLength || !matchesLength(line.substr(colon + 1), size))
                return false;
            hasLength = true;
        }
        headers.remove_prefix(line.size() + 2);
    }
    return hasLength;
}

ota::Result transportError(int code)
{
    return code == ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT ? ota::Result::Timeout : ota::Result::Disconnected;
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

ota::Result receiveDownload(esp_transport_handle_t transport, uint32_t size, const uint8_t *signature, uint32_t start,
                            DownloadDeadline &deadline)
{
    char chunk[1024];
    std::string headers;
    size_t body = std::string::npos;
    while (body == std::string::npos)
    {
        const int bytes = esp_transport_read(transport, chunk, sizeof(chunk), ota::stallTimeoutMs);
        if (bytes <= 0)
            return transportError(bytes);
        // esp_transport_read returns at most the supplied buffer length.
        const auto from = headers.size() > 3 ? headers.size() - 3 : 0;
        headers.append(chunk, bytes);
        body = headers.find("\r\n\r\n", from);
        if (body != std::string::npos)
            body += 4;
        if ((body == std::string::npos ? headers.size() : body) > 8192)
            return ota::Result::BadRequest;
        if (body == std::string::npos && millis() - start >= ota::stallTimeoutMs)
            return ota::Result::Timeout;
    }
    const size_t buffered = headers.size() - body;
    if (buffered > size || !validResponse(std::string_view(headers).substr(0, body), size))
        return ota::Result::BadRequest;
    if (!deadline.beginBody())
        return ota::Result::Timeout;
    const auto admitted = admitDownload(size, signature, start);
    if (admitted != ota::Result::None)
        return admitted;
    if (buffered)
        writeDownload(reinterpret_cast<const uint8_t *>(headers.data() + body), buffered);
    deadline.wrote(); // Admission (and any buffered write) establishes the first body progress time.
    std::string{}.swap(headers);

    for (auto status = progress(); status.phase == ota::Phase::Receiving; status = progress())
    {
        const uint32_t remaining = size - status.received;
        const int bytes = esp_transport_read(transport, chunk, sizeof(chunk), ota::stallTimeoutMs);
        if (bytes <= 0)
            return transportError(bytes);
        if (uint32_t(bytes) > remaining)
            return ota::Result::BadRequest;
        writeDownload(reinterpret_cast<const uint8_t *>(chunk), bytes);
        deadline.wrote();
    }
    return progress().result;
}

ota::Result sendGet(esp_transport_handle_t transport, std::string_view authority, std::string_view resource)
{
    std::string request = "GET ";
    if (resource.empty() || resource.front() != '/')
        request += '/';
    request += resource;
    request += " HTTP/1.1\r\nHost: ";
    request += authority;
    request += "\r\nConnection: close\r\n\r\n";
    for (size_t sent = 0; sent < request.size();)
    {
        const int bytes = esp_transport_write(transport, request.data() + sent, request.size() - sent, ota::stallTimeoutMs);
        if (bytes <= 0)
            return transportError(bytes);
        sent += bytes;
    }
    return ota::Result::None;
}

ota::Result streamDownload(std::string_view address, uint32_t size, const uint8_t *signature, uint32_t start)
{
    address.remove_prefix(8); // https:// was checked before reserving.
    const auto authority = address.substr(0, address.find_first_of("/?"));
    const auto resource = address.substr(authority.size());
    const auto colon = authority.find(':');
    const auto hostname = authority.substr(0, colon);
    uint16_t port = 443;
    if (hostname.empty() || hostname.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") !=
                                std::string_view::npos ||
        (colon != std::string_view::npos && (!decimal(authority.substr(colon + 1), port) || !port)))
        return ota::Result::BadRequest;

    std::unique_ptr<std::remove_pointer_t<esp_transport_handle_t>, decltype(&esp_transport_destroy)>
        transport(esp_transport_ssl_init(), esp_transport_destroy);
    if (!transport)
        return ota::Result::Disconnected;
    esp_transport_ssl_crt_bundle_attach(transport.get(), esp_crt_bundle_attach);
    const std::string host(hostname);
    int connected;
    do
    {
        if (millis() - start >= ota::stallTimeoutMs)
            return ota::Result::Timeout;
        // A nonblocking handshake lets the worker enforce the connect timeout even on trickled TLS records.
        connected = esp_transport_connect_async(transport.get(), host.c_str(), port, ota::stallTimeoutMs);
        if (connected == 0)
            vTaskDelay(1);
    } while (connected == 0);
    if (millis() - start >= ota::stallTimeoutMs)
        return ota::Result::Timeout;
    const int socket = esp_transport_get_socket(transport.get());
    if (connected < 0 || socket < 0 || lwip_fcntl(socket, F_SETFL, 0) < 0)
        return ota::Result::Disconnected;

    static DownloadDeadline deadline;
    auto result = deadline.arm(socket, start);
    if (result != ota::Result::None)
        return result;
    result = sendGet(transport.get(), authority, resource);
    if (result == ota::Result::None)
        result = receiveDownload(transport.get(), size, signature, start, deadline);
    // Disarm before the SDK closes the socket and the descriptor can be reused.
    const bool timedOut = deadline.disarm();
    return timedOut && result == ota::Result::Disconnected ? ota::Result::Timeout : result;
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
                     const std::array<uint8_t, ota::Verifier::signatureSize> &signature)
{
    const uint32_t startedAt = millis();
    const std::string_view address(url);
    if (address.size() > 4096 || address.substr(0, 8) != "https://" ||
        std::any_of(address.begin(), address.end(), [](unsigned char c) { return c <= ' ' || c >= 127 || c == '#'; }))
        return ota::Result::BadRequest;
    auto result = reserveDownload(size);
    if (result != ota::Result::None)
        return result;

    result = streamDownload(address, size, signature.data(), startedAt);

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

bool loop(bool settled, bool boilerFilling, bool probeSettling, bool directRestartAllowed)
{
    if (bootImage == BootImage::Unchecked)
        bootImage = readRunningImage();
    static ota::Probation probation;
    bootIsConfirmed = probation.poll(settled && !boilerFilling, reachable, millis(), confirmRunningImage);

    // Never wait on flash writes or TLS I/O. Only the BLE task sends notifications.
    auto &update = shared();
    if (xSemaphoreTake(update.lock, 0) != pdTRUE)
        return updateMode;
    // Read the clock under the lock, so it is never older than the latest write's progress time.
    const uint32_t now = millis();
    // An image still on probation must not be replaced; the next request is refused as busy.
    const bool ready = settled && bootIsConfirmed && !boilerFilling;
    const bool waitForProbe = probeSettling && bootIsConfirmed && !boilerFilling;
    update.ready = ready || waitForProbe; // Direct HTTPS preflight cannot change flash.
    const bool direct = update.session.isDownload();
    const bool defer = waitForProbe && direct && update.session.progress().phase == ota::Phase::Waiting;
    if (!defer && update.session.poll(ready, now) && !direct)
        statusPending = true;
    updateMode = update.session.active();
    bleRadioNeeded = updateMode && !update.session.isDownload();
    // A dry overfill reading or ADC error can close the valve without confirming fullness.
    const bool restart = update.session.restartDue(now) && settled && !boilerFilling && (!direct || directRestartAllowed);
    xSemaphoreGive(update.lock);
    if (restart)
        ESP.restart();
    return updateMode;
}

bool needsBleRadio() { return bleRadioNeeded; }
bool bootConfirmed() { return bootIsConfirmed; }
uint32_t slotCapacity() { return updateCapacity(); }
} // namespace firmwareUpdate
