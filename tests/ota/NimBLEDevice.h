#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "Arduino.h"

namespace fake
{
inline bool bleHostBlocked = false; // notify() would wait for the NimBLE host lock.
inline std::vector<std::vector<uint8_t>> notified;
} // namespace fake

namespace NIMBLE_PROPERTY
{
constexpr uint32_t READ = 1, WRITE = 2, WRITE_NR = 4, NOTIFY = 8, WRITE_ENC = 16;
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
    virtual void writeEvent(const uint8_t *, uint16_t, NimBLEConnInfo &) {}

    void setValue(const uint8_t *data, size_t size) { value.assign(data, data + size); }
    void notify()
    {
        if (fake::bleHostBlocked)
            throw WouldBlock("notified while the NimBLE host was blocked");
        fake::notified.push_back(value);
    }

private:
    std::vector<uint8_t> value;
};

class NimBLEService
{
public:
    std::vector<NimBLECharacteristic *> characteristics;
    void addCharacteristic(NimBLECharacteristic *characteristic) { characteristics.push_back(characteristic); }
    // Like NimBLE, the service owns the characteristics added to it.
    ~NimBLEService()
    {
        for (auto *characteristic : characteristics)
            delete characteristic;
    }
};

struct NimBLEDevice
{
    static void setMTU(uint16_t) {}
};
