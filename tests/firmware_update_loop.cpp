// The Arduino loop must never wait on BLE: notify() waits for the NimBLE host lock, and the
// update lock is held while flash erases. The stubs throw WouldBlock where real code would wait.
#include "ble/FirmwareUpdate.h"
#include "Log.h"
#include "TestSigner.h"
#include "ble/FirmwareSignature.h"
#include "ble/FirmwareUpdateSession.h"
#include <NimBLEDevice.h>
#include <Update.h>
#include <ble/FirmwareSigningKey.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <esp_transport_ssl.h>
#include <lwip/sockets.h>
#include <string>
#include <string_view>
#include <utility>

extern "C" const char brewpilotImageTarget[ota::targetSize];
extern "C" bool verifyRollbackLater();
void appLog(const char *, const char *, ...) {}

namespace
{
void check(bool condition, const char *message)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

constexpr uint8_t idle = 0;
constexpr uint8_t waiting = 1;
constexpr uint8_t restarting = 3;
constexpr uint8_t busy = 1;
constexpr uint8_t timeout = 4;
constexpr uint8_t installed = 10;
constexpr uint8_t badSignature = 11;
constexpr uint8_t tooLarge = 3;
constexpr uint8_t disconnected = 5;
constexpr uint8_t flashError = 7;
constexpr uint8_t wrongImage = 8;
constexpr uint32_t imageSize = 0x200;

ota::Progress progress()
{
    ota::Progress snapshot{};
    check(firmwareUpdate::tryProgress(snapshot), "the session is available to read");
    return snapshot;
}

void checkVerifier(const TestSigner &signer, const uint8_t (&image)[imageSize], const uint8_t (&signature)[64])
{
    ota::SignatureVerifier verifier(signer.publicKey);
    verifier.update(image, sizeof(image));
    check(!verifier.verify(signature), "a signature cannot verify before hashing begins");

    const auto verifies = [&](ota::SignatureVerifier &v) {
        v.begin();
        v.update(image, sizeof(image));
        return v.verify(signature);
    };
    uint8_t invalidKey[65]{};
    ota::SignatureVerifier badEncoding(invalidKey);
    check(!verifies(badEncoding), "the public key must use a valid point encoding");
    invalidKey[0] = 4; // Uncompressed (0, 0) parses, but does not lie on P-256.
    ota::SignatureVerifier offCurve(invalidKey);
    check(!verifies(offCurve), "a well-encoded point off the curve is not a public key");
    check(verifies(verifier) && !verifier.verify(signature), "verification consumes the hash");

#ifdef OTA_SIGNATURE_FAULTS
    using namespace signatureFaults;
    next = GroupLoad;
    ota::SignatureVerifier noGroup(signer.publicKey);
    check(next == None && !verifies(noGroup), "a failed group load invalidates the key");
    for (const auto &[fault, skipped] : {std::pair{HashSetup, 0u}, std::pair{HashStart, 0u},
                                         std::pair{HashUpdate, 0u}, std::pair{HashFinish, 0u},
                                         std::pair{ReadScalar, 0u}, std::pair{ReadScalar, 1u}})
    {
        next = fault;
        skip = skipped;
        check(!verifies(verifier) && next == None, "a valid signature fails closed on an mbedTLS error");
        check(verifies(verifier), "a new transfer verifies after an mbedTLS error");
    }
#endif
}

struct TransferTests
{
    TestSigner &signer;
    uint8_t (&image)[imageSize];
    const std::array<uint8_t, 64> &signature;
    NimBLECharacteristic *control;
    NimBLECharacteristic *data;
    NimBLEConnInfo phone{7};

    static constexpr auto url = "https://releases.example/firmware.bin";
    static uint8_t lastResult() { return fake::notified.back()[2]; }

    void request(const std::array<uint8_t, 64> &sent = {})
    {
        uint8_t enter[ota::enterSize]{ota::enterCommand, uint8_t(imageSize), uint8_t(imageSize >> 8)};
        std::memcpy(enter + 5, sent.data(), sent.size());
        control->write(phone, enter, sizeof(enter));
    }

    void sendImage()
    {
        for (uint32_t offset = 0; offset < imageSize; offset += 128)
        {
            uint8_t packet[4 + 128]{uint8_t(offset), uint8_t(offset >> 8)};
            std::memcpy(packet + 4, image + offset, 128);
            data->writeEvent(packet, sizeof(packet), phone);
        }
    }

    ota::Result download() const { return firmwareUpdate::download(url, imageSize, signature); }

    int readChunk(char *buffer, int capacity, uint32_t &offset) const
    {
        const int count = std::min({capacity, 173, int(imageSize - offset)});
        std::memcpy(buffer, image + offset, count);
        offset += count; // Split the target field across two reads.
        return count;
    }

    void checkDownloadUrls()
    {
        using ota::Result;
        const int clients = fake::httpClients;
        const std::string longUrl = std::string(url) + '?' + std::string(4096, 'x');
        for (const auto *rejected : {longUrl.c_str(), "https://example.test/a b", "https://example.test/#fragment",
                                    "https://example.test/\x7f", "https:///asset", "https://bad_host/asset",
                                    "https://example.test:65536/a", "https://example.test:443x/a", "https://example.test:0/a"})
            check(firmwareUpdate::download(rejected, imageSize, signature) == Result::BadRequest,
                  "unsupported release URL is rejected");
        check(fake::httpClients == clients, "invalid release URLs never open a TLS client");
    }

    void checkDownloadTlsFailures()
    {
        using ota::Result;
        const int begins = fake::updateBegun;
        fake::onConnect = [] { fake::now += ota::stallTimeoutMs; };
        check(download() == Result::Timeout, "a TLS handshake that completes at the deadline is refused");
        fake::onConnect = nullptr;
        for (const int socket : {-1, 18})
        {
            fake::httpSocket = socket;
            check(download() == Result::Disconnected && fake::httpRequest.empty(),
                  "an unavailable socket or failed socket setup prevents a GET");
        }
        fake::httpSocket = 17;
        fake::onSocket = [] { fake::now += ota::downloadTimeoutMs; };
        check(download() == Result::Timeout && fake::httpRequest.empty(), "an expired worker cannot arm a new deadline");
        fake::onSocket = nullptr;
        fake::failTimerCreate = true;
        check(download() == Result::Disconnected && fake::httpRequest.empty(), "a timer allocation failure prevents a GET");
        fake::failTimerCreate = false;
        fake::failTimerStart = true;
        check(download() == Result::Disconnected && fake::httpRequest.empty(), "a timer arm failure prevents a GET");
        fake::failTimerStart = false;
        fake::failRequestWrite = true;
        check(download() == Result::Disconnected && !fake::timerDurationMs, "write failure closes TLS and disarms the timer");
        fake::failRequestWrite = false;
        check(fake::updateBegun == begins && !firmwareUpdate::loop(true, false), "TLS setup failures leave the machine unlocked");
    }

    void checkDownloadAdmission()
    {
        using ota::Phase;
        using ota::Result;
        bool settled = true;
        fake::onDelay = [&] { firmwareUpdate::loop(settled, false); };
        fake::now = 30000;
        fake::imageState = ESP_OTA_IMG_PENDING_VERIFY;
        check(!firmwareUpdate::loop(true, false) && !firmwareUpdate::canWriteNewShotSlots(),
              "a pending image that has not advertised cannot write new shot slots");
        check(download() == Result::Busy && fake::imageState == ESP_OTA_IMG_PENDING_VERIFY &&
                  fake::confirmations == 0 && fake::updateBegun == 0,
              "without BLE a pending image remains eligible for rollback and cannot be replaced via HTTPS");
        firmwareUpdate::advertising();
        settled = false;
        firmwareUpdate::loop(settled, false);
        check(download() == Result::Busy && fake::httpClients == 0, "a busy machine does not start an HTTPS request");
        settled = true;
        firmwareUpdate::loop(true, false);
        check(fake::confirmations == 1 && fake::httpClients == 0 && firmwareUpdate::canWriteNewShotSlots(),
              "one offline boot confirmation releases the shot slot fence and permits direct admission");
        checkDownloadUrls();

        check(firmwareUpdate::download("http://releases.example/fw", imageSize, signature) == Result::BadRequest &&
                  firmwareUpdate::download(url, 1, signature) == Result::BadRequest &&
                  firmwareUpdate::download(url, 0x1E0001, signature) == Result::TooLarge && fake::httpClients == 0,
              "an insecure URL or invalid image size never reaches the HTTP client");
        request(signature);
        check(download() == Result::Busy && progress().phase == Phase::Waiting && !progress().direct,
              "a direct request cannot take over a pending BLE transfer");
        firmwareUpdate::disconnected(7);

        fake::httpInitFails = true;
        check(download() == Result::Disconnected && fake::httpOpens == 0 && fake::httpCleanups == 0,
              "failed allocation does not start a request");
        fake::httpInitFails = false;
        fake::connectResult = -1;
        check(download() == Result::Disconnected && fake::httpCleanups == 1,
              "a connection failure aborts and closes the initialized client");
        fake::connectResult = 0;
        check(download() == Result::Timeout && fake::updateBegun == 0 && !firmwareUpdate::loop(true, false),
              "a TLS handshake that never completes cannot lock controls or flash");
        fake::connectResult = 1;
        checkDownloadTlsFailures();
        fake::httpLength = -2;
        check(download() == Result::Timeout, "a header stall aborts");
        fake::httpLength = -1;
        check(download() == Result::Disconnected, "a broken header response aborts");
        fake::httpLength = imageSize - 1;
        check(download() == Result::BadRequest, "the response must promise the requested size");
        fake::httpLength = imageSize;
        for (const auto status : {302, 404})
        {
            fake::httpStatus = status;
            check(download() == Result::BadRequest, "the engine refuses redirects and error responses");
        }
        fake::httpStatus = 200;
        fake::extraHeaders = "Transfer-Encoding: chunked\r\n";
        check(download() == Result::BadRequest, "the engine requires a non-chunked response");
        fake::extraHeaders = "Content-Length: 12\r\n";
        check(download() == Result::BadRequest, "the engine rejects ambiguous framing before flash starts");
        fake::extraHeaders.clear();
        control->readEvent(phone);
        check(control->getValue()[2] == disconnected, "preflight failures preserve the most recent BLE status");

        fake::onDelay = nullptr;
        fake::httpCleanup = [] { firmwareUpdate::loop(true, false); };
        check(download() == Result::Timeout && fake::updateBegun == 0,
              "a late loop decision after the admission deadline cannot open flash");
        fake::httpCleanup = nullptr;
        fake::onDelay = [&] { firmwareUpdate::loop(settled, false); };
        fake::httpHeaders = [&] {
            check(!firmwareUpdate::loop(true, false) && fake::updateBegun == 0 && progress().phase == Phase::Idle,
                  "controls stay unlocked while awaiting headers");
            const auto notifications = fake::notified.size();
            control->subscribe(phone, 1);
            const uint8_t enter[ota::enterSize]{ota::enterCommand};
            NimBLEConnInfo other(8);
            control->write(other, enter, sizeof(enter));
            phone.encrypted = false;
            control->writeEvent(enter, sizeof(enter), phone);
            phone.encrypted = true;
            const uint8_t invalid[ota::enterSize]{};
            control->write(phone, invalid, sizeof(invalid));
            check(fake::notified.size() == notifications, "only an encrypted, subscribed Enter writer gets Busy");
            request(signature);
            check(fake::notified.size() == notifications + 1 && lastResult() == busy,
                  "preflight rejects a competing BLE Enter with a targeted Busy");
            control->subscribe(phone, 0);
            check(progress().phase == Phase::Idle && download() == Result::Busy,
                  "the preflight reservation excludes both BLE and direct requests");
            settled = false;
        };
        check(download() == Result::Busy && fake::updateBegun == 0,
              "if machine readiness changes during preflight, reject rather than queue");
        fake::httpHeaders = nullptr;
        for (const bool wet : {false, true})
        {
            firmwareUpdate::loop(false, false, true);
            unsigned passes = 0;
            fake::onDelay = [&] {
                if (passes++ == 0)
                    check(!firmwareUpdate::loop(false, false, true) && fake::updateBegun == 0,
                          "routine probe settling waits without opening flash");
                else
                    firmwareUpdate::loop(wet, !wet);
            };
            fake::failBegin = wet;
            check(download() == (wet ? Result::FlashError : Result::Busy) && passes == 2 && fake::updateBegun == int(wet),
                  "only a new wet reading admits the waiting update");
        }
        fake::failBegin = false;
        fake::onDelay = [] { firmwareUpdate::loop(true, false); };
        check(!firmwareUpdate::loop(true, false) && fake::updateBegun == 1, "idle does not resume a rejected download");
    }

    void checkDownloadHeaders()
    {
        using ota::Result;
        const int begins = fake::updateBegun;
        for (const char *response : {"OTHER/1.1 200 OK\r\nContent-Length: 512\r\n\r\n",
                                     "HTTP/1.1 2000\r\nContent-Length: 512\r\n\r\n",
                                     "HTTP/1.1 200OK\r\nContent-Length: 512\r\n\r\n",
                                     "HTTP/1.1 200 OK\r\nUnexpected\r\n\r\n",
                                     "HTTP/1.1 200 OK\r\n: 512\r\n\r\n",
                                     "HTTP/1.1 200 OK\r\n Content-Length: 512\r\n\r\n",
                                     "HTTP/1.1 200 OK\r\nContent-Length: \t\r\n\r\n",
                                     "HTTP/1.1 200 OK\r\nContent-Length: unknown\r\n\r\n",
                                     "HTTP/1.1 200 OK\r\nContent-Length: 512oops\r\n\r\n",
                                     "HTTP/1.1 200 OK\r\nServer: release-store\r\n\r\n"})
        {
            fake::rawResponse = response;
            check(download() == Result::BadRequest && fake::updateBegun == begins, "invalid framing cannot open flash");
        }
        fake::rawResponse = "HTTP/1.1 200 OK\r\nX-Long: " + std::string(8192, 'x') + "\r\n\r\n";
        check(download() == Result::BadRequest && fake::updateBegun == begins, "HTTP headers have a hard size limit");
        fake::rawResponse.clear();
        fake::bufferedBody = std::string(imageSize + 1, 'x');
        check(download() == Result::BadRequest && fake::updateBegun == begins, "surplus data in the header read is rejected");
        fake::bufferedBody.clear();

        const std::string prefix = "HTTP/1.1 200\r\nContent-Length: 512\r\nX-Long: ";
        const auto padding = std::string(8192 - prefix.size() - 4, 'x');
        fake::bufferedBody = std::string(imageSize, 'x');
        fake::rawResponse = prefix + padding + "x\r\n\r\n";
        check(download() == Result::BadRequest && fake::updateBegun == begins,
              "a complete header one byte over the limit is rejected without flash");
        fake::rawResponse = prefix + padding + "\r\n\r\n";
        fake::failBegin = true;
        check(download() == Result::FlashError && fake::updateBegun == begins + 1,
              "a bare 200 and an 8 KiB header with coalesced body bytes reach flash admission");
        fake::bufferedBody.clear();

        fake::rawResponse = "HTTP/1.0 200 OK\r\nContent-Weight: 12\r\nContent-Length: 512\r\n\r\n";
        for (const auto &[address, requestLine] : {std::pair{"https://releases.example:8443", "GET / HTTP/1.1\r\n"},
                                                   std::pair{"https://releases.example:8443?asset=x", "GET /?asset=x HTTP/1.1\r\n"}})
        {
            check(firmwareUpdate::download(address, imageSize, signature) == Result::FlashError,
                  "valid fixed-length response reaches flash admission, which can fail");
            check(fake::httpRequest.find(requestLine) == 0 && fake::httpPort == 8443,
                  "a release URL without a path defaults to / and preserves its query and port");
        }
        fake::failBegin = false;
        fake::rawResponse.clear();
    }

    void checkDownloadTransfer()
    {
        using ota::Result;
        uint32_t offset = 0;
        fake::httpRead = [&](char *buffer, int capacity) {
            if (offset == 0)
                return readChunk(buffer, capacity, offset);
            const auto snapshot = progress();
            check(snapshot.direct && snapshot.received == 173, "another task can distinguish direct progress from BLE");
            return -1;
        };
        int aborts = fake::updateAborted;
        int opens = fake::httpOpens;
        check(download() == Result::Disconnected && fake::updateAborted == aborts + 1 && fake::httpOpens == opens + 1 &&
                  fake::updateEndAttempts == 0, "EOF after partial data aborts without retrying or selecting an image");
        fake::now += ota::stallTimeoutMs + 1;
        check(!firmwareUpdate::loop(true, false) && fake::httpOpens == opens + 1 && !fake::restarted,
              "after interruption the machine resumes service with no automatic request or reboot");

        fake::httpRead = [](char *, int) { return ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT; };
        check(download() == Result::Timeout, "the HTTP client's read timeout ends the transfer");
    }

    void checkStalledDownload()
    {
        using ota::Phase;
        using ota::Result;
        uint32_t offset = 0;
        // A BLE result can still be pending when a direct worker takes the reservation.
        request(signature);
        check(!firmwareUpdate::loop(false, false) && !firmwareUpdate::loop(true, false), "restore readiness after a BLE rejection");
        control->subscribe(phone, 1);
        const auto notifications = fake::notified.size();
        fake::httpRead = [&](char *buffer, int capacity) {
            check(firmwareUpdate::loop(true, false) && !firmwareUpdate::needsBleRadio(),
                  "the direct transfer locks brewing without pausing Wi-Fi and MQTT");
            firmwareUpdate::publishPending();
            check(download() == Result::Busy, "a competing direct request is rejected without being queued");
            const uint8_t packet[5]{};
            data->writeEvent(packet, sizeof(packet), phone);
            control->readEvent(phone);
            check(control->getValue()[1] == idle && control->getValue()[2] == busy,
                  "the BLE client sees busy rather than the direct download's offset");
            firmwareUpdate::disconnected(7);
            check(progress().phase == Phase::Receiving, "BLE traffic cannot cancel a direct transfer");
            if (offset == 0)
            {
                fake::now += 5000;
                return readChunk(buffer, capacity, offset);
            }
            fake::now += ota::stallTimeoutMs;
            check(firmwareUpdate::loop(true, false), "the shared stall deadline allows exactly 30 seconds");
            fake::pollTimer(fake::now);
            check(fake::shutdownSocket == -1, "recently written progress keeps the socket open through 30 seconds");
            ++fake::now;
            check(!firmwareUpdate::loop(false, false, true),
                  "an active download still expires at the stall deadline during a routine probe sample");
            fake::now += 100;
            fake::pollTimer(fake::now);
            check(fake::shutdownSocket == 17, "the timer interrupts a TLS read after the body stalls");
            return readChunk(buffer, capacity, offset); // Already-buffered TLS data still arrives too late.
        };
        fake::httpCleanup = [&] {
            request(signature);
            check(download() == Result::Busy && progress().result == Result::Timeout,
                  "late requests cannot replace the terminal result before the HTTP worker closes");
        };
        check(download() == Result::Timeout && fake::updateEndAttempts == 0,
              "late data does not resurrect or restart an expired transfer");
        control->subscribe(phone, 1);
        firmwareUpdate::publishPending();
        control->readEvent(phone);
        check(!progress().direct && !progress().received && control->getValue()[2] == 0 &&
                  fake::notified.size() == notifications,
              "direct status never reaches encrypted BLE notifications or idle status");
        fake::httpCleanup = nullptr;
        fake::httpRead = nullptr;
        fake::shutdownSocket = -1;
    }

    void checkDownloadDeadline()
    {
        using ota::Result;
        const uint32_t preflightStart = fake::now;
        fake::httpHeaders = [preflightStart] {
            fake::now += 10000;
            fake::pollTimer(fake::now);
            check((fake::shutdownSocket == 17) == (fake::now - preflightStart >= ota::stallTimeoutMs),
                  "periodic checks leave the socket open until the preflight deadline");
        };
        const int begins = fake::updateBegun;
        check(download() == Result::Timeout && fake::shutdownSocket == 17 && fake::updateBegun == begins,
              "the 30-second preflight deadline interrupts trickled headers without opening flash");
        fake::shutdownSocket = -1;
        fake::bufferedBody = "x"; // The complete response arrives on the deadline in one TLS read.
        fake::httpHeaders = [] { fake::now += ota::stallTimeoutMs; };
        check(download() == Result::Timeout && fake::updateBegun == begins,
              "valid headers arriving at the deadline cannot open flash even before the timer runs");
        fake::httpStatus = 404;
        fake::httpHeaders = [] {
            fake::now += ota::stallTimeoutMs;
            fake::pollTimer(fake::now);
        };
        check(download() == Result::BadRequest && fake::shutdownSocket == 17 && fake::updateBegun == begins,
              "socket expiry does not replace a specific HTTP rejection with Timeout");
        fake::shutdownSocket = -1;
        fake::httpStatus = 200;
        fake::bufferedBody.clear();
        fake::httpHeaders = nullptr;

        fake::httpRead = [](char *, int) {
            fake::now += ota::stallTimeoutMs + 100;
            fake::pollTimer(fake::now);
            return -1;
        };
        check(download() == Result::Timeout && fake::shutdownSocket == 17 && fake::updateBegun == begins + 1,
              "the worker reports Timeout when socket expiry causes a generic read error before the loop polls");
        fake::shutdownSocket = -1;
        fake::now = UINT32_MAX - 5000; // Cross millis() rollover during an active download.
        const uint32_t start = fake::now;
        fake::httpRead = [start](char *, int) {
            fake::now += 20000;
            fake::pollTimer(fake::now);
            const bool expired = fake::now - start >= ota::downloadTimeoutMs;
            check(firmwareUpdate::loop(true, false) != expired,
                  "the machine stays locked before the wall deadline and unlocks at it despite regular progress");
            if (!expired)
                return 1;
            check(fake::shutdownSocket == 17, "the timer interrupts a read in the SDK at the wall deadline");
            return -1;
        };
        check(download() == Result::Timeout && fake::updateEndAttempts == 0 && !fake::timerDurationMs,
              "regular progress cannot extend the total deadline");
        fake::httpRead = nullptr;

        fake::shutdownSocket = -1;
        const auto dispatched = fake::timer;
        dispatched.callback(dispatched.arg); // The previous callback was dispatched before disarm.
        check(fake::shutdownSocket == -1, "a dispatched callback cannot touch a closed socket");
        fake::httpHeaders = [dispatched] {
            dispatched.callback(dispatched.arg);
            check(fake::shutdownSocket == -1, "a stale callback cannot interrupt a younger request on a reused descriptor");
        };
        fake::httpStatus = 404;
        check(download() == Result::BadRequest, "the next socket remains usable after a timeout");
        fake::httpStatus = 200;
        fake::httpHeaders = nullptr;
    }

    void checkLateDownload()
    {
        using ota::Result;
        fake::httpRead = [](char *buffer, int) {
            fake::now += ota::stallTimeoutMs + 1;
            buffer[0] = 'x';
            return 1;
        };
        check(download() == Result::Timeout, "a write arriving after the stall deadline loses even before the loop polls");

        const int begins = fake::updateBegun;
        uint32_t start = fake::now;
        fake::httpHeaders = [&] { fake::now = start + ota::stallTimeoutMs - 1; };
        fake::onDelay = nullptr;
        check(download() == Result::Timeout && fake::updateBegun == begins,
              "waiting for admission cannot outlast its own deadline");
        fake::onDelay = [] { firmwareUpdate::loop(true, false); };
        fake::httpHeaders = nullptr;

        uint32_t end = fake::now + ota::downloadTimeoutMs;
        fake::httpRead = [&](char *buffer, int) {
            fake::now += std::min<uint32_t>(20000, end - fake::now);
            buffer[0] = 0;
            return 1;
        };
        check(download() == Result::Timeout && fake::updateBegun == begins + 1,
              "the worker discards bytes that arrive exactly at the total deadline");

#ifdef OTA_SIGNATURE_FAULTS
        size_t offset = 0;
        end = fake::now + ota::downloadTimeoutMs;
        fake::httpRead = [&](char *buffer, int capacity) {
            check(capacity >= int(imageSize), "the final read has room for the complete test image");
            fake::now += std::min<uint32_t>(20000, end - fake::now - 1);
            const size_t bytes = fake::now == end - 1 ? imageSize - offset : 1;
            std::memcpy(buffer, image + offset, bytes);
            offset += bytes;
            return int(bytes);
        };
        signatureFaults::onHashFinish = [] { ++fake::now; };
        check(download() == Result::Timeout && fake::updateEndAttempts == 0,
              "verification extending past the deadline cannot select the boot slot");
        signatureFaults::onHashFinish = nullptr;
#endif
        fake::httpHeaders = nullptr;
        fake::httpRead = nullptr;
    }

    void checkDownloadWriteFailures()
    {
        using ota::Result;
        uint32_t offset = 0;
        fake::httpRead = [&](char *buffer, int capacity) { return readChunk(buffer, capacity, offset); };
        fake::shortWrite = true;
        check(download() == Result::FlashError && fake::updateEndAttempts == 0, "a short flash write skips boot selection");
        fake::shortWrite = false;

        fake::httpRead = [&](char *buffer, int capacity) {
            if (offset < 2 * 173)
                return readChunk(buffer, capacity, offset);
            const int remaining = imageSize - offset;
            std::memcpy(buffer, image + offset, remaining);
            buffer[remaining] = 'x';
            return remaining + 1;
        };
        offset = 0;
        check(download() == Result::BadRequest && fake::updateEndAttempts == 0, "an oversized final read skips boot selection");
        fake::httpRead = [&](char *buffer, int capacity) {
            return offset < imageSize - 1 ? readChunk(buffer, std::min<int>(capacity, imageSize - 1 - offset), offset) : -1;
        };
        offset = 0;
        check(download() == Result::Disconnected && fake::updateEndAttempts == 0, "one missing final byte skips boot selection");
        fake::httpRead = [&](char *buffer, int capacity) { return readChunk(buffer, capacity, offset); };
        offset = 0;
        fake::failEnd = true;
        check(download() == Result::FlashError && fake::updateEndAttempts == 1 && fake::updateEnded == 0,
              "failed Update.end never selects the next boot slot");
        fake::failEnd = false;
        fake::httpRead = nullptr;
    }

    void checkDownloadInstall()
    {
        using ota::Result;
        uint32_t offset = 0;
        const int attempts = fake::updateEndAttempts;
        fake::httpRead = [&](char *buffer, int capacity) { return readChunk(buffer, capacity, offset); };

        image[ota::targetOffset + 63] ^= 1;
        check(firmwareUpdate::download(url, imageSize, signer.sign(image, sizeof(image))) == Result::WrongImage &&
                  fake::updateEndAttempts == attempts, "even validly signed bytes for another target cannot select a boot slot");
        image[ota::targetOffset + 63] ^= 1;
        offset = 0;
        auto wrong = signature;
        wrong[10] ^= 1;
        check(firmwareUpdate::download(url, imageSize, wrong) == Result::BadSignature && fake::updateEndAttempts == attempts,
              "a direct download with an invalid signature cannot select a boot slot");
        offset = 81;
        fake::bufferedBody.assign(reinterpret_cast<const char *>(image), offset);
        control->subscribe(phone, 1);
        const auto checkBleWhileFlashing = [&] {
            const auto notifications = fake::notified.size();
            const auto status = control->read(phone);
            check(status == std::vector<uint8_t>({1, idle, busy, 0, 0, 0, 0, 0, 0, 0, 0, 0}),
                  "BLE reads Busy without waiting on flash or leaking direct progress");
            request(signature);
            const uint8_t abort = ota::abortCommand;
            control->write(phone, &abort, 1);
            data->write(phone, &abort, 1);
            check(fake::notified.size() == notifications + 1 && lastResult() == busy,
                  "Enter gets Busy during flash while abort and data are ignored");
            firmwareUpdate::disconnected(7);
            control->subscribe(phone, 1);
        };
        fake::onUpdateWrite = checkBleWhileFlashing;
        fake::onUpdateEnd = [&] {
            checkBleWhileFlashing();
            fake::now += ota::downloadTimeoutMs;
            fake::pollTimer(fake::now);
            check(fake::shutdownSocket == 17, "the deadline can close TLS during non-cancellable boot selection");
        };
        const auto signedUrl = std::string(url) + "?signature=" + std::string(3500, 'a');
        check(firmwareUpdate::download(signedUrl.c_str(), imageSize, signature) == Result::Installed &&
                  progress().received == imageSize &&
                  fake::updateEnded == 1 && fake::httpCleanups == fake::httpClients - 1,
              "only the complete matching signed download selects a boot slot, and every opened client is cleaned up");
        fake::onUpdateWrite = nullptr;
        fake::onUpdateEnd = nullptr;
        fake::bufferedBody.clear();
        const auto expectedGet = "GET " + signedUrl.substr(std::string_view("https://releases.example").size()) +
                                 " HTTP/1.1\r\nHost: releases.example\r\nConnection: close\r\n\r\n";
        check(fake::httpRequest == expectedGet && fake::httpHost == "releases.example" && fake::httpPort == 443 &&
                  fake::attachBundle == esp_crt_bundle_attach && fake::connectTimeout == int(ota::stallTimeoutMs),
              "HTTPS preserves the entire signed request target and uses the SDK trust bundle");
        control->readEvent(phone);
        check(control->getValue()[2] == busy, "BLE must not mistake direct boot selection for its own success");
        check(firmwareUpdate::loop(true, false) && !firmwareUpdate::needsBleRadio() && !fake::restarted,
              "direct progress can still publish during the restart grace period");
        fake::now += ota::downloadRestartDelayMs - 1;
        check(firmwareUpdate::loop(true, false) && !fake::restarted, "direct OTA gives HA the entire restart grace");
        ++fake::now;
        check(firmwareUpdate::loop(false, true) && !fake::restarted, "the boiler safety fill delays direct restart too");
        fake::now += ota::downloadTimeoutMs;
        check(firmwareUpdate::loop(false, false) && !fake::restarted && download() == Result::Busy,
              "an unconfirmed boiler keeps restart locked out indefinitely and excludes new downloads");
        check(firmwareUpdate::loop(true, false, false, false) && !fake::restarted,
              "a settled direct install still waits for the machine to finish its outcome record");
        check(firmwareUpdate::loop(true, false) && fake::restarted, "direct install restarts only when settled");
        fake::httpRead = nullptr;
    }

    void checkBoot(std::string_view boot)
    {
        fake::readImageState = ESP_OK;
        if (boot == "usb")
            fake::readImageState = ESP_ERR_NOT_FOUND;
        else if (boot == "factory")
            fake::readImageState = ESP_ERR_NOT_SUPPORTED;
        else if (boot == "read-error")
            fake::readImageState = ESP_FAIL;
        const bool failedProbation = boot == "read-error" || boot == "mark-error";
        if (failedProbation)
            fake::imageState = ESP_OTA_IMG_PENDING_VERIFY;
        if (boot == "mark-error")
            fake::markImageValid = ESP_FAIL;
        firmwareUpdate::advertising();
        check(firmwareUpdate::slotCapacity() == (boot == "no-slot" ? 0u : 0x1e0000u), "offers use the real slot capacity");
        fake::now = 29999;
        check(!firmwareUpdate::loop(true, false) && fake::stateReads == 1 && fake::confirmations == 0,
              "read the slot state before persistence, without skipping OTA probation");
        check(firmwareUpdate::canWriteNewShotSlots() == !failedProbation,
              "USB, factory and confirmed images need not defer new shot slots");
        check(!firmwareUpdate::bootConfirmed(), "release offers still wait for OTA probation");
        check(!firmwareUpdate::loop(false, false, true), "probe settling cannot bypass probation");
        check(download() == ota::Result::Busy && fake::httpClients == 0,
              "permission to persist shot slots does not bypass the OTA admission delay");
        ++fake::now;
        check(!firmwareUpdate::loop(true, true) && fake::confirmations == 0, "probation waits for safety fill");
        check(!firmwareUpdate::loop(true, false) && firmwareUpdate::canWriteNewShotSlots() == !failedProbation,
              "the shared boot check retains the write fence if confirmation fails");
        check(firmwareUpdate::bootConfirmed() != failedProbation, "published confirmation agrees with OTA admission");
        request(signature);
        if (boot == "no-slot")
            check(lastResult() == tooLarge && !firmwareUpdate::loop(true, false) && fake::updateBegun == 0,
                  "a board without an update slot rejects the request without touching flash");
        else if (failedProbation)
        {
            check(!firmwareUpdate::loop(true, false), "failed probation blocks a replacement image");
            firmwareUpdate::publishPending();
            check(lastResult() == busy && fake::updateBegun == 0 && !fake::restarted,
                  "failed probation reports busy and keeps the current boot selection");
            check(fake::imageState == ESP_OTA_IMG_PENDING_VERIFY, "failed probation leaves rollback armed");
            check(download() == ota::Result::Busy && fake::httpClients == 0,
                  "failed boot confirmation also blocks direct OTA before opening HTTPS");
        }
        else
            check(firmwareUpdate::loop(true, false) && fake::updateBegun == 1,
                  "USB-flashed and already valid images permit updates without rewriting metadata");
        firmwareUpdate::loop(true, false);
        check(fake::stateReads == (boot == "read-error" ? 2 : 1) && fake::confirmations == (boot == "mark-error" ? 1 : 0),
              "probation only retries unreadable state and only marks a pending image");
    }

    void checkBleTransfer();
    void checkBleInstall();
};

void TransferTests::checkBleTransfer()
{
    phone.encrypted = false;
    request(signature);
    check(control->read(phone).empty() && progress().phase == ota::Phase::Idle,
          "an unencrypted peer cannot read OTA status or reserve an update");
    phone.encrypted = true;

    // A freshly installed image is on probation for 30 s and refuses the next update.
    fake::imageState = ESP_OTA_IMG_PENDING_VERIFY;
    request();
    check(!firmwareUpdate::loop(true, false) && lastResult() != busy,
          "the busy status waits for the BLE task");
    firmwareUpdate::publishPending();
    check(lastResult() == busy && fake::confirmations == 0, "an image on probation refuses updates");
    fake::now = 30000;
    check(!firmwareUpdate::loop(true, false) && fake::confirmations == 0,
          "an image that does not advertise stays on probation");
    request();
    firmwareUpdate::loop(true, false);
    firmwareUpdate::publishPending();
    check(lastResult() == busy, "and still refuses updates");
    firmwareUpdate::advertising();
    check(!firmwareUpdate::loop(true, false) && fake::confirmations == 1 && fake::imageState == ESP_OTA_IMG_VALID,
          "the loop confirms the image after 30 s once it advertises");

    request();
    control->readEvent(phone);
    check(control->getValue() == fake::notified.back() && control->getValue()[1] == waiting,
          "a read returns the same waiting status as the request notification");
    auto notifications = fake::notified.size();
    request();
    check(fake::notified.size() == notifications, "a duplicate request does not send a new status");
    fake::notified.clear();
    fake::bleHostBlocked = true;
    check(!firmwareUpdate::loop(false, false), "an unsettled machine refuses the update");
    check(fake::notified.empty(), "the loop leaves the busy status to the BLE task");
    fake::bleHostBlocked = false;
    firmwareUpdate::publishPending();
    check(fake::notified.size() == 1 && fake::notified[0][1] == idle && lastResult() == busy,
          "the BLE task sends the busy status");
    firmwareUpdate::publishPending();
    check(fake::notified.size() == 1, "a status is sent once");

    // The probe settles for 50 ms every 2 s. A request in that window waits for the reading.
    request();
    check(!firmwareUpdate::loop(false, false, true) && progress().phase == ota::Phase::Waiting,
          "a routine probe sample defers a Bluetooth request instead of refusing it");
    check(!firmwareUpdate::loop(false, false) && progress().phase == ota::Phase::Idle && fake::updateBegun == 0,
          "a dry reading then refuses the deferred request without opening flash");
    firmwareUpdate::publishPending();
    check(lastResult() == busy, "and reports busy");
    fake::notified.resize(1);

    fake::linkEncrypted = false;
    request();
    check(fake::notified.size() == 1, "a remembered subscriber receives nothing after losing encryption");
    fake::linkEncrypted = true;
    fake::bleHostBlocked = true;
    check(firmwareUpdate::loop(true, false), "a settled machine enters update mode while the BLE host is blocked");
    check(firmwareUpdate::needsBleRadio(), "BLE OTA retains its exclusive radio mode");
    fake::lockHeldByBle = true;
    ota::Progress snapshot{};
    check(!firmwareUpdate::tryProgress(snapshot), "a status poll skips a flash operation instead of blocking");
    check(firmwareUpdate::loop(true, false), "while BLE holds the update lock the loop keeps update mode without waiting");
    fake::lockHeldByBle = false;
    fake::now += 30001;
    check(!firmwareUpdate::loop(true, false), "a stalled update ends update mode while the BLE host is blocked");
    fake::bleHostBlocked = false;
    firmwareUpdate::publishPending();
    check(lastResult() == timeout, "the BLE task sends the timeout");

    uint8_t first[ota::offsetSize + 128]{};
    std::memcpy(first + ota::offsetSize, image, 128);
    notifications = fake::notified.size();
    data->writeEvent(first, sizeof(first), phone);
    check(fake::notified.size() == notifications, "a late packet after timeout has no effect");

    int aborts = fake::updateAborted;
    request();
    check(firmwareUpdate::loop(true, false), "a transfer starts before testing disconnects");
    phone.encrypted = false;
    const uint8_t cancel = ota::abortCommand;
    control->write(phone, &cancel, sizeof(cancel));
    data->write(phone, first, sizeof(first));
    const auto receiving = progress();
    check(receiving.phase == ota::Phase::Receiving && !receiving.received,
          "an unencrypted link cannot cancel a transfer or feed image bytes");
    phone.encrypted = true;
    notifications = fake::notified.size();
    NimBLEConnInfo other(8);
    data->writeEvent(first, sizeof(first), other);
    data->writeEvent(first, ota::offsetSize, phone);
    check(fake::notified.size() == notifications, "another owner's packet and an empty payload are ignored");
    const uint8_t wrongOffset[]{1, 0, 0, 0, image[0]};
    uint8_t oversized[ota::offsetSize + ota::maxPayload + 1]{};
    data->writeEvent(wrongOffset, sizeof(wrongOffset), phone);
    data->writeEvent(oversized, sizeof(oversized), phone);
    check(fake::notified.size() == notifications + 2 && fake::notified.back()[4] == 0,
          "wrong offsets and oversized packets report the unchanged offset");
    data->writeEvent(first, sizeof(first), phone);
    const uint8_t overrun[ota::offsetSize + ota::maxPayload]{128};
    data->writeEvent(overrun, sizeof(overrun), phone);
    check(fake::notified.size() == notifications + 3 && fake::notified.back()[4] == 128,
          "a legal-size packet beyond the image end reports the unchanged offset");

    notifications = fake::notified.size();
    firmwareUpdate::disconnected(8);
    check(fake::notified.size() == notifications && fake::updateAborted == aborts,
          "an unrelated disconnection does not cancel the transfer or send a status");
    firmwareUpdate::disconnected(7);
    ++aborts;
    check(fake::notified.size() == notifications && fake::updateAborted == aborts && !firmwareUpdate::loop(true, false),
          "disconnecting the owner aborts flash without notifying the disconnected phone");
    control->readEvent(phone);
    check(control->getValue()[2] == disconnected, "the last result remains readable after reconnect");
    control->subscribe(phone, 1);

    request();
    fake::failBegin = true;
    check(!firmwareUpdate::loop(true, false), "flash setup failure refuses update mode");
    firmwareUpdate::publishPending();
    check(lastResult() == flashError && fake::updateAborted == aborts, "flash setup failure leaves no write to abort");
    fake::failBegin = false;

    request();
    check(firmwareUpdate::loop(true, false), "a transfer starts before testing a short flash write");
    fake::shortWrite = true;
    data->writeEvent(first, sizeof(first), phone);
    ++aborts;
    check(lastResult() == flashError && fake::updateAborted == aborts && fake::updateEndAttempts == 0,
          "a short write aborts the transfer without selecting an image");
    fake::shortWrite = false;
}

void TransferTests::checkBleInstall()
{
    int aborts = fake::updateAborted;
    image[ota::targetOffset] ^= 1;
    request(signer.sign(image, sizeof(image)));
    check(firmwareUpdate::loop(true, false), "a signed transfer starts before receiving the target field");
    sendImage();
    image[ota::targetOffset] ^= 1;
    ++aborts;
    check(lastResult() == wrongImage && fake::updateAborted == aborts && fake::updateEndAttempts == 0,
          "a valid signature cannot install an image for a different target");

    // The right image with a signature that is wrong never reaches the restart and is never selected for boot.
    auto wrong = signature;
    wrong[10] ^= 1;
    request(wrong);
    check(firmwareUpdate::loop(true, false), "an update with a wrong signature starts");
    sendImage();
    check(fake::notified.back()[1] == idle && lastResult() == badSignature && fake::updateEndAttempts == 0,
          "a wrong signature ends the update with result 11 and selects nothing");
    fake::now += 1000;
    check(!firmwareUpdate::loop(true, false) && !fake::restarted, "the machine does not restart");
    request(signer.sign(reinterpret_cast<const uint8_t *>("another image"), 13));
    check(firmwareUpdate::loop(true, false), "an update signed for another image starts");
    sendImage();
    check(lastResult() == badSignature && fake::updateEndAttempts == 0, "a signature for another image is refused");

    aborts = fake::updateAborted;
    request(signature);
    check(firmwareUpdate::loop(true, false), "a signed transfer starts before testing a boot selection error");
    fake::failEnd = true;
    sendImage();
    ++aborts;
    check(lastResult() == flashError && fake::updateEndAttempts == 1 && fake::updateEnded == 0 &&
              fake::updateAborted == aborts,
          "boot selection failure aborts an otherwise valid image");
    fake::now += 1000;
    check(!firmwareUpdate::loop(true, false) && !fake::restarted, "failed boot selection never restarts");
    fake::failEnd = false;

    // A complete, matching, signed image restarts the board, but never in the middle of a safety fill.
    request(signature);
    check(firmwareUpdate::loop(true, false), "the next update starts");
    sendImage();
    check(fake::notified.back()[1] == restarting && lastResult() == installed && fake::updateEnded == 1,
          "the signed image is installed");
    fake::now += 999;
    check(firmwareUpdate::loop(true, false) && !fake::restarted, "the installed status gets a full second before reboot");
    ++fake::now;
    check(firmwareUpdate::loop(true, true) && !fake::restarted, "a running safety fill delays the restart");
    check(firmwareUpdate::loop(false, false) && !fake::restarted, "an inactive valve is not proof of a full boiler");
    check(firmwareUpdate::loop(true, false) && fake::restarted, "the board restarts once the fill has finished");

    std::puts("PASS: firmware update loop never waits on BLE, honours probation, verifies signatures and restarts after a fill");
}
} // namespace

int main(int argc, char **argv)
{
    // Probation and update-slot capacity are initialized once per boot. Each mode runs in a fresh process.
    check(argc <= 2, "pass at most one boot scenario");
    const std::string_view boot = argc == 2 ? argv[1] : "pending";
    check(boot == "pending" || boot == "download" || boot == "usb" || boot == "factory" || boot == "valid" ||
              boot == "read-error" || boot == "mark-error" || boot == "no-slot", "unknown boot scenario");
    fake::haveUpdateSlot = boot != "no-slot";
    check(verifyRollbackLater(), "Arduino must leave rollback confirmation to the loop");

    // The real mbedTLS verifier checks signatures from a key pair made here; the firmware's own key is not needed.
    TestSigner signer;
    std::memcpy(ota::signingKey, signer.publicKey, sizeof(ota::signingKey));
    uint8_t image[imageSize]{};
    std::memcpy(image + ota::targetOffset, brewpilotImageTarget, ota::targetSize);
    const auto signature = signer.sign(image, sizeof(image));

    NimBLEService service;
    // Inject an early callback before the service is ready to send status.
    service.onControlAdded = [](NimBLECharacteristic &control) {
        NimBLEConnInfo early(1);
        const uint8_t invalid = 0xff;
        control.writeEvent(&invalid, 1, early);
        check(fake::notified.empty(), "no notifications during service registration");
    };
    for (auto *endpoint : firmwareUpdate::characteristics())
        service.addCharacteristic(endpoint);
    TransferTests tests{signer, image, signature, service.characteristics.at(0).get(), service.characteristics.at(1).get()};
    tests.phone.encrypted = false;
    tests.control->subscribe(tests.phone, 1);
    const uint8_t invalid = 0xff;
    fake::linkEncrypted = false;
    tests.control->writeEvent(&invalid, 1, tests.phone);
    check(fake::notified.empty(), "the early subscriber receives nothing before encryption");
    fake::linkEncrypted = true;
    tests.phone.encrypted = true;
    NimBLEConnInfo bystander(8);
    bystander.encrypted = false;
    tests.control->subscribe(bystander, 1);
    bystander.encrypted = true;
    tests.control->subscribe(bystander, 0);
    tests.control->writeEvent(&invalid, 1, tests.phone);
    check(fake::notified.size() == 1, "the early subscriber receives status after encryption");
    tests.control->subscribe(tests.phone, 0);
    bystander.encrypted = false;
    tests.control->subscribe(bystander, 1);
    tests.control->subscribe(tests.phone, 1);
    tests.control->writeEvent(&invalid, 1, tests.phone);
    check(fake::notified.size() == 2, "an encrypted client can take over from the early subscriber");
    if (boot == "download")
    {
        tests.checkDownloadAdmission();
        tests.checkDownloadHeaders();
        tests.checkDownloadTransfer();
        tests.checkStalledDownload();
        tests.checkDownloadDeadline();
        tests.checkLateDownload();
        tests.checkDownloadWriteFailures();
        tests.checkDownloadInstall();
    }
    else if (boot == "pending")
    {
        uint8_t rawSignature[64];
        std::memcpy(rawSignature, signature.data(), sizeof(rawSignature));
        checkVerifier(signer, image, rawSignature);
        tests.checkBleTransfer();
        tests.checkBleInstall();
    }
    else
        tests.checkBoot(boot);
}
