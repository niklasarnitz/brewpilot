#include "felicitaScale.h"
#include <limits>

// Initialize UUID constants
const NimBLEUUID FelicitaScale::DATA_SERVICE_UUID("FFE0");
const NimBLEUUID FelicitaScale::DATA_CHARACTERISTIC_UUID("FFE1");

FelicitaScale::FelicitaScale(const DiscoveredDevice& device) : RemoteScales(device) {}

bool FelicitaScale::connect() {
    if (isConnected()) {
        return true;
    }

    if (!clientConnect()) {
        clientCleanup();
        return false;
    }

    if (!performConnectionHandshake()) {
        clientCleanup();
        return false;
    }
    return true;
}

void FelicitaScale::disconnect() {
    clientCleanup();
}

bool FelicitaScale::isConnected() {
    return clientIsConnected();
}

void FelicitaScale::update() {
    // FFE1 streams continuously. No commands are needed to keep it alive.
}

bool FelicitaScale::tare() {
    if (!isConnected()) return false;
    // A write with response can block the scale task for the GATT timeout.
    if (!dataCharacteristic->canWriteNoResponse()) return false;
    uint8_t tareCommand[] = {CMD_TARE};
    return dataCharacteristic->writeValue(tareCommand, sizeof(tareCommand), false);
}

bool FelicitaScale::performConnectionHandshake() {
    service = clientGetService(DATA_SERVICE_UUID);
    if (!service) {
        return false;
    }

    dataCharacteristic = service->getCharacteristic(DATA_CHARACTERISTIC_UUID);
    if (!dataCharacteristic) {
        return false;
    }

    if (!dataCharacteristic->canNotify()) {
        return false;
    }
    if (!dataCharacteristic->subscribe(true, [this](NimBLERemoteCharacteristic* characteristic, uint8_t* data, size_t length, bool isNotify) {
        notifyCallback(characteristic, data, length, isNotify);
    })) return false;
    // Only wake named scales. Other serial devices also advertise FFE0.
    // Without response only, like tare(): a write with response can block for the GATT timeout.
    if (!getDeviceName().empty() && dataCharacteristic->canWriteNoResponse()) {
        uint8_t mode[] = {'2'};
        dataCharacteristic->writeValue(mode, 1, false);
    }

    return true;
}

// 18 bytes: 01 02, sign, six ASCII digits (weight * 100), two ASCII unit
// characters (" g" or "oz"), status, battery at 15, CR LF.
// Header: de1app bluetooth.tcl felicita_parse_response. Unit: Beanconqueror
// felicitaScale.ts, pyfelicita Felicita.py and fako1024/btscale felicita.go.
void FelicitaScale::notifyCallback(NimBLERemoteCharacteristic*, uint8_t* data, size_t length, bool) {
    if (length != 18 || data[0] != 0x01 || data[1] != 0x02) {
        return;
    }
    for (size_t i = 3; i <= 8; ++i)
        if (data[i] < '0' || data[i] > '9') return;
    // The digits follow the display unit. Like btscale, accept "g" in either position.
    if (data[9] != 'g' && data[10] != 'g') {
        setWeight(std::numeric_limits<float>::quiet_NaN());
        return;
    }
    setWeight(static_cast<float>(parseWeight(data)) / 100.0f);
}

int32_t FelicitaScale::parseWeight(const uint8_t* data) {
    
    bool isNegative = (data[2] == 0x2D);
    
    // Direct digit expansion
    return (isNegative ? -1 : 1) * (
        (data[3] - '0') * 100000 +
        (data[4] - '0') * 10000 +
        (data[5] - '0') * 1000 +
        (data[6] - '0') * 100 +
        (data[7] - '0') * 10 +
        (data[8] - '0')
    );
}
