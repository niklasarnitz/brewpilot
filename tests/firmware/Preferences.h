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

class Preferences
{
    bool opened = false;
    bool network = false;
    bool readOnly = true;

public:
    bool begin(const char *name, bool readOnlyMode)
    {
        network = std::string(name) == "network";
        opened = !testFailOpen && (network || std::string(name) == "brewpilot");
        readOnly = readOnlyMode;
        return opened;
    }
    void end() { opened = false; }
    size_t getBytes(const char *key, void *data, size_t size) const
    {
        const auto &bytes = network ? testNetworkBytes : std::string(key) == "SCALE" ? testScaleBytes : testBlobs[key];
        if (!opened || (network ? std::string(key) != "config" : !testStorage.count(key)) || bytes.size() > size)
            return 0;
        std::memcpy(data, bytes.data(), bytes.size());
        return bytes.size();
    }
    size_t putBytes(const char *key, const void *data, size_t size)
    {
        if (network)
        {
            if (!opened || readOnly || testFailWrite || std::string(key) != "config")
                return 0;
            testNetworkBytes.assign(static_cast<const char *>(data), size);
            return size;
        }
        if (!putULong(key, size))
            return 0;
        (std::string(key) == "SCALE" ? testScaleBytes : testBlobs[key]).assign(static_cast<const char *>(data), size);
        return size;
    }
    uint32_t getULong(const char *key, uint32_t fallback) const
    {
        return opened && testStorage.count(key) ? testStorage.at(key) : fallback;
    }
    size_t putULong(const char *key, uint32_t value) const
    {
        if (!opened || readOnly || testFailWrite)
            return 0;
        testStorage[key] = value;
        return sizeof(uint32_t);
    }
};
