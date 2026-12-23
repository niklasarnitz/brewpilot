#include "storage/PreferenceHelper.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include "storage/CleaningSettings.h"
#include "storage/Diagnostics.h"
#include "storage/DoseSettings.h"
#include "storage/UsageCounters.h"
#include <algorithm>
#include <cstddef>
#include <esp_random.h>
#include <type_traits>
#ifdef ESP_PLATFORM
#include <nvs.h>
#include <nvs_flash.h>
#endif

#if defined(ARDUINO_ARCH_ESP32)
extern "C" esp_err_t __real_nvs_flash_init();
extern "C" esp_err_t __wrap_nvs_flash_init()
{
    // Both pinned startup libraries erase the default partition on these two errors.
    // Leave it intact and report init failure so callers don't use unavailable storage.
    const auto error = __real_nvs_flash_init();
    return error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND ? ESP_FAIL : error;
}
#endif

// A save replaces one key. Preferences calls nvs_commit after the single NVS
// write; NVS recovers the old or new value after power loss. Never erase first.
PreferenceHelper::Read PreferenceHelper::CheckedPreferences::openRead(const char *name)
{
    // Preferences::begin hides the difference between an absent namespace and an open failure.
    _readOnly = true;
    const auto error = nvs_open(name, NVS_READONLY, &_handle);
    _started = error == ESP_OK; // Let Preferences close the handle it now owns.
    if (_started)
        return Read::Loaded;
    return error == ESP_ERR_NVS_NOT_FOUND ? Read::Missing : Read::Unavailable;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readSnapshot(
    const char *key, void *record, size_t size, size_t *actual)
{
    size_t length = size;
    const auto error = nvs_get_blob(_handle, key, record, &length);
    if (error != ESP_OK)
        return readFailure(key, error);
    if (!length)
        return Read::Unreadable;
    if (actual)
        *actual = length;
    else if (length != size)
        return Read::Unreadable;
    return Read::Loaded;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readFailure(const char *key, int error)
{
    if (error == ESP_ERR_NVS_NOT_FOUND)
    {
        // NVS can report a typed lookup as missing when the key holds another type.
        const auto found = nvs_find_key(_handle, key, nullptr);
        if (found == ESP_ERR_NVS_NOT_FOUND)
            return Read::Missing;
        if (found != ESP_OK)
            return Read::Unavailable;
    }
    appLog("NVS", "Unreadable record: %s", key);
    return error == ESP_ERR_NVS_INVALID_LENGTH || error == ESP_ERR_NVS_TYPE_MISMATCH ||
                   error == ESP_ERR_NVS_NOT_FOUND ? Read::Unreadable : Read::Unavailable;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readULong(const char *key, uint32_t &value)
{
    const auto error = nvs_get_u32(_handle, key, &value);
    return error == ESP_OK ? Read::Loaded : readFailure(key, error);
}

// Keep the existing NVS record across OTA. BLE startup and the loop use independent handles.
network::Packet PreferenceHelper::readNetwork(Read *result)
{
    CheckedPreferences store;
    network::Packet packet;
    auto status = store.openRead("network");
    if (status == Read::Loaded)
        status = store.readSnapshot("config", packet.bytes, sizeof(packet.bytes), &packet.length);
    if (result)
        *result = status;
    return packet;
}

bool PreferenceHelper::writeNetwork(const network::Packet &packet)
{
    if (!packet.length || packet.length > sizeof(packet.bytes))
        return false;
    Preferences store;
    bool saved = false;
    if (store.begin("network", false))
    {
        saved = store.putBytes("config", packet.bytes, packet.length) == packet.length;
        store.end();
    }
    if (!saved)
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Network));
    return saved;
}

PreferenceHelper::Read PreferenceHelper::readMachineName(std::string &name)
{
    name.clear();
    CheckedPreferences store;
    std::array<char, 33> stored{};
    if (const auto status = store.openRead("brewpilot"); status != Read::Loaded)
        return status;
    if (const auto status = store.readSnapshot("MACHINE_NAME", stored.data(), stored.size()); status != Read::Loaded)
        return status;
    if (stored.back() != '\0' || !DoseSettings::validName(stored.data()))
        return Read::Unreadable;
    name = stored.data();
    return Read::Loaded;
}

bool PreferenceHelper::writeMachineName(std::string_view name)
{
    if (!DoseSettings::validName(name))
        return false;
    CheckedPreferences store;
    if (!store.begin("brewpilot", false))
        return false;
    std::array<char, 33> stored{};
    if (store.readSnapshot("MACHINE_NAME", stored.data(), stored.size()) == Read::Unavailable)
        return false;
    stored.fill('\0');
    std::copy(name.begin(), name.end(), stored.begin());
    const bool saved = store.putBytes("MACHINE_NAME", stored.data(), stored.size()) == stored.size();
    store.end();
    return saved;
}

bool PreferenceHelper::writeBlob(const char *key, const void *data, size_t size)
{
    if (!open())
        return false;
    const bool saved = preferences.putBytes(key, data, size) == size;
    close();
    return saved;
}

PreferenceHelper::Read PreferenceHelper::readDiagnostics(diagnostics::Log &log)
{
    if (!open())
        return Read::Unavailable;
    const auto result = preferences.readSnapshot("DIAG", &log, sizeof(log));
    close();
    return result;
}

bool PreferenceHelper::writeDiagnostics(const diagnostics::Log &log)
{
    return writeBlob("DIAG", &log, sizeof(log));
}

PreferenceHelper::Read PreferenceHelper::readUsage(usage::Record &record)
{
    if (!open())
        return Read::Unavailable;
    const auto result = preferences.readSnapshot("USAGE", &record, sizeof(record));
    close();
    return result;
}

bool PreferenceHelper::writeUsage(const usage::Record &record)
{
    return writeBlob("USAGE", &record, sizeof(record));
}

namespace
{
constexpr char cleaningKey[] = "CLEANING";
struct CleaningRecord
{
    uint32_t version;
    cleaning::Settings settings;
};
static_assert(sizeof(CleaningRecord) == 20);
} // namespace

PreferenceHelper::Read PreferenceHelper::readCleaning(cleaning::Settings &settings)
{
    if (!open())
        return Read::Unavailable;
    const auto result = preferences.readCleaningRecord(settings);
    close();
    return result;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readCleaningRecord(cleaning::Settings &settings)
{
    CleaningRecord record{};
    if (const auto status = readSnapshot(cleaningKey, &record, sizeof(record)); status != Read::Loaded)
        return status;
    if (record.version != 1)
        return Read::Unreadable;
    settings = record.settings;
    return Read::Loaded;
}

bool PreferenceHelper::writeCleaning(const cleaning::Settings &settings)
{
    const CleaningRecord record{1, settings};
    return writeBlob(cleaningKey, &record, sizeof(record));
}

namespace
{
constexpr char doseKey[] = "DOSE_CFG";
constexpr char doseMarker[] = "DOSE_CFG_SEEN";
struct DoseRecord
{
    uint32_t version;
    uint32_t mode;
    DoseValues targets;
    decltype(DoseSettings::names) names;
    decltype(DoseSettings::corrections) corrections;
    decltype(DoseSettings::weighed) weighed; // Since version 3.
};
constexpr size_t unweighedDoseSize = offsetof(DoseRecord, weighed); // Version 2.
static_assert(unweighedDoseSize == 192 && sizeof(DoseRecord) == 240 &&
              std::has_unique_object_representations_v<DoseRecord>);
} // namespace

bool PreferenceHelper::CheckedPreferences::markDoseSettings(bool replaceUnreadable)
{
    const auto status = readDoseMarker();
    if (status == Read::Loaded)
        return true;
    if ((status == Read::Missing || (status == Read::Unreadable && replaceUnreadable)) &&
        putULong(doseMarker, 1) == sizeof(uint32_t))
        return true;
    appLog("NVS", "Dose publication marker not confirmed");
    return false;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readDoseMarker()
{
    uint32_t marker = 0;
    if (const auto status = readULong(doseMarker, marker); status != Read::Loaded)
        return status;
    return marker == 1 ? Read::Loaded : Read::Unreadable;
}

PreferenceHelper::Read PreferenceHelper::readDoseSettings(DoseSettings &settings)
{
    if (!open())
        return Read::Unavailable;
    const auto result = preferences.readDoseSettings(settings);
    close();
    return result;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readDoseSettings(DoseSettings &settings)
{
    const auto status = readDoseRecord(settings);
    if (status == Read::Missing)
    {
        const auto seen = readDoseMarker();
        if (seen == Read::Unavailable)
            return seen;
        if (seen != Read::Missing)
            return Read::Unreadable;
        settings = {};
        return Read::Loaded; // Unprogrammed machine. Save only when explicitly configured.
    }
    if (status != Read::Loaded)
        return status;
    if (!markDoseSettings())
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Doses));
    return Read::Loaded;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readDoseRecord(DoseSettings &settings)
{
    DoseRecord record{};
    size_t size = 0;
    if (const auto status = readSnapshot(doseKey, &record, sizeof(record), &size); status != Read::Loaded)
        return status;
    const auto &[version, mode, targets, names, corrections, weighed] = record;
    if (size != (version == 2 ? unweighedDoseSize : sizeof(record)))
        return Read::Unreadable;
    if (version < 2 || version > 3 || mode > uint8_t(DoseMode::Timed))
        return Read::Unreadable;
    if (!DoseSettings::validTargets(DoseMode(mode), targets))
        return Read::Unreadable;
    for (const auto &group : corrections)
        if (!std::all_of(group.begin(), group.end(), [](const RollingCorrection &window) { return window.valid(); }))
            return Read::Unreadable;
    settings = {DoseMode(mode), targets, names, corrections, weighed};
    return Read::Loaded;
}

bool PreferenceHelper::CheckedPreferences::putDoseRecord(const DoseSettings &settings)
{
    const DoseRecord record{3, uint8_t(settings.mode), settings.targets, settings.names, settings.corrections,
                            settings.weighed};
    return putBytes(doseKey, &record, sizeof(record)) == sizeof(record);
}

bool PreferenceHelper::writeDoseCorrection(const DoseSettings &settings)
{
    CheckedPreferences store;
    const bool saved = store.begin("brewpilot", false) && store.putDoseRecord(settings);
    // Backfill the marker if possible, but do not rewrite a confirmed snapshot on its account.
    diagnostics::journal.condition(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Doses),
                                   !saved || !store.markDoseSettings());
    return saved;
}

PreferenceHelper::DoseWrite PreferenceHelper::writeDoseSettings(const DoseSettings &settings,
                                                                const DoseSettings *previous, bool repair)
{
    CheckedPreferences store;
    auto outcome = DoseWrite::Failed;
    if (store.begin("brewpilot", false))
    {
        // Publish the marker only after a complete snapshot exists.
        outcome = DoseWrite::Uncertain;
        if (store.putDoseRecord(settings))
        {
            if (store.markDoseSettings(repair))
                outcome = DoseWrite::Saved;
        }
        else if (previous)
        {
            // A config edit always changes editable settings. A buffered correction
            // can differ from the durable window even when the edit did not publish.
            DoseSettings observed;
            if (store.readDoseRecord(observed) == Read::Loaded && observed.sameEditable(*previous))
                outcome = DoseWrite::Failed;
        }
        store.end();
    }
    if (outcome != DoseWrite::Saved)
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Doses));
    else
        diagnostics::journal.condition(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Doses), false);
    return outcome;
}

namespace
{
constexpr char scaleIdentityKey[] = "SCALE_ID";
struct ScaleIdentityRecord
{
    uint8_t version;
    scale::Identity identity;
    scale::Identity secondary;
};
constexpr size_t sharedScaleSize = 9;
static_assert(sizeof(ScaleIdentityRecord) == 17 && std::has_unique_object_representations_v<ScaleIdentityRecord>);
} // namespace

PreferenceHelper::Read PreferenceHelper::readScaleIdentity(scale::Identity &identity, std::optional<scale::Identity> &secondary)
{
    if (!open())
        return Read::Unavailable;
    ScaleIdentityRecord record{};
    size_t size = 0;
    const auto result = preferences.readSnapshot(scaleIdentityKey, &record, sizeof(record), &size);
    close();
    if (result != Read::Loaded)
        return result;
    if (!scale::validIdentity(record.identity))
        return Read::Unreadable;
    if (record.version == 1 && size == sharedScaleSize)
    {
        identity = record.identity;
        secondary.reset();
        return Read::Loaded;
    }
    if constexpr (groupCount == 2)
    {
        if (record.version != 2 || size != sizeof(record) || !scale::validIdentity(record.secondary) ||
            scale::samePeer(record.identity, record.secondary))
            return Read::Unreadable;
        identity = record.identity;
        secondary = record.secondary;
        return Read::Loaded;
    }
    else
        return Read::Unreadable;
}

bool PreferenceHelper::writeScaleIdentity(const scale::Identity &identity, std::optional<scale::Identity> secondary)
{
    const ScaleIdentityRecord record{uint8_t(secondary ? 2 : 1), identity, secondary.value_or(scale::Identity{})};
    return writeBlob(scaleIdentityKey, &record, secondary ? sizeof(record) : sharedScaleSize);
}

bool PreferenceHelper::removeScaleIdentity()
{
    if (!open())
        return false;
    const bool removed = preferences.remove(scaleIdentityKey);
    close();
    return removed;
}

namespace
{
// SHOT00 to SHOT19.
std::array<char, 8> shotKey(unsigned slot)
{
    return {'S', 'H', 'O', 'T', char('0' + slot / 10 % 10), char('0' + slot % 10), 0};
}
constexpr char shotNamespaceKey[] = "SHOT_NAMESPACE";
constexpr char shotNamespaceMarker[] = "SHOT_NS_SEEN";
} // namespace

PreferenceHelper::Read PreferenceHelper::readShot(unsigned slot, shots::Record &record)
{
    shots::StoredBytes bytes{};
    if (const auto status = preferences.readSnapshot(shotKey(slot).data(), bytes.data(), bytes.size());
        status != Read::Loaded)
        return status;
    return shots::decodeStored(bytes, slot, record) ? Read::Loaded : Read::Unreadable;
}

bool PreferenceHelper::writeShot(unsigned slot, const shots::StoredBytes &bytes)
{
    return writeBlob(shotKey(slot).data(), bytes.data(), bytes.size());
}

bool PreferenceHelper::removeShot(unsigned slot)
{
    return preferences.remove(shotKey(slot).data());
}

PreferenceHelper::Read PreferenceHelper::reserveBoot(uint32_t &boot, uint32_t atLeast,
                                                     uint32_t highestStored, bool unreadableSlots)
{
    constexpr char key[] = "SHOT_EPOCH";
    constexpr char markerKey[] = "SHOT_EPOCH_SEEN";
    uint32_t saved = 0;
    uint32_t marker = 0;
    const auto status = preferences.readULong(key, saved);
    const auto seen = preferences.readULong(markerKey, marker);
    if (status == Read::Unavailable || seen == Read::Unavailable)
        return Read::Unavailable;
    // If the counter disappears after use, do not start again at boot one.
    if (status == Read::Unreadable || seen == Read::Unreadable || (seen == Read::Loaded && marker != 1) ||
        saved < highestStored || saved == UINT32_MAX)
        return Read::Unreadable;
    if (!saved)
    {
        if (status == Read::Loaded || seen == Read::Loaded || unreadableSlots)
            return Read::Unreadable;
        uint32_t namespaceSeen = 0;
        const auto namespaceMarker = preferences.readULong(shotNamespaceMarker, namespaceSeen);
        if (namespaceMarker != Read::Missing)
            return namespaceMarker == Read::Unavailable ? Read::Unavailable : Read::Unreadable;
        std::array<uint8_t, sizeof(uint64_t)> bytes{};
        const auto namespaceRecord = preferences.readSnapshot(shotNamespaceKey, bytes.data(), bytes.size());
        if (namespaceRecord != Read::Missing)
            return namespaceRecord == Read::Unavailable ? Read::Unavailable : Read::Unreadable;
    }
    // Older firmware numbered shot power-ons separately in 16 bits. Never fall behind it.
    uint32_t legacy = 0;
    if (preferences.readULong("BOOTS", legacy) == Read::Unavailable)
        return Read::Unavailable;
    const auto next = std::max({saved + 1, std::min<uint32_t>(legacy, UINT16_MAX) + 1, atLeast});
    if (preferences.putULong(key, next) != sizeof(next))
        return Read::Unavailable;
    if (seen == Read::Missing && preferences.putULong(markerKey, 1) != sizeof(marker))
        return Read::Unavailable;
    boot = next;
    return Read::Loaded;
}

PreferenceHelper::Read PreferenceHelper::loadHistoryNamespace(uint64_t &value, bool bootReserved)
{
    std::array<uint8_t, sizeof(uint64_t)> bytes{};
    const auto status = preferences.readSnapshot(shotNamespaceKey, bytes.data(), bytes.size());
    uint32_t marker = 0;
    const auto seen = preferences.readULong(shotNamespaceMarker, marker);
    if (status == Read::Unavailable || seen == Read::Unavailable)
        return Read::Unavailable;
    if (status == Read::Unreadable || seen == Read::Unreadable ||
        (seen == Read::Loaded && marker != 1))
        return Read::Unreadable;
    uint64_t candidate;
    if (status == Read::Missing)
    {
        // A missing value after publication is damage, not permission to relabel old records.
        if (seen == Read::Loaded)
            return Read::Unreadable;
        // Do not create evidence of a used ID space before its first reservation succeeds.
        if (!bootReserved)
            return Read::Unavailable;
        const uint64_t high = esp_random();
        candidate = (high << 32) | esp_random();
        auto *out = bytes.data();
        bytes::put(out, candidate);
        if (!candidate || preferences.putBytes(shotNamespaceKey, bytes.data(), bytes.size()) != bytes.size())
            return Read::Unavailable;
    }
    else
    {
        const auto *in = bytes.data();
        candidate = bytes::get<uint64_t>(in);
        if (!candidate)
            return Read::Unreadable;
    }
    if (seen == Read::Missing && preferences.putULong(shotNamespaceMarker, 1) != sizeof(marker))
        return Read::Unavailable;
    value = candidate;
    return Read::Loaded;
}

namespace
{
using diagnostics::Setting;

struct ScalarSetting
{
    const char *name;
    Setting context;
};

ScalarSetting scalarSetting(PreferenceKey key)
{
    switch (key)
    {
    case PreferenceKey::TeaWaterMilliseconds:
        return {"T_M", Setting::Tea};
    case PreferenceKey::INVALID:
        break;
    }

    return {};
}
} // namespace

bool PreferenceHelper::setULong(PreferenceKey key, uint32_t value)
{
    const auto [name, context] = scalarSetting(key);
    if (name == nullptr)
    {
        appLog("NVS", "Invalid write key");
        return false;
    }

    bool saved = false;
    if (open())
    {
        saved = preferences.putULong(name, value) == sizeof(uint32_t);
        close();
    }
    if (!saved)
    {
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(context));
        appLog("NVS", "Write not confirmed: %s", name);
    }
    return saved;
}

PreferenceHelper::Read PreferenceHelper::readULong(PreferenceKey key, uint32_t &value)
{
    const char *name = scalarSetting(key).name;
    if (name == nullptr)
    {
        appLog("NVS", "Invalid read key");
        return Read::Unreadable;
    }

    if (!open())
        return Read::Unavailable;
    const auto result = preferences.readULong(name, value);
    close();
    return result;
}

bool PreferenceHelper::open()
{
    if (!preferences.begin("brewpilot", false))
    {
        appLog("NVS", "Could not open NVS");
        return false;
    }
    return true;
}

void PreferenceHelper::close()
{
    preferences.end();
}
