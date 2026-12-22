#pragma once

#include "FirmwareUpdateSession.h"

class NimBLECharacteristic;

namespace firmwareUpdate
{
// Call from the BLE task before advertising.
std::array<NimBLECharacteristic *, 2> characteristics();

// Ends an update owned by this connection.
void disconnected(uint16_t connection);

// Tells the loop that the machine advertises, so the next update can reach it. Call from the BLE task.
void advertising();

// Sends pending status changes. Call regularly from the BLE task, never from the loop.
void publishPending();

// One explicit HTTPS GET, with a known image size and detached signature. No redirects or retries.
// The caller authorizes the install and selects the release before passing a NUL-terminated final URL
// (DNS name or IPv4 address, optional port, at most 4096 bytes).
// Call from a dedicated OTA worker, never the machine loop, BLE host, HTTPS listener or MQTT task.
// On the supported ESP32 boards, pin the worker to core 0 (loopTask runs on core 1), use priority 1
// and at least 12 KiB of stack. Confirm headroom on both boards under concurrent TLS and BLE traffic.
ota::Result download(const char *url, uint32_t size,
                     const std::array<uint8_t, ota::Verifier::signatureSize> &signature);

// Sample the shared session without waiting for flash. The direct worker's return value is the
// authoritative result for its request; a later session may replace this snapshot.
bool tryProgress(ota::Progress &snapshot);

// Call from every loop() before the state handlers. settled: nothing runs and the boiler is confirmed full.
// boilerFilling delays the restart after an installed update until a safety fill has finished.
// probeSettling is a routine sample on an otherwise ready machine, so it excludes boilerFilling.
// Returns true while the machine is in firmware update mode. Also confirms a newly installed image
// once settled, advertising() was called and uptime reached 30 s; until then any reset, including
// switching the machine off, rolls back to the previous one.
// A request may wait for a routine probe sample, but cannot flash before the result.
// A direct download cannot restart until the release service finishes its record.
bool loop(bool settled, bool boilerFilling, bool probeSettling = false, bool directRestartAllowed = true);
// Machine loop only, after loop(). Admission and status share the same probation result.
bool bootConfirmed();
// The size of the next OTA slot, or zero when none is available.
uint32_t slotCapacity();

// Machine task, after loop(). False while boot state is unknown or automatic rollback is armed.
bool canWriteNewShotSlots();

// Machine loop only, after loop(). Direct downloads need Wi-Fi and can leave MQTT running.
bool needsBleRadio();
} // namespace firmwareUpdate
