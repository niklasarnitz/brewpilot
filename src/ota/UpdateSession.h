#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

// One firmware update, from admission to restart. The caller serialises every call.
namespace ota
{
using AttachTrust = int (*)(void *); // ESP-IDF certificate-bundle attach callback (esp_err_t).

enum class Phase : uint8_t
{
    Idle,
    Waiting,   // Requested; the loop has not yet checked that the machine is settled.
    Receiving, // Firmware update mode: only the boiler safety fill may run.
    Restarting,
};

enum class Result : uint8_t
{
    None,
    Busy, // The machine was not settled: boiler not confirmed full, pump, drink, tea, programming…
    BadRequest,
    TooLarge,
    Timeout,
    Disconnected,
    Aborted,
    FlashError,
    WrongImage, // Built for another machine or PCB revision.
    Installed = 10, // 9 was ChecksumMismatch in protocol 1.
    BadSignature,   // The image is not signed by the BrewPilot firmware key; nothing was selected for boot.
};

struct Progress
{
    Phase phase;
    Result result;
    uint32_t received;
    uint32_t size;
    bool direct; // True only for a non-idle direct session.
    uint32_t progressedAt = 0; // Admission or the last completed flash write.
};

// Outside the range of BLE connection handles.
constexpr uint32_t downloadOwner = 0x10000;

// Writes the image; FirmwareUpdate.cpp backs it with the Arduino Update library.
class Flash
{
public:
    virtual bool begin(uint32_t size) = 0;
    virtual bool write(const uint8_t *data, size_t size) = 0;
    // Selects the image for the next boot. Never selects a failed image.
    virtual bool finish() = 0;
    virtual void abort() = 0;

protected:
    ~Flash() = default;
};

// Checks that the image was signed by the firmware key: ECDSA P-256 over the SHA-256 of the whole image.
// Signature.cpp backs it with mbedTLS; tests substitute their own.
class Verifier
{
public:
    static constexpr size_t signatureSize = 64; // r, then s, 32 bytes each, big-endian.

    virtual void begin() = 0;                                // A new image starts.
    virtual void update(const uint8_t *data, size_t size) = 0; // The next bytes of the image, in order.
    // The image is complete. True only for a valid signature over everything passed to update().
    virtual bool verify(const uint8_t (&signature)[signatureSize]) = 0;

protected:
    ~Verifier() = default;
};

constexpr uint8_t enterCommand = 3; // [3][u32 size][64 byte signature]. 1 was the unsigned request.
constexpr uint8_t abortCommand = 2; // [2]
constexpr size_t enterSize = 1 + 4 + Verifier::signatureSize;
constexpr size_t offsetSize = 4;    // Data writes: [u32 offset][payload]
constexpr size_t maxPayload = 508;  // 512-byte attribute minus the offset.
// ESP-IDF places .rodata_custom_desc right after its 256-byte app description, so every BrewPilot image
// carries its target field at this offset. Keep place and size: older firmware reads them.
constexpr uint32_t targetOffset = 0x120;
constexpr size_t targetSize = 64;
constexpr uint32_t stallTimeoutMs = 30000;
constexpr uint32_t downloadTimeoutMs = 5 * 60 * 1000;
constexpr uint32_t restartDelayMs = 1000;
constexpr uint32_t downloadRestartDelayMs = 10000;
constexpr uint32_t progressStep = 4096;

// [version 1][phase][result][0][u32 received][u32 size], little-endian.
using Status = std::array<uint8_t, 12>;

// Loop only. Confirmation writes OTA metadata, so wait for an idle machine as well as working BLE.
// A failed check leaves rollback armed and blocks new updates until reset.
// An image confirmed on an earlier start (proven) only needs the idle machine.
class Probation
{
public:
    template <typename Confirm> bool poll(bool settled, bool proven, bool reachable, uint32_t uptime, Confirm confirm)
    {
        if (!checked && settled && (proven || (reachable && uptime >= 30000)))
        {
            checked = true;
            confirmed = confirm();
        }
        return confirmed;
    }

private:
    bool checked = false;
    bool confirmed = false;
};

class Session
{
public:
    // target is this firmware's own field; only an image with the same 64 bytes at targetOffset is installed.
    Session(Flash &flash, Verifier &verifier, const char (&target)[targetSize], uint32_t capacity)
        : flash(flash), verifier(verifier), target(target), capacity(capacity) {}

    // Each mutating call returns true when the app should be sent the new status.

    bool control(const uint8_t *data, size_t length, uint16_t connection)
    {
        if (length == 1 && data[0] == abortCommand)
        {
            if (phase == Phase::Idle || phase == Phase::Restarting || connection != owner)
                return false;
            return stop(Result::Aborted);
        }
        if (phase != Phase::Idle)
            return false; // One update at a time; nobody else can take it over.
        if (length != enterSize || data[0] != enterCommand)
            return report(Result::BadRequest);
        const auto size = le32(data + 1);
        const auto error = sizeError(size);
        if (error != Result::None)
            return report(error);
        request(size, data + 5, connection);
        return true;
    }

    Result sizeError(uint32_t requested) const
    {
        if (requested < targetOffset + targetSize)
            return Result::BadRequest;
        return requested > capacity ? Result::TooLarge : Result::None;
    }

    // The worker holds an exclusive reservation and already checked the size.
    void requestDownload(uint32_t size, const uint8_t *signedImage, uint32_t startedAt, uint32_t now)
    {
        downloadStartedAt = startedAt;
        lastProgress = now;
        request(size, signedImage, downloadOwner);
    }

    template <typename Clock> bool data(const uint8_t *data, size_t length, uint16_t connection, Clock now)
    {
        if (phase != Phase::Receiving || connection != owner || length <= offsetSize)
            return false;
        const size_t payload = length - offsetSize;
        if (le32(data) != received || payload > maxPayload || payload > size - received)
            return true; // Ignored; the status tells the app which offset comes next.
        return append(data + offsetSize, payload, now);
    }

    // The adapter checks ownership and the remaining size under the session lock.
    template <typename Clock> bool append(const uint8_t *chunk, size_t length, Clock now)
    {
        const auto writingAt = now();
        if (downloadExpired(writingAt) || (isDownload() && stalled(writingAt)))
            return stop(Result::Timeout);
        // Refuse a wrong image as soon as its target field is complete, before writing more of it.
        capture(chunk, length);
        if (received + length >= targetOffset + targetSize && std::memcmp(seen, target, targetSize) != 0)
            return stop(Result::WrongImage);
        if (!flash.write(chunk, length))
            return stop(Result::FlashError);
        verifier.update(chunk, length);
        const uint32_t before = received;
        received += length;
        lastProgress = now();
        if (received < size)
            return received / progressStep != before / progressStep;
        // Only a signed image may be selected for boot, so this comes before flash.finish().
        if (!verifier.verify(signature))
            return stop(Result::BadSignature);
        if (downloadExpired(now()))
            return stop(Result::Timeout);
        if (!flash.finish())
            return stop(Result::FlashError);
        phase = Phase::Restarting;
        result = Result::Installed;
        // Verification and boot selection can themselves take longer than the notification grace.
        restartAt = now() + (isDownload() ? downloadRestartDelayMs : restartDelayMs);
        return true;
    }

    bool disconnected(uint16_t connection)
    {
        if ((phase != Phase::Waiting && phase != Phase::Receiving) || connection != owner)
            return false;
        return stop(Result::Disconnected);
    }

    // Called by the loop before the state handlers; settled means nothing runs and the boiler is full.
    bool poll(bool settled, uint32_t now)
    {
        if ((phase == Phase::Waiting || phase == Phase::Receiving) && downloadExpired(now))
            return stop(Result::Timeout);
        if (phase == Phase::Waiting)
        {
            if (isDownload() && now - lastProgress >= stallTimeoutMs)
                return stop(Result::Timeout);
            if (!settled)
                return stop(Result::Busy);
            if (!flash.begin(size))
                return stop(Result::FlashError);
            verifier.begin();
            phase = Phase::Receiving;
            lastProgress = now;
            std::memset(seen, 0, sizeof(seen));
            return true;
        }
        // Signed, so a loop timestamp taken just before the latest write never reads as a stall.
        if (phase != Phase::Receiving || !stalled(now))
            return false;
        return stop(Result::Timeout);
    }

    bool active() const { return phase == Phase::Receiving || phase == Phase::Restarting; }
    bool isDownload() const { return owner == downloadOwner; }
    bool restartDue(uint32_t now) const { return phase == Phase::Restarting && int32_t(now - restartAt) >= 0; }
    Progress progress() const { return {phase, result, received, size, phase != Phase::Idle && isDownload(), lastProgress}; }

    Result finishDownload(Result outcome)
    {
        if (phase == Phase::Waiting || phase == Phase::Receiving)
            stop(outcome);
        if (phase == Phase::Restarting)
            return result;
        const auto terminal = result;
        result = Result::None;
        owner = 0;
        size = received = 0;
        return terminal;
    }

    Status status() const
    {
        Status bytes{1, uint8_t(phase), uint8_t(result), 0};
        for (unsigned i = 0; i < 4; ++i)
        {
            bytes[4 + i] = uint8_t(received >> (8 * i));
            bytes[8 + i] = uint8_t(size >> (8 * i));
        }
        return bytes;
    }

private:
    void request(uint32_t requested, const uint8_t *signedImage, uint32_t source)
    {
        std::memcpy(signature, signedImage, sizeof(signature));
        size = requested;
        received = 0;
        owner = source;
        phase = Phase::Waiting;
        result = Result::None;
    }

    bool stalled(uint32_t now) const { return int32_t(now - lastProgress) > int32_t(stallTimeoutMs); }
    bool downloadExpired(uint32_t now) const { return isDownload() && now - downloadStartedAt >= downloadTimeoutMs; }

    static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

    bool report(Result outcome)
    {
        result = outcome;
        return true;
    }

    bool stop(Result outcome)
    {
        if (phase == Phase::Receiving)
            flash.abort();
        phase = Phase::Idle;
        return report(outcome);
    }

    // Copies the part of this write that falls into the target field.
    void capture(const uint8_t *chunk, size_t length)
    {
        const uint32_t from = std::max(received, targetOffset);
        const uint32_t to = std::min<uint32_t>(received + length, targetOffset + targetSize);
        if (from < to)
            std::memcpy(seen + (from - targetOffset), chunk + (from - received), to - from);
    }

    Flash &flash;
    Verifier &verifier;
    const char (&target)[targetSize];
    uint32_t capacity;

    Phase phase = Phase::Idle;
    Result result = Result::None;
    uint32_t owner = 0;
    uint32_t size = 0;
    uint32_t received = 0;
    uint32_t lastProgress = 0;
    uint32_t downloadStartedAt = 0;
    uint32_t restartAt = 0;
    uint8_t signature[Verifier::signatureSize]{};
    uint8_t seen[targetSize]{};
};
} // namespace ota
