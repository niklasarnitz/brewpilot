#pragma once
#ifdef ARDUINO
  #include <Arduino.h>
#endif
#include "../NimBLE.h"
#include <atomic>
#include <vector>
#include <memory>
#include <string>


class DiscoveredDevice {
public:
  explicit DiscoveredDevice(const NimBLEAdvertisedDevice* device) :
  name(device->getName()), address(device->getAddress()) {}
  const std::string& getName() const { return name; }
  const NimBLEAddress& getAddress() const { return address; }
private:
  std::string name;
  NimBLEAddress address;
};

class RemoteScales : private NimBLEClientCallbacks {

public:
  void setWeightUpdatedCallback(void (*callback)(float), bool onlyChanges = false);
  void setDisconnectCallback(void (*callback)()) { disconnected = callback; }
  bool cleanupPending() const { return client != nullptr; }

  const std::string& getDeviceName() const { return device.getName(); }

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
  using WeightCallback = void (*)(float);

  float weight = 0.f;

  NimBLEClient* client = nullptr;
  std::atomic<bool> closing{false};
  void (*disconnected)() = nullptr;
  void onDisconnect(NimBLEClient*, int) override {
    if (!closing.exchange(true) && disconnected) disconnected();
  }
  DiscoveredDevice device;
  WeightCallback weightCallback = nullptr;
  bool weightCallbackOnlyChanges = false;
};
