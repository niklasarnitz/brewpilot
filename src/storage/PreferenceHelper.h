#pragma once

#include <stdint.h>
#include <string>
#include <string_view>

#include <Preferences.h>
#include "domain/Scale.h"
#include "domain/Shots.h"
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
    PulsesPerLitreGroupOne,
    PulsesPerLitreGroupTwo,
};

class PreferenceHelper
{
public:
    enum class Read { Missing, Loaded, Unreadable, Unavailable };
    enum class DoseWrite { Saved, Failed, Uncertain };

private:
    struct CheckedPreferences : Preferences
    {
        Read openRead(const char *name);
        Read readFailure(const char *key, int error);
        Read readSnapshot(const char *key, void *record, size_t size, size_t *actual = nullptr);
        Read readULong(const char *key, uint32_t &value);
        Read readDoseSettings(DoseSettings &settings);
        Read readDoseRecord(DoseSettings &settings);
        Read readCleaningRecord(cleaning::Settings &settings);
        Read readDoseMarker();
        bool putDoseRecord(const DoseSettings &settings);
        bool markDoseSettings(bool replaceUnreadable = false);
    } preferences;

    bool writeBlob(const char *key, const void *data, size_t size);

public:
    static network::Packet readNetwork(Read *result = nullptr);
    static bool writeNetwork(const network::Packet &packet);
    static Read readMachineName(std::string &name);
    static bool writeMachineName(std::string_view name);

    Read readDiagnostics(diagnostics::Log &log);
    bool writeDiagnostics(const diagnostics::Log &log);

    Read readUsage(usage::Record &record);
    bool writeUsage(const usage::Record &record);

    Read readCleaning(cleaning::Settings &settings);
    bool writeCleaning(const cleaning::Settings &settings);

    Read readDoseSettings(DoseSettings &settings);
    DoseWrite writeDoseSettings(const DoseSettings &settings, const DoseSettings *previous = nullptr,
                                bool repair = false);
    bool writeDoseCorrection(const DoseSettings &settings);
    Read readScaleIdentity(scale::Identity &identity, std::optional<scale::Identity> &secondary);
    bool writeScaleIdentity(const scale::Identity &identity, std::optional<scale::Identity> secondary = std::nullopt);
    bool removeScaleIdentity();

    // Shot reads and boot reservation need an open handle; a slot write opens its own.
    Read readShot(unsigned slot, shots::Record &record);
    bool writeShot(unsigned slot, const shots::StoredBytes &bytes);
    // Deletes a slot whose content is invalid. Needs an open handle like readShot.
    bool removeShot(unsigned slot);
    // Numbers this boot, at least atLeast and above every stored shot.
    Read reserveBoot(uint32_t &boot, uint32_t atLeast, uint32_t highestStored, bool unreadableSlots);
    Read loadHistoryNamespace(uint64_t &value, bool bootReserved);

    bool setULong(PreferenceKey key, uint32_t value);

    Read readULong(PreferenceKey key, uint32_t &value);

    bool open();

    void close();
};
