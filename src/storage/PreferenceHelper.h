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
private:
    // Preferences getters collapse read errors and missing keys into the same fallback.
    struct CheckedPreferences : Preferences
    {
        using Preferences::_handle;
    } preferences;

    const char *toString(PreferenceKey key) const;

public:
    static network::Packet readNetwork();
    static bool writeNetwork(const network::Packet &packet);

    bool readDoses(DoseValues &values);
    bool writeDoses(const DoseValues &values);

    bool scaleMissing() const;
    bool readScale(scale::Request &settings);
    bool writeScale(const scale::Request &settings);

    // Reads need an open handle; the write opens its own.
    bool readShot(unsigned slot, shots::Bytes &bytes);
    bool writeShot(unsigned slot, const shots::Bytes &bytes);

    bool setULong(PreferenceKey key, uint32_t value);

    uint32_t getULong(PreferenceKey key, uint32_t defaultValue = 0);

    bool open();

    void close();
};
