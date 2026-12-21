#pragma once

#include "Doses.h"
#include "Shots.h"
#include "FirmwareUpdate.h"
#include "ScaleClient.h"
#include "Telemetry.h"
#include "protocol/Machine.h"
#include "storage/DoseSettings.h"

void startBle();
// What the machine loop publishes for BLE and MQTT, replaced as a whole on every pass.
struct Published
{
    telemetry::Snapshot machine;
    scale::Status scale;
    doses::Status doses;
    DoseNames names{}; // For HA labels; legacy BLE packets keep their wire format.
    uint32_t doseRevision = 0;
    uint8_t cleaningCycles = 0; // Zero means settings are not reliable.
};
bool latestSnapshot(Published &published);
// The shot log, published at boot and after every new shot. Only the machine loop writes it; the BLE and
// network tasks each read their own copy.
void publishHistory(const shots::Log &log);
bool latestHistory(shots::Log &log);
bool takeScaleRequest(scale::Request &request);
bool takeDoseRequest(doses::Request &request);
uint32_t takeProtocolRequest(protocol::Request &request);
void publishProtocolReply(const protocol::Reply &reply);
void publishSnapshot(const Published &published);
