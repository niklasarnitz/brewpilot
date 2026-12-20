#include "storage/PreferenceHelper.h"

#include "Log.h"
#include <cstring>
#ifdef ESP_PLATFORM
#include <nvs.h>
#endif

// Keep the existing NVS record across OTA. BLE startup and the loop use independent handles.
network::Packet PreferenceHelper::readNetwork()
{
    Preferences store;
    network::Packet packet;
    if (store.begin("network", true))
    {
        packet.length = store.getBytes("config", packet.bytes, sizeof(packet.bytes));
        store.end();
    }
    return packet;
}

bool PreferenceHelper::writeNetwork(const network::Packet &packet)
{
    Preferences store;
    if (!store.begin("network", false))
        return false;
    const bool saved = store.putBytes("config", packet.bytes, packet.length) == packet.length;
    store.end();
    return saved;
}

namespace
{
// Version 1: four little-endian u32 targets in button order, including unset (zero) doses.
using DoseRecord = std::array<uint8_t, 1 + 4 * sizeof(uint32_t)>;

bool storeDoses(Preferences &store, const DoseValues &values)
{
    DoseRecord bytes{1};
    std::memcpy(bytes.data() + 1, values.data(), bytes.size() - 1);
    return store.putBytes("DOSES", bytes.data(), bytes.size()) == bytes.size();
}
} // namespace

bool PreferenceHelper::readDoses(DoseValues &values)
{
    const auto result = nvs_find_key(preferences._handle, "DOSES", nullptr);
    if (result == ESP_ERR_NVS_NOT_FOUND)
    {
        constexpr const char *keys[] = {"FM_P_L_S", "FM_P_L_D", "FM_P_R_S", "FM_P_R_D"};
        DoseValues legacy{};
        for (unsigned i = 0; i < legacy.size(); ++i)
        {
            const auto error = nvs_get_u32(preferences._handle, keys[i], &legacy[i]);
            if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND)
                return false;
        }
        values = legacy;
        // Never remove the OTA source. A failed migration can be retried at next boot.
        if (legacy != DoseValues{} && !storeDoses(preferences, legacy))
            appLog("NVS", "Dose migration deferred");
        return true;
    }
    DoseRecord bytes{};
    if (result != ESP_OK || preferences.getBytes("DOSES", bytes.data(), bytes.size()) != bytes.size() || bytes[0] != 1)
        return false;
    std::memcpy(values.data(), bytes.data() + 1, bytes.size() - 1);
    return true;
}

bool PreferenceHelper::writeDoses(const DoseValues &values)
{
    if (!open())
        return false;
    const bool saved = storeDoses(preferences, values);
    close();
    return saved;
}

bool PreferenceHelper::scaleMissing() const
{
    return nvs_find_key(preferences._handle, "SCALE", nullptr) == ESP_ERR_NVS_NOT_FOUND;
}

bool PreferenceHelper::readScale(scale::Request &settings)
{
    return preferences.getBytes("SCALE", settings.data(), settings.size()) == settings.size();
}

bool PreferenceHelper::writeScale(const scale::Request &settings)
{
    if (!open())
        return false;
    const bool saved = preferences.putBytes("SCALE", settings.data(), settings.size()) == settings.size();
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
} // namespace

bool PreferenceHelper::readShot(unsigned slot, shots::Bytes &bytes)
{
    return preferences.getBytes(shotKey(slot).data(), bytes.data(), bytes.size()) == bytes.size();
}

bool PreferenceHelper::writeShot(unsigned slot, const shots::Bytes &bytes)
{
    if (!open())
        return false;
    const bool saved = preferences.putBytes(shotKey(slot).data(), bytes.data(), bytes.size()) == bytes.size();
    close();
    return saved;
}

// The on-flash name of a key, or nullptr for PreferenceKey::INVALID.
const char *PreferenceHelper::toString(PreferenceKey key) const
{
    switch (key)
    {
    case PreferenceKey::TeaWaterMilliseconds:
        return "T_M";
    case PreferenceKey::BackflushCycles:
        return "BF_CYCLES";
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

    if (!open())
        return false;
    bool saved = preferences.putULong(name, value) == sizeof(uint32_t);
    close();
    if (!saved)
        appLog("NVS", "Write failed; previous setting retained");
    return saved;
}

uint32_t PreferenceHelper::getULong(PreferenceKey key, uint32_t defaultValue)
{
    const char *name = toString(key);
    if (name == nullptr)
    {
        appLog("NVS", "Invalid read key");
        return defaultValue;
    }

    return preferences.getULong(name, defaultValue);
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
