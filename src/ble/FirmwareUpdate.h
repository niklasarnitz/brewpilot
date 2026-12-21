#pragma once

#include <stdint.h>

class NimBLEService;

namespace firmwareUpdate
{
// Adds the update characteristics to the BrewPilot service. Call from the BLE task before advertising.
void start(NimBLEService *service);

// Ends an update owned by this connection.
void disconnected(uint16_t connection);

// Tells the loop that the machine advertises, so the next update can reach it. Call from the BLE task.
void advertising();

// Sends a status change made by loop(). Call regularly from the BLE task, never from the loop.
void publishPending();

// Call from every loop() before the state handlers. settled: nothing runs and the boiler is confirmed full.
// boilerFilling delays the restart after an installed update until a safety fill has finished.
// Returns true while the machine is in firmware update mode. Also confirms a newly installed image
// once settled, advertising() was called and uptime reached 30 s; until then any reset, including
// switching the machine off, rolls back to the previous one.
bool loop(bool settled, bool boilerFilling);

// Machine task, after loop(). False while boot state is unknown or automatic rollback is armed.
bool canWriteNewShotSlots();
} // namespace firmwareUpdate
