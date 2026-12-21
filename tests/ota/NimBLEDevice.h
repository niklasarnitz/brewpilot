#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "Arduino.h"

namespace fake
{
inline bool bleHostBlocked = false; // notify() would wait for the NimBLE host lock.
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

private:
    uint16_t handle;
};

class NimBLECharacteristic
{
public:
    NimBLECharacteristic(const char *, uint32_t) {}
    virtual ~NimBLECharacteristic() = default;
    virtual void readEvent(NimBLEConnInfo &) {}
    virtual void writeEvent(const uint8_t *, uint16_t, NimBLEConnInfo &) {}

    const std::vector<uint8_t> &getValue() const { return value; }
    void setValue(const uint8_t *data, size_t size) { value.assign(data, data + size); }
    void notify(const uint8_t *data, size_t size) const
    {
        if (fake::bleHostBlocked)
            throw WouldBlock("notified while the NimBLE host was blocked");
        fake::notified.emplace_back(data, data + size);
    }

private:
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
    static void setMTU(uint16_t) {}
};
