#include "remote_scales.h"
#include <mutex>

namespace {
// NimBLE-Arduino does not serialize writes to its client pointer table.
std::mutex clientsMutex;
}

// ---------------------------------------------------------------------------------------
// ------------------------   Common RemoteScales methods    ------------------------------
// ---------------------------------------------------------------------------------------

RemoteScales::RemoteScales(const DiscoveredDevice& discovered) : device(discovered) {}

void RemoteScales::setWeight(float newWeight) {
  float previousWeight = weight;
  weight = newWeight;

  if (closing || weightCallback == nullptr) {
    return;
  }
  if (weightCallbackOnlyChanges && previousWeight == newWeight) {
    return;
  }
  weightCallback(newWeight);
}

void RemoteScales::setWeightUpdatedCallback(std::function<void(float)> callback, bool onlyChanges) {
  weightCallbackOnlyChanges = onlyChanges;
  weightCallback = std::move(callback);
}

bool RemoteScales::clientConnect(bool exchangeMtu) {
  clientCleanup();
  if (cleanupPending()) return false;
  closing = false;
  {
    const std::lock_guard lock(clientsMutex);
    client = NimBLEDevice::createClient(device.getAddress());
  }
  if (!client) return false;
  client->setConnectTimeout(4000);
  client->setClientCallbacks(this, false);
  return client->connect(true, false, exchangeMtu);
}

void RemoteScales::clientCleanup() {
  if (client == nullptr) {
    return;
  }
  // The worker retains this driver until the host finishes disconnecting.
  closing = true;
  if (client->getConnHandle() != BLE_HS_CONN_HANDLE_NONE) {
    if (client->isConnected()) client->disconnect();
    return;
  }
  const std::lock_guard lock(clientsMutex);
  NimBLEDevice::deleteClient(client);
  client = nullptr;
}

NimBLERemoteService* RemoteScales::clientGetService(const NimBLEUUID uuid) {
  if (!clientIsConnected()) {
    return nullptr;
  }
  return client->getService(uuid);
}

bool RemoteScales::clientIsConnected() { return client != nullptr && client->isConnected(); };

uint32_t RemoteScales::millis() {
#ifdef ARDUINO
  return ::millis();
#elif defined(ESP_PLATFORM)
  return esp_timer_get_time() / 1000;
#else
  return 0;
#endif
}
