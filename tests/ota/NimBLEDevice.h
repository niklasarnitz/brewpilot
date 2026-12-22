#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Arduino.h"

namespace fake
{
inline bool bleHostBlocked = false; // notify() would wait for the NimBLE host lock.
inline bool linkEncrypted = true;
inline std::vector<std::vector<uint8_t>> notified;
} // namespace fake

namespace NIMBLE_PROPERTY
{
constexpr uint32_t READ = 1, WRITE = 2, WRITE_NR = 4, NOTIFY = 8, WRITE_ENC = 16, READ_ENC = 32;
}

class NimBLEConnInfo
{
public:
    explicit NimBLEConnInfo(uint16_t handle) : handle(handle) {}
    uint16_t getConnHandle() const { return handle; }
    bool encrypted = true;
    bool isEncrypted() const { return encrypted; }

private:
    uint16_t handle;
};

class NimBLECharacteristic;
struct NimBLECharacteristicCallbacks
{
    virtual ~NimBLECharacteristicCallbacks() = default;
    virtual void onSubscribe(NimBLECharacteristic *, NimBLEConnInfo &, uint16_t) {}
};

class NimBLECharacteristic
{
public:
    const std::string uuid;
    const uint32_t properties;
    NimBLECharacteristic(const char *id, uint32_t flags) : uuid(id), properties(flags) {}
    virtual ~NimBLECharacteristic() = default;
    virtual void readEvent(NimBLEConnInfo &) {}
    virtual void writeEvent(const uint8_t *, uint16_t, NimBLEConnInfo &) {}

    std::vector<uint8_t> read(NimBLEConnInfo &peer)
    {
        assert(properties & NIMBLE_PROPERTY::READ);
        if ((properties & NIMBLE_PROPERTY::READ_ENC) && !peer.isEncrypted())
            return {};
        readEvent(peer);
        return value;
    }

    void write(NimBLEConnInfo &peer, const uint8_t *data, uint16_t size)
    {
        assert(properties & (NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR));
        if (!(properties & NIMBLE_PROPERTY::WRITE_ENC) || peer.isEncrypted())
            writeEvent(data, size, peer);
    }

    const std::vector<uint8_t> &getValue() const { return value; }
    void setValue(const uint8_t *data, size_t size) { value.assign(data, data + size); }
    void setCallbacks(NimBLECharacteristicCallbacks *next) { callbacks = next; }
    void subscribe(NimBLEConnInfo &peer, uint16_t flags) { callbacks->onSubscribe(this, peer, flags); }
    void notify(const uint8_t *data, size_t size, uint16_t peer) const
    {
        assert(peer == 7);
        if (fake::bleHostBlocked)
            throw WouldBlock("notified while the NimBLE host was blocked");
        fake::notified.emplace_back(data, data + size);
    }

private:
    NimBLECharacteristicCallbacks *callbacks = nullptr;
    std::vector<uint8_t> value;
};

class NimBLEService
{
public:
    std::vector<std::unique_ptr<NimBLECharacteristic>> characteristics;
    void (*onControlAdded)(NimBLECharacteristic &) = nullptr;
    void addCharacteristic(NimBLECharacteristic *characteristic)
    {
        characteristics.emplace_back(characteristic);
        if (characteristics.size() == 1 && onControlAdded)
            onControlAdded(*characteristic);
    }
};

struct NimBLEDevice
{
    struct Server
    {
        NimBLEConnInfo getPeerInfoByHandle(uint16_t peer)
        {
            NimBLEConnInfo info(peer);
            info.encrypted = fake::linkEncrypted;
            return info;
        }
    };
    static Server *getServer() { static Server server; return &server; }
    static void setMTU(uint16_t) {}
};
