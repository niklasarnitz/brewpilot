#pragma once

#include "Arduino.h"
#include <functional>
#include <string>
#include <vector>

struct NimBLEAddress
{
};

struct NimBLEUUID
{
    std::string id;
    NimBLEUUID(const char *uuid) : id(uuid) {}
    explicit NimBLEUUID(uint16_t) : id("2902") {}
};

struct NimBLEAdvertisedDevice
{
    std::string name;
    bool isConnectable() const { return true; }
    std::string getName() const { return name; }
    NimBLEAddress getAddress() const { return {}; }
    bool isAdvertisingService(NimBLEUUID uuid) const { return uuid.id == "ffe0" && name.empty(); }
};

struct NimBLEScanCallbacks
{
    virtual void onResult(const NimBLEAdvertisedDevice *) = 0;
};

struct NimBLEScan
{
    NimBLEScanCallbacks *callbacks = nullptr;
    bool scanning = false;
    void setScanCallbacks(NimBLEScanCallbacks *cb, bool = false) { callbacks = cb; }
    void setActiveScan(bool) {}
    void setMaxResults(int) {}
    bool start(int) { scanning = true; return true; }
    bool isScanning() const { return scanning; }
    void stop() { scanning = false; }
};

struct NimBLERemoteDescriptor
{
    bool writeValue(const uint8_t *, size_t, bool) { return true; }
};

struct NimBLERemoteCharacteristic : NimBLERemoteDescriptor
{
    std::function<void(NimBLERemoteCharacteristic *, uint8_t *, size_t, bool)> notify;
    std::vector<uint8_t> lastWrite;
    bool noResponseOnly = false, responseOnly = false, stallWrite = false, failWrite = false;
    NimBLERemoteDescriptor *getDescriptor(NimBLEUUID) { return this; }
    bool canNotify() const { return true; }
    bool canWrite() const { return !noResponseOnly; }
    bool canWriteNoResponse() const { return !responseOnly; }
    bool writeValue(const uint8_t *bytes, size_t length, bool response)
    {
        assert(std::this_thread::get_id() == fake::worker.get_id());
        lastWrite.assign(bytes, bytes + length);
        if (stallWrite)
            fake::block();
        return !failWrite && (response ? canWrite() : canWriteNoResponse());
    }
    bool subscribe(bool, decltype(notify) cb) { notify = cb; return true; }
};

struct NimBLERemoteService
{
    std::string id, weightId, commandId;
    NimBLERemoteCharacteristic weight, command;
    NimBLERemoteCharacteristic *getCharacteristic(NimBLEUUID uuid)
    {
        if (uuid.id == weightId)
            return &weight;
        return uuid.id == commandId ? &command : nullptr;
    }
};

struct NimBLEClient;
struct NimBLEClientCallbacks
{
    virtual void onDisconnect(NimBLEClient *, int) = 0;
};

constexpr uint16_t BLE_HS_CONN_HANDLE_NONE = 0xffff;
struct NimBLEClient
{
    NimBLEClientCallbacks *callbacks = nullptr;
    NimBLERemoteService service;
    bool connecting = false, connected = false;
    bool stallDisconnect = false;
    void setConnectTimeout(int) {}
    void setClientCallbacks(NimBLEClientCallbacks *cb, bool = true) { callbacks = cb; }
    bool connect(bool = true, bool = false, bool = true)
    {
        connecting = true;
        fake::block();
        connecting = false;
        connected = true;
        return true;
    }
    bool isConnected() const { return connected; }
    uint16_t getConnHandle() const { return connected ? 1 : BLE_HS_CONN_HANDLE_NONE; }
    NimBLERemoteService *getService(NimBLEUUID uuid) { return uuid.id == service.id ? &service : nullptr; }
    void disconnect()
    {
        if (stallDisconnect) return;
        if (callbacks)
            callbacks->onDisconnect(this, 0);
        connected = false;
    }
};

namespace NimBLEDevice
{
inline NimBLEScan scan;
inline NimBLEClient *client = nullptr;
inline NimBLEScan *getScan() { return &scan; }
inline NimBLEClient *createClient(NimBLEAddress)
{
    client = new NimBLEClient;
    return client;
}
inline void deleteClient(NimBLEClient *p)
{
    delete p;
    client = nullptr;
}
} // namespace NimBLEDevice
