#pragma once
#include "remote_scales.h"
#include <NimBLEDevice.h>
#include <memory>

class BookooScales : public RemoteScales {

public:
  explicit BookooScales(const DiscoveredDevice& device);
  void update() override;
  bool connect() override;
  void disconnect() override;
  bool isConnected() override;
  bool tare() override;

private:
  NimBLERemoteService* service;
  NimBLERemoteCharacteristic* weightCharacteristic;
  NimBLERemoteCharacteristic* commandCharacteristic;

  bool performConnectionHandshake();
  bool subscribeToNotifications();

  bool sendMessage(const uint8_t* payload, size_t length, bool waitResponse = false);
  void notifyCallback(NimBLERemoteCharacteristic* pBLERemoteCharacteristic, uint8_t* pData, size_t length, bool isNotify);
};
