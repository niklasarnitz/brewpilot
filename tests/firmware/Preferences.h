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

inline uint32_t testStoredDose(unsigned index)
{
    const auto &bytes = testBlobs.at("DOSES");
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= uint32_t(uint8_t(bytes.at(1 + 4 * index + i))) << (8 * i);
    return value;
}

inline constexpr int ESP_ERR_NVS_NOT_FOUND = 1;
inline int nvs_find_key(bool handle, const char *key, void *)
{
    if (!handle || testFailReadKey == key)
        return -1;
    return testStorage.count(key) ? 0 : ESP_ERR_NVS_NOT_FOUND;
}

inline int nvs_get_u32(bool handle, const char *key, uint32_t *out)
{
    const auto result = nvs_find_key(handle, key, nullptr);
    if (result == 0)
        *out = testStorage.at(key);
    return result;
}

class Preferences
{
protected:
    bool _handle = false;

private:
    bool network = false;
    bool readOnly = true;

public:
    bool begin(const char *name, bool readOnlyMode)
    {
        network = std::string(name) == "network";
        _handle = !testFailOpen && (network || std::string(name) == "brewpilot");
        readOnly = readOnlyMode;
        return _handle;
    }
    void end() { _handle = false; }
    size_t getBytes(const char *key, void *data, size_t size) const
    {
        const auto &bytes = network ? testNetworkBytes : std::string(key) == "SCALE" ? testScaleBytes : testBlobs[key];
        if (!_handle || testFailReadKey == key || (network ? std::string(key) != "config" : !testStorage.count(key)) || bytes.size() > size)
            return 0;
        std::memcpy(data, bytes.data(), bytes.size());
        return bytes.size();
    }
    size_t putBytes(const char *key, const void *data, size_t size)
    {
        if (network)
        {
            if (!_handle || readOnly || testFailWrite || std::string(key) != "config")
                return 0;
            testNetworkBytes.assign(static_cast<const char *>(data), size);
            return size;
        }
        ++testBlobWrites;
        if (!putULong(key, size))
            return 0;
        (std::string(key) == "SCALE" ? testScaleBytes : testBlobs[key]).assign(static_cast<const char *>(data), size);
        return size;
    }
    uint32_t getULong(const char *key, uint32_t fallback) const
    {
        return _handle && testStorage.count(key) ? testStorage.at(key) : fallback;
    }
    size_t putULong(const char *key, uint32_t value) const
    {
        if (!_handle || readOnly || testFailWrite)
            return 0;
        testStorage[key] = value;
        return sizeof(uint32_t);
    }
};
