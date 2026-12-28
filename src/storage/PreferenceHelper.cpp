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

using diagnostics::Setting;

#if defined(ARDUINO_ARCH_ESP32)
extern "C" esp_err_t __real_nvs_flash_init();
extern "C" esp_err_t __wrap_nvs_flash_init()
{
    // Both pinned startup libraries erase the default partition on these two errors, which NVS reports only
    // after reading every page: a newer format, or a layout without a spare page. Neither goes away by itself.
    // It costs every stored setting, so make sure with a second look. Any other error leaves the flash alone.
    const auto unusable = [](esp_err_t error) {
        return error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND;
    };
    if (const auto error = __real_nvs_flash_init(); !unusable(error))
        return error;
    constexpr uint32_t retryDelayMs = 100;
    vTaskDelay(pdMS_TO_TICKS(retryDelayMs));
    const auto error = __real_nvs_flash_init();
    PreferenceHelper::storageErased = unusable(error);
    return error;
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
    if (error == ESP_ERR_NVS_INVALID_LENGTH || error == ESP_ERR_NVS_TYPE_MISMATCH || error == ESP_ERR_NVS_NOT_FOUND)
        return Read::Unreadable;
    appLog("NVS", "Could not read record: %s", key);
    return Read::Unavailable;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::dropUnreadable(const char *key, Read status)
{
    if (status != Read::Unreadable)
        return status;
    const bool removed = remove(key);
    appLog("NVS", "%s unreadable record: %s", removed ? "Removed" : "Could not remove", key);
    return removed ? Read::Missing : Read::Unavailable;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::dropSetting(const char *key, Read status,
                                                                         diagnostics::Setting setting)
{
    const auto result = dropUnreadable(key, status);
    if (status == Read::Unreadable && result == Read::Missing)
        diagnostics::journal.record(diagnostics::Code::SettingsUnreadable, uint8_t(setting), diagnostics::dropped);
    return result;
}

bool PreferenceHelper::CheckedPreferences::erase(const char *key)
{
    return nvs_find_key(_handle, key, nullptr) == ESP_ERR_NVS_NOT_FOUND || remove(key);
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

PreferenceHelper::Read PreferenceHelper::dropNetwork()
{
    CheckedPreferences store;
    return store.begin("network", false) ? store.dropSetting("config", Read::Unreadable, Setting::Network) : Read::Unavailable;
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
    if (!store.begin("brewpilot", false))
        return Read::Unavailable;
    auto status = store.readSnapshot("MACHINE_NAME", stored.data(), stored.size());
    if (status == Read::Loaded && (stored.back() != '\0' || !DoseSettings::validName(stored.data())))
        status = Read::Unreadable;
    if (status == Read::Loaded)
        name = stored.data();
    return store.dropSetting("MACHINE_NAME", status, Setting::MachineName);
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

PreferenceHelper::WriteResult PreferenceHelper::writeBlob(const char *key, const void *data, size_t size)
{
    if (!open())
        return WriteResult::Failed;
    const bool saved = preferences.putBytes(key, data, size) == size;
    close();
    return saved ? WriteResult::Saved : WriteResult::Uncertain;
}

PreferenceHelper::Read PreferenceHelper::readDiagnostics(diagnostics::Log &log)
{
    if (!open())
        return Read::Unavailable;
    auto result = preferences.readSnapshot("DIAG", &log, sizeof(log));
    if (result == Read::Loaded && !log.valid())
        result = Read::Unreadable;
    if (result == Read::Unreadable)
        log = {};
    close();
    return result;
}

PreferenceHelper::Read PreferenceHelper::dropDiagnostics()
{
    if (!open())
        return Read::Unavailable;
    const auto result = preferences.dropUnreadable("DIAG", Read::Unreadable);
    close();
    return result;
}

bool PreferenceHelper::writeDiagnostics(const diagnostics::Log &log)
{
    return writeBlob("DIAG", &log, sizeof(log)) == WriteResult::Saved;
}

PreferenceHelper::Read PreferenceHelper::readUsage(usage::Record &record)
{
    if (!open())
        return Read::Unavailable;
    auto result = preferences.readSnapshot("USAGE", &record, sizeof(record));
    if (result == Read::Loaded && record.version != usage::Record::format)
        result = Read::Unreadable;
    result = preferences.dropSetting("USAGE", result, Setting::Usage);
    close();
    return result;
}

bool PreferenceHelper::writeUsage(const usage::Record &record)
{
    return writeBlob("USAGE", &record, sizeof(record)) == WriteResult::Saved;
}

namespace
{
constexpr char cleaningKey[] = "CLEANING";
constexpr uint32_t cleaningVersion = 1;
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
    const auto result = preferences.dropSetting(cleaningKey, preferences.readCleaningRecord(settings), Setting::Backflush);
    close();
    return result;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readCleaningRecord(cleaning::Settings &settings)
{
    CleaningRecord record{};
    if (const auto status = readSnapshot(cleaningKey, &record, sizeof(record)); status != Read::Loaded)
        return status;
    if (record.version != cleaningVersion || !record.settings.valid())
        return Read::Unreadable;
    settings = record.settings;
    return Read::Loaded;
}

bool PreferenceHelper::writeCleaning(const cleaning::Settings &settings)
{
    const CleaningRecord record{cleaningVersion, settings};
    return writeBlob(cleaningKey, &record, sizeof(record)) == WriteResult::Saved;
}

namespace
{
constexpr char doseKey[] = "DOSE_CFG";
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

PreferenceHelper::Read PreferenceHelper::readDoseSettings(DoseSettings &settings)
{
    if (!open())
        return Read::Unavailable;
    const auto result = preferences.dropSetting(doseKey, preferences.readDoseRecord(settings), Setting::Doses);
    close();
    if (result != Read::Missing)
        return result;
    settings = {};
    return Read::Loaded; // Unprogrammed machine. Save only when explicitly configured.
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
    diagnostics::journal.condition(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Doses), !saved);
    return saved;
}

PreferenceHelper::WriteResult PreferenceHelper::writeDoseSettings(const DoseSettings &settings,
                                                                  const DoseSettings *previous)
{
    CheckedPreferences store;
    auto outcome = WriteResult::Failed;
    if (store.begin("brewpilot", false))
    {
        outcome = WriteResult::Uncertain;
        if (store.putDoseRecord(settings))
            outcome = WriteResult::Saved;
        else if (previous)
        {
            // A config edit always changes editable settings. A buffered correction
            // can differ from the durable window even when the edit did not publish.
            DoseSettings observed;
            if (store.readDoseRecord(observed) == Read::Loaded && observed.sameEditable(*previous))
                outcome = WriteResult::Failed;
        }
        store.end();
    }
    if (outcome != WriteResult::Saved)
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
constexpr uint8_t sharedScaleVersion = 1;
constexpr uint8_t scalePairVersion = 2; // M29 only.
constexpr size_t sharedScaleSize = offsetof(ScaleIdentityRecord, secondary);
static_assert(sizeof(ScaleIdentityRecord) == 17 && std::has_unique_object_representations_v<ScaleIdentityRecord>);

bool validScales(const ScaleIdentityRecord &record, size_t size)
{
    if (!scale::validIdentity(record.identity))
        return false;
    if constexpr (groupCount == 2)
        if (record.version == scalePairVersion)
            return size == sizeof(record) && scale::validIdentity(record.secondary) &&
                   !scale::samePeer(record.identity, record.secondary);
    return record.version == sharedScaleVersion && size == sharedScaleSize;
}
} // namespace

PreferenceHelper::Read PreferenceHelper::readScaleIdentity(scale::Identity &identity, std::optional<scale::Identity> &secondary)
{
    if (!open())
        return Read::Unavailable;
    ScaleIdentityRecord record{};
    size_t size = 0;
    auto result = preferences.readSnapshot(scaleIdentityKey, &record, sizeof(record), &size);
    if (result == Read::Loaded && !validScales(record, size))
        result = Read::Unreadable;
    result = preferences.dropSetting(scaleIdentityKey, result, Setting::Scale);
    close();
    if (result != Read::Loaded)
        return result;
    identity = record.identity;
    secondary.reset();
    if constexpr (groupCount == 2)
        if (record.version == scalePairVersion)
            secondary = record.secondary;
    return Read::Loaded;
}

PreferenceHelper::WriteResult PreferenceHelper::writeScaleIdentity(const scale::Identity &identity,
                                                                   std::optional<scale::Identity> secondary)
{
    const uint8_t version = secondary ? scalePairVersion : sharedScaleVersion;
    const ScaleIdentityRecord record{version, identity, secondary.value_or(scale::Identity{})};
    return writeBlob(scaleIdentityKey, &record, secondary ? sizeof(record) : sharedScaleSize);
}

PreferenceHelper::WriteResult PreferenceHelper::removeScaleIdentity()
{
    if (!open())
        return WriteResult::Failed;
    const bool removed = preferences.remove(scaleIdentityKey);
    close();
    return removed ? WriteResult::Saved : WriteResult::Uncertain;
}

namespace
{
// SHOT00 to SHOT19.
std::array<char, 8> shotKey(unsigned slot)
{
    return {'S', 'H', 'O', 'T', char('0' + slot / 10 % 10), char('0' + slot % 10), 0};
}
constexpr char shotNamespaceKey[] = "SHOT_NAMESPACE";
constexpr char shotEpochKey[] = "SHOT_EPOCH";
} // namespace

PreferenceHelper::Read PreferenceHelper::readShot(unsigned slot, shots::Record &record)
{
    shots::StoredBytes bytes{};
    const auto key = shotKey(slot);
    auto status = preferences.readSnapshot(key.data(), bytes.data(), bytes.size());
    if (status == Read::Loaded && !shots::decodeStored(bytes, slot, record))
        status = Read::Unreadable;
    return status;
}

PreferenceHelper::Read PreferenceHelper::dropShot(unsigned slot)
{
    return preferences.dropUnreadable(shotKey(slot).data(), Read::Unreadable);
}

bool PreferenceHelper::writeShot(unsigned slot, const shots::StoredBytes &bytes)
{
    return writeBlob(shotKey(slot).data(), bytes.data(), bytes.size()) == WriteResult::Saved;
}

bool PreferenceHelper::dropShots(bool withBoot)
{
    // The namespace goes first. If power fails later, the remaining shots or the missing namespace
    // still show the damage, and a reused boot number cannot repeat an ID the app knows.
    if (!preferences.erase(shotNamespaceKey))
        return false;
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
        if (!preferences.erase(shotKey(slot).data()))
            return false;
    return !withBoot || preferences.erase(shotEpochKey);
}

PreferenceHelper::Read PreferenceHelper::reserveBoot(uint32_t &boot, uint32_t atLeast,
                                                     uint32_t highestStored, bool hiddenSlots)
{
    uint32_t saved = 0;
    auto status = preferences.readULong(shotEpochKey, saved);
    if (status == Read::Loaded && (!saved || saved < highestStored || saved == UINT32_MAX))
        status = Read::Unreadable;
    if (status == Read::Missing)
    {
        // A new machine has neither shots nor a namespace. Otherwise the counter was lost,
        // and starting at one would reuse shot IDs the app already knows.
        std::array<uint8_t, sizeof(uint64_t)> bytes{};
        const auto identity = preferences.readSnapshot(shotNamespaceKey, bytes.data(), bytes.size());
        if (identity == Read::Unavailable)
            return identity;
        if (highestStored || identity != Read::Missing)
            status = Read::Unreadable;
    }
    if (status != Read::Loaded && hiddenSlots)
        return Read::Unavailable; // Decide once every slot has been read.
    if (status == Read::Unreadable || status == Read::Unavailable)
        return status;
    // Older firmware numbered shot power-ons separately in 16 bits. Never fall behind it.
    uint32_t legacy = 0;
    if (preferences.readULong("BOOTS", legacy) == Read::Unavailable)
        return Read::Unavailable;
    const auto next = std::max({saved + 1, std::min<uint32_t>(legacy, UINT16_MAX) + 1, atLeast});
    if (preferences.putULong(shotEpochKey, next) != sizeof(next))
        return Read::Unavailable;
    boot = next;
    return Read::Loaded;
}

PreferenceHelper::Read PreferenceHelper::loadHistoryNamespace(uint64_t &value, bool bootReserved,
                                                              bool earlierShots, bool hiddenSlots)
{
    std::array<uint8_t, sizeof(uint64_t)> bytes{};
    const auto status = preferences.readSnapshot(shotNamespaceKey, bytes.data(), bytes.size());
    if (status == Read::Loaded)
    {
        const auto *in = bytes.data();
        value = bytes::get<uint64_t>(in);
        if (value)
            return Read::Loaded;
    }
    if (status == Read::Unavailable || hiddenSlots)
        return Read::Unavailable;
    // Shots from earlier boots belong to the lost value. Under a new one the app would list them twice.
    if (status != Read::Missing || earlierShots)
        return Read::Unreadable;
    // Do not create evidence of a used ID space before its first reservation succeeds.
    if (!bootReserved)
        return Read::Unavailable;
    const uint64_t high = esp_random();
    const uint64_t candidate = (high << 32) | esp_random();
    auto *out = bytes.data();
    bytes::put(out, candidate);
    if (!candidate || preferences.putBytes(shotNamespaceKey, bytes.data(), bytes.size()) != bytes.size())
        return Read::Unavailable;
    value = candidate;
    return Read::Loaded;
}

namespace
{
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

PreferenceHelper::WriteResult PreferenceHelper::setULong(PreferenceKey key, uint32_t value)
{
    const auto [name, context] = scalarSetting(key);
    if (name == nullptr)
    {
        appLog("NVS", "Invalid write key");
        return WriteResult::Failed;
    }

    auto result = WriteResult::Failed;
    if (open())
    {
        result = preferences.putULong(name, value) == sizeof(uint32_t) ? WriteResult::Saved : WriteResult::Uncertain;
        close();
    }
    if (result != WriteResult::Saved)
    {
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(context));
        appLog("NVS", "Write not confirmed: %s", name);
    }
    return result;
}

PreferenceHelper::Read PreferenceHelper::readULong(PreferenceKey key, uint32_t &value)
{
    const auto [name, context] = scalarSetting(key);
    if (name == nullptr)
    {
        appLog("NVS", "Invalid read key");
        return Read::Unreadable;
    }

    if (!open())
        return Read::Unavailable;
    const auto result = preferences.dropSetting(name, preferences.readULong(name, value), context);
    close();
    return result;
}

bool PreferenceHelper::open()
{
    const bool success = preferences.begin("brewpilot", false);
    if (!success)
        appLog("NVS", "Could not open NVS");
    return success;
}

void PreferenceHelper::close()
{
    preferences.end();
}
