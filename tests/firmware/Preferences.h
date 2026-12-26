#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>

// The external NVS boundary only: application helpers remain real in tests.
inline std::map<std::string, uint32_t, std::less<>> testStorage;
// Every other byte record, such as the shot slots SHOT00 to SHOT19.
inline std::map<std::string, std::string> testBlobs;
inline std::string testNetworkBytes;
inline bool testNetworkNamespace = false;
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
enum nvs_open_mode_t { NVS_READONLY, NVS_READWRITE };
inline int nvs_open(const char *name, nvs_open_mode_t mode, unsigned *handle)
{
    if (testFailOpen)
        return -1;
    const auto ns = std::string_view(name);
    const bool network = ns == "network";
    if (!network && ns != "brewpilot")
        return -1;
    if (network && mode == NVS_READONLY && !testNetworkNamespace && testNetworkBytes.empty())
        return ESP_ERR_NVS_NOT_FOUND;
    if (network && mode == NVS_READWRITE)
        testNetworkNamespace = true;
    *handle = ++testNextNvsHandle;
    testNvsHandles.emplace(*handle, network);
    return 0;
}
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
        if (testNvsHandles.at(handle) || testBlobs.count(key))
            return ESP_ERR_NVS_TYPE_MISMATCH;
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
    const auto *bytes = testNvsHandles.at(handle) ? &testNetworkBytes : blob == testBlobs.end() ? nullptr : &blob->second;
    if (!bytes)
        return ESP_ERR_NVS_TYPE_MISMATCH;
    if (*size < bytes->size())
        return ESP_ERR_NVS_INVALID_LENGTH;
    *size = bytes->size();
    std::memcpy(out, bytes->data(), *size);
    return 0;
}

class Preferences
{
protected:
    unsigned _handle = 0;
    bool _started = false;
    bool _readOnly = true;

private:
    bool network = false;

public:
    Preferences() = default;
    Preferences(const Preferences &) = delete;
    Preferences &operator=(const Preferences &) = delete;
    ~Preferences() { end(); }
    bool begin(const char *name, bool readOnlyMode)
    {
        if (_started || nvs_open(name, readOnlyMode ? NVS_READONLY : NVS_READWRITE, &_handle) != 0)
            return false;
        network = testNvsHandles.at(_handle);
        _started = true;
        _readOnly = readOnlyMode;
        return true;
    }
    void end()
    {
        if (_started)
            testNvsHandles.erase(_handle);
        _started = false; // Arduino retains the numeric handle, but NVS has closed it.
    }
    size_t getBytes(const char *key, void *data, size_t size) const
    {
        return _started && nvs_get_blob(_handle, key, data, &size) == 0 ? size : 0;
    }
    size_t putBytes(const char *key, const void *data, size_t size)
    {
        if (network)
        {
            if (!_started || _readOnly || testFailWrite || testFailWriteKey == key || std::string(key) != "config")
                return 0;
            return commitToFlash(key, [data, size] { testNetworkBytes.assign(static_cast<const char *>(data), size); }) ? size : 0;
        }
        ++testBlobWrites;
        if (!_started || _readOnly || testFailWrite || testFailWriteKey == key)
            return 0;
        return commitToFlash(key, [key, data, size] {
            testStorage[key] = size;
            testBlobs[key].assign(static_cast<const char *>(data), size);
        }) ? size : 0;
    }
    bool remove(const char *key) const
    {
        if (!_started || _readOnly || testFailWrite || testFailWriteKey == key)
            return false;
        if (network && std::string(key) == "config")
            return commitToFlash(key, [] { testNetworkBytes.clear(); });
        if (!testStorage.count(key))
            return false;
        return commitToFlash(key, [key] {
            testStorage.erase(key);
            testBlobs.erase(key);
        });
    }
    size_t putULong(const char *key, uint32_t value) const
    {
        if (!_started || _readOnly || testFailWrite || testFailWriteKey == key)
            return 0;
        return commitToFlash(key, [key, value] {
            testStorage[key] = value;
            testBlobs.erase(key);
        }) ? sizeof(uint32_t) : 0;
    }
};
