#pragma once

#include "Arduino.h"
#include <functional>
#include <string>
#include <utility>
#include <vector>

struct NimBLEAddress
{
    std::array<uint8_t, 6> bytes{};
    uint8_t type = 0;
    uint8_t getType() const { return type; }
    const uint8_t *getVal() const { return bytes.data(); }
    bool operator==(const NimBLEAddress &) const = default;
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
    bool connectable = true;
    NimBLEAddress address{};
    bool isConnectable() const { return connectable; }
    std::string getName() const { return name; }
    NimBLEAddress getAddress() const { return address; }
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
    bool failStart = false;
    void setScanCallbacks(NimBLEScanCallbacks *cb, bool = false) { callbacks = cb; }
    void setActiveScan(bool) {}
    void setMaxResults(int) {}
    bool start(int) { return scanning = !failStart; }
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
    bool notifiable = true, failSubscribe = false;
    bool noResponseOnly = false, responseOnly = false, stallWrite = false, failWrite = false;
    NimBLERemoteDescriptor *getDescriptor(NimBLEUUID) { return this; }
    bool canNotify() const { return notifiable; }
    bool canWrite() const { return !noResponseOnly; }
    bool canWriteNoResponse() const { return !responseOnly; }
    bool writeValue(const uint8_t *bytes, size_t length, bool response)
    {
        assert(!fake::worker.joinable() || std::this_thread::get_id() == fake::worker.get_id());
        lastWrite.assign(bytes, bytes + length);
        if (stallWrite)
            fake::block();
        return !failWrite && (response ? canWrite() : canWriteNoResponse());
    }
    bool subscribe(bool, decltype(notify) cb)
    {
        if (failSubscribe) return false;
        notify = std::move(cb);
        return true;
    }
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
    NimBLEAddress address;
    bool connecting = false, connected = false;
    bool failConnect = false;
    // The host may consider the link down before releasing its handle.
    bool retiring = false;
    bool exchangeMtu = true;
    bool stallDisconnect = false;
    void setConnectTimeout(int) {}
    void setClientCallbacks(NimBLEClientCallbacks *cb, bool = true) { callbacks = cb; }
    bool connect(bool = true, bool = false, bool exchange = true)
    {
        exchangeMtu = exchange;
        connecting = true;
        if (fake::worker.joinable()) fake::block();
        connecting = false;
        connected = !failConnect && !retiring;
        return !failConnect;
    }
    bool isConnected() const { return connected; }
    uint16_t getConnHandle() const { return connected || retiring ? 1 : BLE_HS_CONN_HANDLE_NONE; }
    NimBLERemoteService *getService(NimBLEUUID uuid) { return uuid.id == service.id ? &service : nullptr; }
    void disconnect()
    {
        if (stallDisconnect) return;
        if (callbacks)
            callbacks->onDisconnect(this, 0);
        connected = false;
        retiring = false;
    }
};

namespace NimBLEDevice
{
inline NimBLEScan scan;
inline NimBLEClient *client = nullptr;
inline NimBLEClient nextClient;
inline bool failCreateClient = false;
inline NimBLEScan *getScan() { return &scan; }
inline NimBLEClient *createClient(NimBLEAddress address)
{
    assert(!client);
    if (failCreateClient) return nullptr;
    client = new NimBLEClient(std::exchange(nextClient, {}));
    client->address = address;
    return client;
}
inline void deleteClient(NimBLEClient *p)
{
    delete p;
    client = nullptr;
}
} // namespace NimBLEDevice
