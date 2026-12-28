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

namespace diagnostics
{
struct Log;
enum class Setting : uint8_t;
}
namespace usage { struct Record; }
namespace cleaning { struct Settings; }

enum class PreferenceKey
{
    INVALID,
    TeaWaterMilliseconds,
};

class PreferenceHelper
{
public:
    // Unreadable means the content itself doesn't fit, such as a record in another format. The readers below delete
    // it, record that and report Missing, or Unavailable if that fails. Unavailable data may be fine and is never
    // deleted. Only the network, diagnostics and shot readers report Unreadable. Their callers delete it.
    enum class Read { Missing, Loaded, Unreadable, Unavailable };
    enum class DoseWrite { Saved, Failed, Uncertain };

private:
    struct CheckedPreferences : Preferences
    {
        Read openRead(const char *name);
        Read readFailure(const char *key, int error);
        Read dropUnreadable(const char *key, Read status);
        Read dropSetting(const char *key, Read status, diagnostics::Setting setting); // Records it, too.
        bool erase(const char *key); // True if the key is gone, also when it never existed.
        Read readSnapshot(const char *key, void *record, size_t size, size_t *actual = nullptr);
        Read readULong(const char *key, uint32_t &value);
        Read readDoseRecord(DoseSettings &settings);
        Read readCleaningRecord(cleaning::Settings &settings);
        bool putDoseRecord(const DoseSettings &settings);
    } preferences;

    bool writeBlob(const char *key, const void *data, size_t size, bool *attempted = nullptr);

public:
    // This start found the whole settings partition unusable, so the startup libraries erased it.
    static inline constinit bool storageErased = false;

    static network::Packet readNetwork(Read *result = nullptr);
    static Read dropNetwork(); // Not from the BLE task: it could delete a record saved in the meantime.
    static bool writeNetwork(const network::Packet &packet);
    static Read readMachineName(std::string &name);
    static bool writeMachineName(std::string_view name);

    Read readDiagnostics(diagnostics::Log &log);
    Read dropDiagnostics();
    bool writeDiagnostics(const diagnostics::Log &log);

    Read readUsage(usage::Record &record);
    bool writeUsage(const usage::Record &record);

    Read readCleaning(cleaning::Settings &settings);
    bool writeCleaning(const cleaning::Settings &settings);

    Read readDoseSettings(DoseSettings &settings);
    DoseWrite writeDoseSettings(const DoseSettings &settings, const DoseSettings *previous = nullptr);
    bool writeDoseCorrection(const DoseSettings &settings);
    Read readScaleIdentity(scale::Identity &identity, std::optional<scale::Identity> &secondary);
    // These writes set attempted once the store is open. Only then can a failed write have changed flash.
    bool writeScaleIdentity(const scale::Identity &identity, std::optional<scale::Identity> secondary = std::nullopt,
                            bool *attempted = nullptr);
    bool removeScaleIdentity(bool *attempted = nullptr);

    // Shot reads and boot reservation need an open handle; a slot write opens its own.
    Read readShot(unsigned slot, shots::Record &record);
    Read dropShot(unsigned slot);
    bool writeShot(unsigned slot, const shots::StoredBytes &bytes);
    // Deletes every shot and the namespace, and the boot number on request. Needs an open handle like readShot.
    bool dropShots(bool withBoot);
    // Numbers this boot, at least atLeast and above every stored shot. Hidden slots exist but could not be read.
    Read reserveBoot(uint32_t &boot, uint32_t atLeast, uint32_t highestStored, bool hiddenSlots);
    Read loadHistoryNamespace(uint64_t &value, bool bootReserved, bool earlierShots, bool hiddenSlots);

    bool setULong(PreferenceKey key, uint32_t value, bool *attempted = nullptr); // Like writeScaleIdentity.

    Read readULong(PreferenceKey key, uint32_t &value);

    bool open(bool *opened = nullptr);

    void close();
};
