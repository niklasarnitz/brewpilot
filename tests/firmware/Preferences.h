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
inline std::string testFailWriteKey;
inline std::string testFailAckKey;
inline std::string testFailReadKey;
inline std::string testMissingBlobKey;
inline unsigned testBlobWrites = 0;
inline std::map<unsigned, bool> testNvsHandles; // True for the network namespace.
inline unsigned testNextNvsHandle = 0;

// Interrupt a Preferences put before NVS publishes its replacement or after
// publication but before the application can acknowledge it. Only flash survives.
enum class PowerCut { None, BeforeCommit, AfterCommit };
inline PowerCut testPowerCut = PowerCut::None;
inline std::string testPowerCutKey;
inline void (*testBeforeFlashCommit)(const char *key) = nullptr;
template <typename Write> bool commitToFlash(const char *key, Write write)
{
    if (testBeforeFlashCommit)
        testBeforeFlashCommit(key);
    const auto cut = testPowerCutKey.empty() || testPowerCutKey == key ? testPowerCut : PowerCut::None;
    if (cut != PowerCut::None)
        testPowerCut = PowerCut::None;
    if (cut == PowerCut::BeforeCommit)
        throw cut;
    write();
    if (cut == PowerCut::AfterCommit)
        throw cut;
    return testFailAckKey != key; // A durable value does not guarantee a successful return.
}

inline uint32_t testStoredDose(unsigned index)
{
    const auto &bytes = testBlobs.at("DOSE_CFG");
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= uint32_t(uint8_t(bytes.at(8 + 4 * index + i))) << (8 * i);
    return value;
}

inline constexpr int ESP_ERR_NVS_NOT_FOUND = 1;
inline constexpr int ESP_ERR_NVS_TYPE_MISMATCH = 2;
inline constexpr int ESP_ERR_NVS_INVALID_LENGTH = 3;
inline int testBlobReadError = -1;
inline int nvs_find_key(unsigned handle, const char *key, void *)
{
    const auto ns = testNvsHandles.find(handle);
    if (ns == testNvsHandles.end() || testFailReadKey == key)
        return -1;
    const bool exists = ns->second ? std::string(key) == "config" && !testNetworkBytes.empty() : testStorage.count(key);
    return exists ? 0 : ESP_ERR_NVS_NOT_FOUND;
}

inline int nvs_get_u32(unsigned handle, const char *key, uint32_t *out)
{
    const auto result = nvs_find_key(handle, key, nullptr);
    if (result == 0)
    {
        if (testNvsHandles.at(handle) || testBlobs.count(key) || (std::string(key) == "SCALE" && !testScaleBytes.empty()))
            return -1; // NVS type mismatch.
        *out = testStorage.at(key);
    }
    return result;
}

inline int nvs_get_blob(unsigned handle, const char *key, void *out, size_t *size)
{
    if (testMissingBlobKey == key)
        return ESP_ERR_NVS_NOT_FOUND;
    if (testFailReadKey == key)
        return testBlobReadError;
    const auto result = nvs_find_key(handle, key, nullptr);
    if (result != 0)
        return result;
    const auto blob = testBlobs.find(key);
    if (blob == testBlobs.end())
        return ESP_ERR_NVS_TYPE_MISMATCH;
    if (*size < blob->second.size())
        return ESP_ERR_NVS_INVALID_LENGTH;
    *size = blob->second.size();
    std::memcpy(out, blob->second.data(), *size);
    return 0;
}

class Preferences
{
protected:
    unsigned _handle = 0;

private:
    bool started = false;
    bool network = false;
    bool readOnly = true;

public:
    Preferences() = default;
    Preferences(const Preferences &) = delete;
    Preferences &operator=(const Preferences &) = delete;
    ~Preferences() { end(); }
    bool begin(const char *name, bool readOnlyMode)
    {
        if (started || testFailOpen)
            return false;
        network = std::string(name) == "network";
        if (!network && std::string(name) != "brewpilot")
            return false;
        _handle = ++testNextNvsHandle;
        testNvsHandles.emplace(_handle, network);
        started = true;
        readOnly = readOnlyMode;
        return true;
    }
    void end()
    {
        if (started)
            testNvsHandles.erase(_handle);
        started = false; // Arduino retains the numeric handle, but NVS has closed it.
    }
    size_t getBytes(const char *key, void *data, size_t size) const
    {
        if (!started || nvs_find_key(_handle, key, nullptr) != 0)
            return 0;
        const std::string *bytes = nullptr;
        if (network)
            bytes = &testNetworkBytes;
        else if (std::string(key) == "SCALE")
            bytes = &testScaleBytes;
        else if (const auto blob = testBlobs.find(key); blob != testBlobs.end())
            bytes = &blob->second;
        if (!bytes || bytes->size() > size)
            return 0;
        std::memcpy(data, bytes->data(), bytes->size());
        return bytes->size();
    }
    size_t putBytes(const char *key, const void *data, size_t size)
    {
        if (network)
        {
            if (!started || readOnly || testFailWrite || testFailWriteKey == key || std::string(key) != "config")
                return 0;
            return commitToFlash(key, [data, size] { testNetworkBytes.assign(static_cast<const char *>(data), size); }) ? size : 0;
        }
        ++testBlobWrites;
        if (!started || readOnly || testFailWrite || testFailWriteKey == key)
            return 0;
        return commitToFlash(key, [key, data, size] {
            testStorage[key] = size;
            (std::string(key) == "SCALE" ? testScaleBytes : testBlobs[key]).assign(static_cast<const char *>(data), size);
        }) ? size : 0;
    }
    size_t putULong(const char *key, uint32_t value) const
    {
        if (!started || readOnly || testFailWrite || testFailWriteKey == key)
            return 0;
        return commitToFlash(key, [key, value] {
            testStorage[key] = value;
            testBlobs.erase(key);
        }) ? sizeof(uint32_t) : 0;
    }
};
