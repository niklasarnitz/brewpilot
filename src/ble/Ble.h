#pragma once

#include "Backflush.h"
#include "Doses.h"
#include "Shots.h"
#include "FirmwareUpdate.h"
#include "ScaleClient.h"
#include "Telemetry.h"

extern backflush::Mailbox backflushMailbox;
void startBle();
// Everything the machine loop publishes for BLE and MQTT, replaced as a whole on every pass.
struct Published
{
    telemetry::Snapshot machine;
    scale::Status scale;
    doses::Status doses;
    shots::Log history;
};
bool latestSnapshot(Published &published);
bool takeScaleRequest(scale::Request &request);
bool takeDoseRequest(doses::Request &request);
void publishSnapshot(const Published &published);
