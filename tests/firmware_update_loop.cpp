// The Arduino loop must never wait on BLE: notify() waits for the NimBLE host lock, and the
// update lock is held while flash erases. The stubs throw WouldBlock where real code would wait.
#include "ble/FirmwareUpdate.h"
#include "Log.h"
#include "TestSigner.h"
#include "ble/FirmwareUpdateSession.h"
#include <NimBLEDevice.h>
#include <Update.h>
#include <ble/FirmwareSigningKey.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_ota_ops.h>

extern "C" const char brewpilotImageTarget[ota::targetSize];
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

constexpr uint8_t idle = 0, restarting = 3;
constexpr uint8_t busy = 1, timeout = 4, installed = 10, badSignature = 11;
constexpr uint32_t imageSize = 0x200;
} // namespace

int main()
{
    // The real mbedTLS verifier checks signatures from a key pair made here; the firmware's own key is not needed.
    TestSigner signer;
    std::memcpy(ota::signingKey, signer.publicKey, sizeof(ota::signingKey));
    uint8_t image[imageSize]{};
    std::memcpy(image + ota::targetOffset, brewpilotImageTarget, ota::targetSize);
    const auto signature = signer.sign(image, sizeof(image));

    NimBLEService service;
    firmwareUpdate::start(&service);
    auto *control = service.characteristics.at(0).get();
    auto *data = service.characteristics.at(1).get();
    NimBLEConnInfo phone(7);
    auto request = [&](std::array<uint8_t, 64> sent = {}) {
        uint8_t enter[ota::enterSize]{ota::enterCommand, uint8_t(imageSize), uint8_t(imageSize >> 8)};
        std::memcpy(enter + 5, sent.data(), sent.size());
        control->writeEvent(enter, sizeof(enter), phone);
    };
    auto sendImage = [&] {
        for (uint32_t offset = 0; offset < imageSize; offset += 128)
        {
            uint8_t packet[4 + 128]{uint8_t(offset), uint8_t(offset >> 8)};
            std::memcpy(packet + 4, image + offset, 128);
            data->writeEvent(packet, sizeof(packet), phone);
        }
    };
    auto lastResult = [] { return fake::notified.back()[2]; };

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
    check(!firmwareUpdate::loop(true, false) && fake::confirmations == 1,
          "the loop confirms the image after 30 s once it advertises");

    request();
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

    request();
    fake::bleHostBlocked = true;
    check(firmwareUpdate::loop(true, false), "a settled machine enters update mode while the BLE host is blocked");
    fake::lockHeldByBle = true;
    check(firmwareUpdate::loop(true, false), "while BLE holds the update lock the loop keeps update mode without waiting");
    fake::lockHeldByBle = false;
    fake::now += 30001;
    check(!firmwareUpdate::loop(true, false), "a stalled update ends update mode while the BLE host is blocked");
    fake::bleHostBlocked = false;
    firmwareUpdate::publishPending();
    check(lastResult() == timeout, "the BLE task sends the timeout");

    // The right image with a signature that is wrong never reaches the restart and is never selected for boot.
    auto wrong = signature;
    wrong[10] ^= 1;
    request(wrong);
    check(firmwareUpdate::loop(true, false), "an update with a wrong signature starts");
    sendImage();
    check(fake::notified.back()[1] == idle && lastResult() == badSignature && fake::updateEnded == 0,
          "a wrong signature ends the update with result 11 and selects nothing");
    fake::now += 1000;
    check(!firmwareUpdate::loop(true, false) && !fake::restarted, "the machine does not restart");
    request(signer.sign(reinterpret_cast<const uint8_t *>("another image"), 13));
    check(firmwareUpdate::loop(true, false), "an update signed for another image starts");
    sendImage();
    check(lastResult() == badSignature && fake::updateEnded == 0, "a signature for another image is refused");

    // A complete, matching, signed image restarts the board, but never in the middle of a safety fill.
    request(signature);
    check(firmwareUpdate::loop(true, false), "the next update starts");
    sendImage();
    check(fake::notified.back()[1] == restarting && lastResult() == installed && fake::updateEnded == 1,
          "the signed image is installed");
    fake::now += 1000;
    check(firmwareUpdate::loop(true, true) && !fake::restarted, "a running safety fill delays the restart");
    check(firmwareUpdate::loop(false, false) && !fake::restarted, "an inactive valve is not proof of a full boiler");
    check(firmwareUpdate::loop(true, false) && fake::restarted, "the board restarts once the fill has finished");

    std::puts("PASS: firmware update loop never waits on BLE, honours probation, verifies signatures and restarts after a fill");
}
