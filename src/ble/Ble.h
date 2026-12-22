#pragma once

#include "domain/Doses.h"
#include "domain/Shots.h"
#include "ota/FirmwareUpdate.h"
#include "ScaleClient.h"
#include "protocol/Telemetry.h"
#include "protocol/Machine.h"
#include "storage/DoseSettings.h"

void startBle();
// What the machine loop publishes for BLE and MQTT, replaced as a whole on every pass.
struct Published
{
    telemetry::Snapshot machine;
    DoseNames names{};
    uint32_t doseFreshness = 0; // MQTT combines this with its action ticket; app edits use a session revision.
    uint8_t cleaningCycles = 0; // Zero means settings are not reliable.
    scale::Activity activity{};
    DoseMode mode = DoseMode::Volumetric;
    DoseValues targets{};
};
bool latestSnapshot(Published &published);
// Publish only the newest shot for MQTT at boot and after the log changes.
void publishHistory(const shots::Log &log);
bool latestShot(shots::Record &shot);
uint32_t takeProtocolRequest(protocol::Request &request);
void publishProtocolReply(const protocol::Reply &reply);
void publishSnapshot(const Published &published);
