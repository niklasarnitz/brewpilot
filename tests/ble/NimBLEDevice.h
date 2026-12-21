#pragma once

#include "Arduino.h"
#include <string>
#include <string_view>

namespace NIMBLE_PROPERTY
{
constexpr uint32_t READ = 1;
constexpr uint32_t WRITE = 2;
constexpr uint32_t NOTIFY = 4;
constexpr uint32_t WRITE_ENC = 8;
constexpr uint32_t READ_ENC = 16;
}

using Bytes = std::vector<uint8_t>;
struct NimBLEConnInfo
{
    uint16_t handle = 0x234;
    bool encrypted = true;
    uint16_t getConnHandle() const { return handle; }
    bool isEncrypted() const { return encrypted; }
};

class NimBLECharacteristic;
class NimBLEServer;
struct NimBLECharacteristicCallbacks
{
    virtual ~NimBLECharacteristicCallbacks() = default;
    virtual void onRead(NimBLECharacteristic *, NimBLEConnInfo &) {}
    virtual void onSubscribe(NimBLECharacteristic *, NimBLEConnInfo &, uint16_t) {}
};
struct NimBLEServerCallbacks
{
    virtual ~NimBLEServerCallbacks() = default;
    virtual void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int) {}
};

class NimBLECharacteristic
{
    NimBLECharacteristicCallbacks *callbacks = nullptr;

public:
    const std::string uuid;
    const uint32_t properties;
    Bytes value;
    struct Notification { uint64_t at; Bytes bytes; uint16_t peer; };
    std::vector<Notification> notifications;

    NimBLECharacteristic(const char *uuid, uint32_t properties) : uuid(uuid), properties(properties) {}
    virtual ~NimBLECharacteristic() = default;
    virtual void readEvent(NimBLEConnInfo &info) { if (callbacks) callbacks->onRead(this, info); }
    virtual void writeEvent(const uint8_t *data, uint16_t size, NimBLEConnInfo &) { setValue(data, size); }

    void setCallbacks(NimBLECharacteristicCallbacks *cb) { callbacks = cb; }
    void setValue(const uint8_t *data, size_t size) { value.assign(data, data + size); }
    void setValue(std::string_view text) { value.assign(text.begin(), text.end()); }
    bool notify(const uint8_t *data, size_t size, uint16_t peer)
    {
        notifications.push_back({fake::now, Bytes(data, data + size), peer});
        return true;
    }

    Bytes read(NimBLEConnInfo &info)
    {
        assert(properties & NIMBLE_PROPERTY::READ);
        if ((properties & NIMBLE_PROPERTY::READ_ENC) && !info.isEncrypted()) return {};
        readEvent(info);
        return value;
    }
    void write(NimBLEConnInfo &info, const Bytes &data)
    {
        assert(properties & NIMBLE_PROPERTY::WRITE);
        if ((properties & NIMBLE_PROPERTY::WRITE_ENC) && !info.isEncrypted()) return;
        writeEvent(data.data(), uint16_t(data.size()), info);
    }
    void subscribe(NimBLEConnInfo &info, uint16_t flags)
    {
        assert(properties & NIMBLE_PROPERTY::NOTIFY);
        assert(callbacks);
        callbacks->onSubscribe(this, info, flags);
    }
};

class NimBLEService
{
public:
    std::string uuid;
    std::vector<std::unique_ptr<NimBLECharacteristic>> characteristics;
    void addCharacteristic(NimBLECharacteristic *characteristic) { characteristics.emplace_back(characteristic); }
    NimBLECharacteristic *createCharacteristic(const char *id, uint32_t properties)
    {
        return characteristics.emplace_back(std::make_unique<NimBLECharacteristic>(id, properties)).get();
    }
};

class NimBLEServer
{
public:
    NimBLEService service;
    NimBLEServerCallbacks *callbacks = nullptr;
    bool readvertise = false;
    bool firstPeerEncrypted = true;
    bool failStart = false;
    bool gattStarted = false;
    size_t serviceChangedSize = 0;

    void setCallbacks(NimBLEServerCallbacks *cb) { callbacks = cb; }
    void advertiseOnDisconnect(bool enabled) { readvertise = enabled; }
    NimBLEService *createService(const char *uuid) { service.uuid = uuid; return &service; }
    bool start() { return gattStarted = !failStart; }
    void sendServiceChangedIndication()
    {
        assert(gattStarted);
        serviceChangedSize = service.characteristics.size();
    }
    NimBLEConnInfo getPeerInfoByHandle(uint16_t peer) const { return {peer, peer == 0x234 && firstPeerEncrypted}; }
    void disconnect(NimBLEConnInfo &info) { callbacks->onDisconnect(this, info, 0); }
};

struct NimBLEAdvertisementData
{
    std::string name;
    void setName(const char *value) { name = value; }
};

struct NimBLEAdvertising
{
    std::string uuid;
    std::string name;
    bool scanResponse = false;
    bool fail = false;
    bool started = false;

    void addServiceUUID(const char *value) { uuid = value; }
    void enableScanResponse(bool enabled) { scanResponse = enabled; }
    void setScanResponseData(const NimBLEAdvertisementData &data) { name = data.name; }
    bool start();
};

struct NimBLEDevice
{
    inline static std::string name;
    inline static bool failInit = false;
    inline static bool bonding = false;
    inline static bool mitm = false;
    inline static bool secureConnections = false;
    inline static NimBLEServer server;
    inline static NimBLEAdvertising advertising;

    static bool init(const char *value)
    {
        if (failInit) return false;
        name = value;
        return true;
    }
    static void setMTU(unsigned value) { assert(value == 517); }
    static void setSecurityAuth(bool bond, bool authenticate, bool secure)
    {
        bonding = bond;
        mitm = authenticate;
        secureConnections = secure;
    }
    static NimBLEServer *createServer() { return &server; }
    static NimBLEAdvertising *getAdvertising() { return &advertising; }
};

inline bool NimBLEAdvertising::start()
{
    const auto &server = NimBLEDevice::server;
    assert(server.gattStarted && server.serviceChangedSize == server.service.characteristics.size());
    return started = !fail;
}
