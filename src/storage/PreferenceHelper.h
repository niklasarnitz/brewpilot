#pragma once

#include <stdint.h>

#include <Preferences.h>
#include "ble/Scale.h"
#include "ble/Shots.h"
#include "network/Packet.h"
#include "storage/VolumetricSettings.h"

enum class PreferenceKey
{
    INVALID,
    TeaWaterMilliseconds,
    BackflushCycles,
    PulsesPerLitreGroupOne,
    PulsesPerLitreGroupTwo,
    BootCount,
};

class PreferenceHelper
{
public:
    enum class Read { Missing, Loaded, Unreadable };

private:
    struct CheckedPreferences : Preferences
    {
        Read readBytes(const char *key, void *bytes, size_t capacity, size_t *length = nullptr);
        Read readULong(const char *key, uint32_t &value);
        bool markDoses();
    } preferences;

    const char *toString(PreferenceKey key) const;

public:
    static network::Packet readNetwork();
    static bool writeNetwork(const network::Packet &packet);

    bool readDoses(DoseValues &values);
    bool writeDoses(const DoseValues &values);

    Read readScale(scale::Request &settings);
    bool writeScale(const scale::Request &settings);

    // Reads need an open handle; the write opens its own.
    Read readShot(unsigned slot, shots::Bytes &bytes);
    bool writeShot(unsigned slot, const shots::Bytes &bytes);

    bool setULong(PreferenceKey key, uint32_t value);

    Read readULong(PreferenceKey key, uint32_t &value);

    bool open();

    void close();
};
