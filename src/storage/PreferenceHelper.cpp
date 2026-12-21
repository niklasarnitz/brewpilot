#include "storage/PreferenceHelper.h"

#include "Log.h"
#include "config/SelectedMachine.h"
#include "storage/CleaningSettings.h"
#include "storage/Diagnostics.h"
#include "storage/UsageCounters.h"
#include <algorithm>
#include <esp_random.h>
#include <type_traits>
#ifdef ESP_PLATFORM
#include <nvs.h>
#endif

// A save replaces one key. Preferences calls nvs_commit after the single NVS
// write; NVS recovers the old or new value after power loss. Never erase first.
PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readBytes(
    const char *key, uint8_t *bytes, size_t capacity, size_t *length)
{
    if (const size_t size = getBytes(key, bytes, capacity); size && (length || size == capacity))
    {
        if (length)
            *length = size;
        return Read::Loaded;
    }
    // Preferences returns zero both for missing records and for read errors.
    if (nvs_find_key(_handle, key, nullptr) == ESP_ERR_NVS_NOT_FOUND)
        return Read::Missing;
    appLog("NVS", "Unreadable record: %s", key);
    return Read::Unreadable;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readSnapshot(
    const char *key, void *record, size_t size, size_t *actual)
{
    size_t length = size;
    const auto error = nvs_get_blob(_handle, key, record, &length);
    if (error != ESP_OK)
        return readFailure(key, error);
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
    if (error == ESP_OK)
        return Read::Loaded;
    if (error == ESP_ERR_NVS_NOT_FOUND)
        return Read::Missing;
    appLog("NVS", "Unreadable setting: %s", key);
    return Read::Unreadable;
}

// Keep the existing NVS record across OTA. BLE startup and the loop use independent handles.
network::Packet PreferenceHelper::readNetwork(Read *result)
{
    CheckedPreferences store;
    network::Packet packet;
    auto status = Read::Missing; // Read-only begin also fails before the namespace exists.
    if (store.begin("network", true))
    {
        status = store.readBytes("config", packet.bytes, sizeof(packet.bytes), &packet.length);
        store.end();
    }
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

void PreferenceHelper::readMachineName(std::string &name)
{
    name.clear();
    CheckedPreferences store;
    std::array<char, 33> stored{};
    if (!store.begin("brewpilot", true))
        return;
    const auto result = store.readBytes("MACHINE_NAME", reinterpret_cast<uint8_t *>(stored.data()), stored.size());
    store.end();
    if (result == Read::Loaded && stored.back() == '\0' && DoseSettings::validName(stored.data()))
        name = stored.data();
}

bool PreferenceHelper::writeMachineName(std::string_view name)
{
    if (!DoseSettings::validName(name))
        return false;
    Preferences store;
    if (!store.begin("brewpilot", false))
        return false;
    std::array<char, 33> stored{};
    std::copy(name.begin(), name.end(), stored.begin());
    const bool saved = store.putBytes("MACHINE_NAME", stored.data(), stored.size()) == stored.size();
    store.end();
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
    if (!open())
        return false;
    const bool saved = preferences.putBytes("DIAG", &log, sizeof(log)) == sizeof(log);
    close();
    return saved;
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
    if (!open())
        return false;
    const bool saved = preferences.putBytes("USAGE", &record, sizeof(record)) == sizeof(record);
    close();
    return saved;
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
    return preferences.readCleaningRecord(settings);
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readCleaningRecord(cleaning::Settings &settings)
{
    CleaningRecord record{};
    size_t size = sizeof(record);
    const auto error = nvs_get_blob(_handle, cleaningKey, &record, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND)
    {
        // A typed lookup can miss a key that exists with a different type.
        const auto key = nvs_find_key(_handle, cleaningKey, nullptr);
        return key == ESP_ERR_NVS_NOT_FOUND ? Read::Missing : key == ESP_OK ? Read::Unreadable : Read::Unavailable;
    }
    if (error == ESP_ERR_NVS_TYPE_MISMATCH || error == ESP_ERR_NVS_INVALID_LENGTH)
        return Read::Unreadable;
    if (error != ESP_OK)
        return Read::Unavailable;
    if (size != sizeof(record) || record.version != 1)
        return Read::Unreadable;
    settings = record.settings;
    return Read::Loaded;
}

bool PreferenceHelper::writeCleaning(const cleaning::Settings &settings)
{
    if (!open())
        return false;
    const CleaningRecord record{1, settings};
    const bool saved = preferences.putBytes(cleaningKey, &record, sizeof(record)) == sizeof(record);
    close();
    return saved;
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
};
static_assert(sizeof(DoseRecord) == 192 && std::has_unique_object_representations_v<DoseRecord>);

bool validWeights(const DoseValues &weights)
{
    return std::all_of(weights.begin(), weights.end(), [](uint32_t value) {
        return value == 0 || validDoseWeight(value);
    });
}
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
    const auto error = nvs_get_u32(_handle, doseMarker, &marker);
    if (error != ESP_OK)
        return readFailure(doseMarker, error);
    return marker == 1 ? Read::Loaded : Read::Unreadable;
}

PreferenceHelper::Read PreferenceHelper::readDoseSettings(DoseSettings &settings)
{
    const auto status = preferences.readDoseRecord(settings);
    if (status == Read::Missing)
    {
        const auto seen = preferences.readDoseMarker();
        if (seen == Read::Unavailable)
            return seen;
        if (seen != Read::Missing)
            return Read::Unreadable;
        settings = {};
        return Read::Loaded; // Unprogrammed machine. Save only when explicitly configured.
    }
    if (status != Read::Loaded)
        return status;
    if (!preferences.markDoseSettings())
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(diagnostics::Setting::Doses));
    return Read::Loaded;
}

PreferenceHelper::Read PreferenceHelper::CheckedPreferences::readDoseRecord(DoseSettings &settings)
{
    DoseRecord record{};
    if (const auto status = readSnapshot(doseKey, &record, sizeof(record)); status != Read::Loaded)
        return status;
    const auto &[version, mode, targets, names, corrections] = record;
    if (version != 2 || mode > uint8_t(DoseMode::Timed))
        return Read::Unreadable;
    if (mode == uint8_t(DoseMode::BrewByWeight) && !validWeights(targets))
        return Read::Unreadable;
    for (const auto &group : corrections)
        if (!std::all_of(group.begin(), group.end(), [](const RollingCorrection &window) { return window.valid(); }))
            return Read::Unreadable;
    settings = {DoseMode(mode), targets, names, corrections};
    return Read::Loaded;
}

bool PreferenceHelper::CheckedPreferences::putDoseRecord(const DoseSettings &settings)
{
    const DoseRecord record{2, uint8_t(settings.mode), settings.targets, settings.names, settings.corrections};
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
            if (store.readDoseRecord(observed) == Read::Loaded && observed == *previous)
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
    if (!open())
        return false;
    const ScaleIdentityRecord record{uint8_t(secondary ? 2 : 1), identity, secondary.value_or(scale::Identity{})};
    const size_t size = secondary ? sizeof(record) : sharedScaleSize;
    const bool saved = preferences.putBytes(scaleIdentityKey, &record, size) == size;
    close();
    return saved;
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
    if (!open())
        return false;
    const bool saved = preferences.putBytes(shotKey(slot).data(), bytes.data(), bytes.size()) == bytes.size();
    close();
    return saved;
}

PreferenceHelper::Read PreferenceHelper::reserveShotEpoch(uint32_t &epoch, uint32_t highestStoredEpoch, bool unreadableSlots)
{
    constexpr char key[] = "SHOT_EPOCH";
    constexpr char markerKey[] = "SHOT_EPOCH_SEEN";
    uint32_t saved = 0;
    uint32_t marker = 0;
    const auto status = preferences.readULong(key, saved);
    const auto seen = preferences.readULong(markerKey, marker);
    // If the counter disappears after use, do not start again at epoch one.
    if (status == Read::Unreadable || seen == Read::Unreadable || (seen == Read::Loaded && marker != 1) ||
        saved < highestStoredEpoch || saved == UINT32_MAX)
        return Read::Unreadable;
    if (!saved)
    {
        if (status == Read::Loaded || seen == Read::Loaded || unreadableSlots)
            return Read::Unreadable;
        if (uint32_t namespaceSeen = 0; preferences.readULong(shotNamespaceMarker, namespaceSeen) != Read::Missing)
            return Read::Unreadable;
        std::array<uint8_t, sizeof(uint64_t)> bytes{};
        if (preferences.readBytes(shotNamespaceKey, bytes.data(), bytes.size()) != Read::Missing)
            return Read::Unreadable;
    }
    if (preferences.putULong(key, saved + 1) != sizeof(saved))
        return Read::Unavailable;
    if (seen == Read::Missing && preferences.putULong(markerKey, 1) != sizeof(marker))
        return Read::Unavailable;
    epoch = saved + 1;
    return Read::Loaded;
}

PreferenceHelper::Read PreferenceHelper::loadHistoryNamespace(uint64_t &value, bool epochReserved)
{
    std::array<uint8_t, sizeof(uint64_t)> bytes{};
    const auto status = preferences.readBytes(shotNamespaceKey, bytes.data(), bytes.size());
    uint32_t marker = 0;
    const auto seen = preferences.readULong(shotNamespaceMarker, marker);
    if (status == Read::Unreadable || seen == Read::Unreadable || (seen == Read::Loaded && marker != 1))
        return Read::Unreadable;
    uint64_t candidate;
    if (status == Read::Missing)
    {
        // A missing value after publication is damage, not permission to relabel old records.
        if (seen == Read::Loaded)
            return Read::Unreadable;
        // Do not create evidence of a used ID space before its first reservation succeeds.
        if (!epochReserved)
            return Read::Unavailable;
        const uint64_t high = esp_random();
        candidate = (high << 32) | esp_random();
        auto *out = bytes.data();
        shots::put(out, candidate);
        if (!candidate || preferences.putBytes(shotNamespaceKey, bytes.data(), bytes.size()) != bytes.size())
            return Read::Unavailable;
    }
    else
    {
        const auto *in = bytes.data();
        candidate = shots::get<uint64_t>(in);
        if (!candidate)
            return Read::Unreadable;
    }
    if (seen == Read::Missing && preferences.putULong(shotNamespaceMarker, 1) != sizeof(marker))
        return Read::Unavailable;
    value = candidate;
    return Read::Loaded;
}

// The on-flash name of a key, or nullptr for PreferenceKey::INVALID.
const char *PreferenceHelper::toString(PreferenceKey key) const
{
    switch (key)
    {
    case PreferenceKey::TeaWaterMilliseconds:
        return "T_M";
    case PreferenceKey::PulsesPerLitreGroupOne:
        return "FM_PPL_1";
    case PreferenceKey::PulsesPerLitreGroupTwo:
        return "FM_PPL_2";
    case PreferenceKey::BootCount:
        return "BOOTS";
    case PreferenceKey::INVALID:
        break;
    }

    return nullptr;
}

bool PreferenceHelper::setULong(PreferenceKey key, uint32_t value)
{
    const char *name = toString(key);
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
        using diagnostics::Setting;
        constexpr Setting contexts[]{Setting::Tea, Setting::Backflush, Setting::CalibrationOne,
                                     Setting::CalibrationTwo, Setting::ShotBoot};
        diagnostics::journal.record(diagnostics::Code::SettingsWrite, uint8_t(contexts[unsigned(key) - 1]));
        appLog("NVS", "Write not confirmed: %s", name);
    }
    return saved;
}

PreferenceHelper::Read PreferenceHelper::readULong(PreferenceKey key, uint32_t &value)
{
    const char *name = toString(key);
    if (name == nullptr)
    {
        appLog("NVS", "Invalid read key");
        return Read::Unreadable;
    }

    return preferences.readULong(name, value);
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
