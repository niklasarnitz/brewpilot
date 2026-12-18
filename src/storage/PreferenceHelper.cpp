#include "storage/PreferenceHelper.h"

#include "Log.h"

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
    case PreferenceKey::FlowMeterPulsesLeftSingleEspresso:
        return "FM_P_L_S";
    case PreferenceKey::FlowMeterPulsesRightSingleEspresso:
        return "FM_P_R_S";
    case PreferenceKey::FlowMeterPulsesLeftDoubleEspresso:
        return "FM_P_L_D";
    case PreferenceKey::FlowMeterPulsesRightDoubleEspresso:
        return "FM_P_R_D";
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
