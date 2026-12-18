#pragma once

#include <stdint.h>

#include <Preferences.h>
#include "ble/Scale.h"
#include "network/Packet.h"

enum class PreferenceKey
{
    INVALID,
    FlowMeterPulsesLeftSingleEspresso,
    FlowMeterPulsesRightSingleEspresso,
    FlowMeterPulsesLeftDoubleEspresso,
    FlowMeterPulsesRightDoubleEspresso,
    TeaWaterMilliseconds,
    BackflushCycles,
    PulsesPerLitreGroupOne,
    PulsesPerLitreGroupTwo,
};

class PreferenceHelper
{
private:
    Preferences preferences;

    const char *toString(PreferenceKey key) const;

public:
    static network::Packet readNetwork();
    static bool writeNetwork(const network::Packet &packet);

    bool readScale(scale::Request &settings);
    bool writeScale(const scale::Request &settings);

    bool setULong(PreferenceKey key, uint32_t value);

    uint32_t getULong(PreferenceKey key, uint32_t defaultValue = 0);

    bool open();

    void close();
};
