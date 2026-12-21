#pragma once
#ifdef ARDUINO
  #include <Arduino.h>
#endif
#include "../NimBLE.h"
#include <atomic>
#include <functional>
#include <vector>
#include <memory>
#include <string>


class DiscoveredDevice {
public:
  explicit DiscoveredDevice(const NimBLEAdvertisedDevice* device) :
  address(device->getAddress()) {}
  const NimBLEAddress& getAddress() const { return address; }
private:
  NimBLEAddress address;
};

class RemoteScales : private NimBLEClientCallbacks {

public:
  void setWeightUpdatedCallback(std::function<void(float)> callback, bool onlyChanges = false);
  void setDisconnectCallback(std::function<void()> callback) { disconnected = std::move(callback); }
  bool cleanupPending() const { return client != nullptr; }

  virtual bool tare() = 0;
  virtual bool isConnected() = 0;
  virtual bool connect() = 0;
  virtual void disconnect() = 0;
  virtual void update() = 0;

  virtual ~RemoteScales() { clientCleanup(); }
protected:
  explicit RemoteScales(const DiscoveredDevice& discovered);

  bool clientConnect(bool exchangeMtu = true);
  void clientCleanup();
  bool clientIsConnected();
  NimBLERemoteService* clientGetService(const NimBLEUUID uuid);
  
  void setWeight(float newWeight);

  uint32_t millis();
private:
  float weight = 0.f;

  NimBLEClient* client = nullptr;
  std::atomic<bool> closing{false};
  std::function<void()> disconnected;
  void onDisconnect(NimBLEClient*, int) override {
    if (!closing.exchange(true) && disconnected) disconnected();
  }
  DiscoveredDevice device;
  std::function<void(float)> weightCallback;
  bool weightCallbackOnlyChanges = false;
};
