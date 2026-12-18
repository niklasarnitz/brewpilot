#pragma once
#include "remote_scales.h"
#include <NimBLEDevice.h>

class FelicitaScale : public RemoteScales {
public:
    explicit FelicitaScale(const DiscoveredDevice& device);

    bool tare() override;
    bool isConnected() override;
    bool connect() override;
    void disconnect() override;
    void update() override;

private:
    NimBLERemoteService* service = nullptr;
    NimBLERemoteCharacteristic* dataCharacteristic = nullptr;

    void notifyCallback(NimBLERemoteCharacteristic* characteristic, uint8_t* data, size_t length, bool isNotify);
    bool performConnectionHandshake();
    int32_t parseWeight(const uint8_t* data);

    // Constants specific to Felicita Scales
    static const NimBLEUUID DATA_SERVICE_UUID;
    static const NimBLEUUID DATA_CHARACTERISTIC_UUID;
    static constexpr uint8_t CMD_TARE = 0x54;
};
