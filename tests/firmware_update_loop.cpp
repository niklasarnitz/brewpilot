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
constexpr uint8_t busy = 1, timeout = 4, installed = 10, badSignature = 11;
constexpr uint8_t tooLarge = 3;
constexpr uint8_t disconnected = 5;
constexpr uint8_t flashError = 7;
constexpr uint8_t wrongImage = 8;
constexpr uint32_t imageSize = 0x200;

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
} // namespace

int main(int argc, char **argv)
{
    // Probation and update-slot capacity are initialized once per boot. Each mode runs in a fresh process.
    check(argc <= 2, "pass at most one boot scenario");
    const std::string_view boot = argc == 2 ? argv[1] : "pending";
    check(boot == "pending" || boot == "usb" || boot == "factory" || boot == "valid" || boot == "read-error" ||
              boot == "mark-error" || boot == "no-slot", "unknown boot scenario");
    fake::haveUpdateSlot = boot != "no-slot";
    check(verifyRollbackLater(), "Arduino must leave rollback confirmation to the loop");

    // The real mbedTLS verifier checks signatures from a key pair made here; the firmware's own key is not needed.
    TestSigner signer;
    std::memcpy(ota::signingKey, signer.publicKey, sizeof(ota::signingKey));
    uint8_t image[imageSize]{};
    std::memcpy(image + ota::targetOffset, brewpilotImageTarget, ota::targetSize);
    const auto signature = signer.sign(image, sizeof(image));
    if (boot == "pending")
    {
        uint8_t rawSignature[64];
        std::memcpy(rawSignature, signature.data(), sizeof(rawSignature));
        checkVerifier(signer, image, rawSignature);
    }

    NimBLEService service;
    // Inject an early callback before the service is ready to send status.
    service.onControlAdded = [](NimBLECharacteristic &control) {
        NimBLEConnInfo early(1);
        const uint8_t invalid = 0xff;
        control.writeEvent(&invalid, 1, early);
        check(fake::notified.empty(), "no notifications during service registration");
    };
    firmwareUpdate::start(&service);
    auto *control = service.characteristics.at(0).get();
    auto *data = service.characteristics.at(1).get();
    NimBLEConnInfo phone(7);
    phone.encrypted = false;
    control->subscribe(phone, 1);
    const uint8_t invalid = 0xff;
    fake::linkEncrypted = false;
    const uint8_t oversizedEnter[ota::enterSize]{ota::enterCommand, 0xff, 0xff, 0xff, 0xff};
    control->writeEvent(oversizedEnter, sizeof(oversizedEnter), phone);
    check(fake::notified.empty(), "an early subscriber receives nothing before encryption");
    fake::linkEncrypted = true;
    phone.encrypted = true;
    NimBLEConnInfo bystander(8);
    bystander.encrypted = false;
    control->subscribe(bystander, 1);
    bystander.encrypted = true;
    control->subscribe(bystander, 0);
    control->writeEvent(&invalid, 1, phone);
    check(fake::notified.size() == 1, "the early subscription works once encrypted and another peer cannot steal it unencrypted");
    control->subscribe(phone, 0);
    bystander.encrypted = false;
    control->subscribe(bystander, 1);
    control->subscribe(phone, 1);
    control->writeEvent(&invalid, 1, phone);
    check(fake::notified.size() == 2, "an encrypted peer can take the stream from an early subscriber");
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

    if (boot != "pending")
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
        fake::now = 29999;
        check(!firmwareUpdate::loop(true, false) && fake::stateReads == 1 && fake::confirmations == 0,
              "read state before the first history write without short-circuiting admission probation");
        check(firmwareUpdate::canWriteNewShotSlots() == !failedProbation,
              "USB, factory and confirmed boots need not defer shot writes");
        ++fake::now;
        check(!firmwareUpdate::loop(true, true) && fake::confirmations == 0, "probation waits for safety fill");
        check(!firmwareUpdate::loop(true, false), "confirmation alone does not start a transfer");
        check(firmwareUpdate::canWriteNewShotSlots() == !failedProbation, "unknown or failed confirmation keeps the write fence");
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
        }
        else
            check(firmwareUpdate::loop(true, false) && fake::updateBegun == 1,
                  "USB-flashed and already valid images permit updates without rewriting metadata");
        firmwareUpdate::loop(true, false);
        check(fake::stateReads == (boot == "read-error" ? 2 : 1) && fake::confirmations == (boot == "mark-error" ? 1 : 0),
              "probation only retries unreadable state and only marks a pending image");
        return 0;
    }

    // A freshly installed image is on probation for 30 s and refuses the next update.
    fake::imageState = ESP_OTA_IMG_PENDING_VERIFY;
    request();
    check(!firmwareUpdate::loop(true, false) && lastResult() != busy,
          "the busy status waits for the BLE task");
    check(!firmwareUpdate::canWriteNewShotSlots(), "a pending image cannot write incompatible slots");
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
    check(firmwareUpdate::canWriteNewShotSlots(), "successful confirmation releases the shot write fence");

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

    fake::linkEncrypted = false;
    request();
    check(fake::notified.size() == 1, "a remembered subscriber receives nothing after losing encryption");
    fake::linkEncrypted = true;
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

    uint8_t first[ota::offsetSize + 128]{};
    std::memcpy(first + ota::offsetSize, image, 128);
    notifications = fake::notified.size();
    data->writeEvent(first, sizeof(first), phone);
    check(fake::notified.size() == notifications, "a late packet after timeout has no effect");

    int aborts = fake::updateAborted;
    request();
    check(firmwareUpdate::loop(true, false), "a transfer starts before testing disconnects");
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
