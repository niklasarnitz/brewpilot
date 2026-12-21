#pragma once

#include <stdint.h>

#include <Preferences.h>
#include "ble/Scale.h"
#include "ble/Shots.h"
#include "network/Packet.h"
#include "storage/DoseSettings.h"
#include <optional>

namespace diagnostics { struct Log; }
namespace usage { struct Record; }
namespace cleaning { struct Settings; }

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
    enum class Read { Missing, Loaded, Unreadable, Unavailable };
    enum class DoseWrite { Saved, Failed, Uncertain };

private:
    struct CheckedPreferences : Preferences
    {
        Read readBytes(const char *key, uint8_t *bytes, size_t capacity, size_t *length = nullptr);
        Read readULong(const char *key, uint32_t &value);
        Read readDoseRecord(DoseSettings &settings);
        bool putDoseRecord(const DoseSettings &settings);
        bool markDoseSettings(bool replaceUnreadable = false);
    } preferences;

    const char *toString(PreferenceKey key) const;
    Read readDoseSnapshot(DoseSettings &settings);
    bool readLegacyDoses(DoseValues &values);

public:
    static network::Packet readNetwork(Read *result = nullptr);
    static bool writeNetwork(const network::Packet &packet);

    Read readDiagnostics(diagnostics::Log &log, size_t &length);
    bool writeDiagnostics(const diagnostics::Log &log);

    Read readUsage(usage::Record &record);
    bool writeUsage(const usage::Record &record);

    Read readCleaning(cleaning::Settings &settings);
    bool writeCleaning(const cleaning::Settings &settings);

    Read readDoseSettings(DoseSettings &settings);
    DoseWrite writeDoseSettings(const DoseSettings &settings, const DoseSettings *previous = nullptr,
                                bool repair = false);
    bool writeDoseCorrection(const DoseSettings &settings);
    Read readScale(scale::Request &settings);
    Read readScaleIdentity(scale::Identity &identity, std::optional<scale::Identity> &secondary);
    bool writeScaleIdentity(const scale::Identity &identity, std::optional<scale::Identity> secondary = std::nullopt);

    // Reads and epoch reservation need an open handle; a slot write opens its own.
    Read readShot(unsigned slot, shots::Record &record);
    bool writeShot(unsigned slot, const uint8_t *bytes, size_t length);
    bool reserveShotEpoch(uint32_t &epoch);
    uint64_t loadHistoryNamespace(); // Open handle; zero if no durable value could be confirmed.

    bool setULong(PreferenceKey key, uint32_t value);

    Read readULong(PreferenceKey key, uint32_t &value);

    bool open();

    void close();
};
