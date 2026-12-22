#pragma once

#include "ota/FirmwareUpdate.h"
#include "ScaleClient.h"
#include "protocol/Machine.h"

// Call after network::start(): the BLE service includes its characteristics.
void startBle(const uint8_t factoryMac[6]);
uint32_t takeProtocolRequest(protocol::Request &request);
void publishProtocolReply(const protocol::Reply &reply);
