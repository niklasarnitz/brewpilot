#pragma once
#include "remote_scales.h"
#include <NimBLEDevice.h>
#include <vector>
#include <memory>

enum class AcaiaMessageType : uint8_t {
  SYSTEM = 0x00,
  TARE = 0x04,
  HANDSHAKE = 0x06,
  STATUS = 0x08,
  IDENTIFY = 0x0B,
  EVENT = 0x0C,
};

class AcaiaScales : public RemoteScales {

public:
  explicit AcaiaScales(const DiscoveredDevice& device);
  void update() override;
  bool connect() override;
  void disconnect() override;
  bool isConnected() override;
  bool tare() override;

private:
  bool gramsConfirmed = false;

  uint32_t lastHeartbeat = 0;

  NimBLERemoteService* service;
  NimBLERemoteCharacteristic* weightCharacteristic;
  NimBLERemoteCharacteristic* commandCharacteristic;

  std::vector<uint8_t> dataBuffer;
  std::atomic<uint32_t> tareGeneration{0};
  uint32_t frameGeneration = 0;

  bool performConnectionHandshake();
  bool subscribeToNotifications();

  bool sendMessage(AcaiaMessageType msgType, const uint8_t* payload, size_t length, bool waitResponse = false);
  void sendEvent(const uint8_t* payload, size_t length);
  void sendHeartbeat();
  void sendNotificationRequest();
  void sendId();
  void notifyCallback(NimBLERemoteCharacteristic* pBLERemoteCharacteristic, uint8_t* pData, size_t length, bool isNotify);
  bool decodeAndHandleNotification();
  void handleScaleEventPayload(const uint8_t* pData, size_t length);
  void handleScaleStatusPayload(const uint8_t* pData, size_t length);
  float decodeWeight(const uint8_t* weightPayload);
};
