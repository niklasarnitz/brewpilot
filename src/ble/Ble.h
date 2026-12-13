#pragma once

#include "Backflush.h"
#include "FirmwareUpdate.h"
#include "ScaleClient.h"
#include "Telemetry.h"

extern backflush::Mailbox backflushMailbox;
void startBle();
bool latestSnapshot(telemetry::Snapshot &machine, scale::Status &scaleStatus);
bool takeScaleRequest(scale::Request &request);
void publishSnapshot(const telemetry::Snapshot &snapshot, const scale::Status &scaleStatus);
