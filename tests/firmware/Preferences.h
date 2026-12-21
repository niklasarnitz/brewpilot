#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>

// The external NVS boundary only: application helpers remain real in tests.
inline std::map<std::string, uint32_t, std::less<>> testStorage;
inline std::string testScaleBytes;
// Every other byte record, such as the shot slots SHOT00 to SHOT19.
inline std::map<std::string, std::string> testBlobs;
inline std::string testNetworkBytes;
inline bool testFailOpen = false;
inline bool testFailWrite = false;
inline std::string testFailReadKey;
inline unsigned testBlobWrites = 0;

// Interrupt a Preferences put before NVS publishes its replacement or after
// publication but before the application can acknowledge it. Only flash survives.
enum class PowerCut { None, BeforeCommit, AfterCommit };
inline PowerCut testPowerCut = PowerCut::None;
template <typename Write> void commitToFlash(Write write)
{
    const auto cut = testPowerCut;
    testPowerCut = PowerCut::None;
    if (cut == PowerCut::BeforeCommit)
        throw cut;
    write();
    if (cut == PowerCut::AfterCommit)
        throw cut;
}

inline uint32_t testStoredDose(unsigned index)
{
    const auto &bytes = testBlobs.at("DOSES");
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= uint32_t(uint8_t(bytes.at(1 + 4 * index + i))) << (8 * i);
    return value;
}

inline constexpr int ESP_ERR_NVS_NOT_FOUND = 1;
inline int nvs_find_key(unsigned handle, const char *key, void *)
{
    if (!handle || testFailReadKey == key)
        return -1;
    const bool exists = handle == 2 ? std::string(key) == "config" && !testNetworkBytes.empty() : testStorage.count(key);
    return exists ? 0 : ESP_ERR_NVS_NOT_FOUND;
}

inline int nvs_get_u32(unsigned handle, const char *key, uint32_t *out)
{
    const auto result = nvs_find_key(handle, key, nullptr);
    if (result == 0)
    {
        if (handle == 2 || testBlobs.count(key) || (std::string(key) == "SCALE" && !testScaleBytes.empty()))
            return -1; // NVS type mismatch.
        *out = testStorage.at(key);
    }
    return result;
}

class Preferences
{
protected:
    unsigned _handle = 0;

private:
    bool network = false;
    bool readOnly = true;

public:
    bool begin(const char *name, bool readOnlyMode)
    {
        network = std::string(name) == "network";
        _handle = testFailOpen ? 0 : network ? 2 : std::string(name) == "brewpilot";
        readOnly = readOnlyMode;
        return _handle;
    }
    void end() { _handle = false; }
    size_t getBytes(const char *key, void *data, size_t size) const
    {
        if (nvs_find_key(_handle, key, nullptr) != 0)
            return 0;
        const auto blob = testBlobs.find(key);
        const auto *bytes = network ? &testNetworkBytes : std::string(key) == "SCALE" ? &testScaleBytes :
                            blob != testBlobs.end() ? &blob->second : nullptr;
        if (!bytes || bytes->size() > size)
            return 0;
        std::memcpy(data, bytes->data(), bytes->size());
        return bytes->size();
    }
    size_t putBytes(const char *key, const void *data, size_t size)
    {
        if (network)
        {
            if (!_handle || readOnly || testFailWrite || std::string(key) != "config")
                return 0;
            commitToFlash([&] { testNetworkBytes.assign(static_cast<const char *>(data), size); });
            return size;
        }
        ++testBlobWrites;
        if (!_handle || readOnly || testFailWrite)
            return 0;
        commitToFlash([&] {
            testStorage[key] = size;
            (std::string(key) == "SCALE" ? testScaleBytes : testBlobs[key]).assign(static_cast<const char *>(data), size);
        });
        return size;
    }
    size_t putULong(const char *key, uint32_t value) const
    {
        if (!_handle || readOnly || testFailWrite)
            return 0;
        commitToFlash([&] {
            testStorage[key] = value;
            testBlobs.erase(key);
        });
        return sizeof(uint32_t);
    }
};
