#include "Scenarios.h"
#include "StateMachineFixture.h"
#include "ble/FirmwareUpdateSession.h"
#include <string>
#include <string_view>
#include <vector>

namespace
{
using ota::Phase;
using ota::Result;

struct FakeFlash final : ota::Flash
{
    bool began = false, aborted = false, finished = false, failWrite = false, failBegin = false;
    Result finishResult = Result::Installed;
    uint32_t size = 0;
    uint8_t md5[16]{};
    std::string written;

    bool begin(uint32_t requested, const uint8_t (&expected)[16]) override
    {
        began = true;
        size = requested;
        if (failBegin)
            return false;
        std::memcpy(md5, expected, sizeof(md5));
        return true;
    }

    bool write(const uint8_t *data, size_t length) override
    {
        if (failWrite)
            return false;
        written.append(reinterpret_cast<const char *>(data), length);
        return true;
    }

    Result finish() override
    {
        finished = true;
        return finishResult;
    }

    void abort() override { aborted = true; }
};

constexpr char target[ota::targetSize] = "BrewPilot image: machine=test pcb=0.3";
constexpr uint16_t phone = 7, stranger = 9;
constexpr uint32_t capacity = 16384;
constexpr uint32_t imageSize = 0x400;

// An image of `size` bytes with `field` as its target field at the fixed offset.
std::string image(const char *field = target, uint32_t size = imageSize)
{
    std::string bytes(size, 'x');
    bytes[0] = '\xe9';
    std::string padded(ota::targetSize, '\0');
    padded.replace(0, std::strlen(field), field);
    bytes.replace(ota::targetOffset, ota::targetSize, padded);
    return bytes;
}

std::vector<uint8_t> enter(uint32_t size)
{
    std::vector<uint8_t> bytes{ota::enterCommand, uint8_t(size), uint8_t(size >> 8), uint8_t(size >> 16),
                               uint8_t(size >> 24)};
    for (uint8_t i = 0; i < 16; ++i)
        bytes.push_back(uint8_t(0xa0 + i));
    return bytes;
}

struct Update
{
    FakeFlash flash;
    ota::Session session{flash, target, capacity};

    bool control(std::vector<uint8_t> bytes, uint16_t connection = phone)
    {
        return session.control(bytes.data(), bytes.size(), connection);
    }

    bool send(uint32_t offset, std::string_view payload, uint32_t now = 0, uint16_t connection = phone)
    {
        std::vector<uint8_t> bytes{uint8_t(offset), uint8_t(offset >> 8), uint8_t(offset >> 16), uint8_t(offset >> 24)};
        bytes.insert(bytes.end(), payload.begin(), payload.end());
        return session.data(bytes.data(), bytes.size(), connection, now);
    }

    // Sends the image in pieces of `chunk` bytes, so the target field spans several writes.
    void sendAll(std::string_view bytes, size_t chunk = 7, uint32_t now = 0)
    {
        for (size_t offset = 0; offset < bytes.size() && session.active(); offset += chunk)
            send(uint32_t(offset), bytes.substr(offset, chunk), now);
    }

    void start(uint32_t size = imageSize, uint32_t now = 0)
    {
        control(enter(size));
        session.poll(true, now);
        require(phase() == Phase::Receiving && session.active(), "a settled machine enters update mode");
    }

    Phase phase() const { return Phase(session.status()[1]); }
    Result result() const { return Result(session.status()[2]); }
    uint32_t received() const
    {
        const auto s = session.status();
        return s[4] | s[5] << 8 | s[6] << 16 | uint32_t(s[7]) << 24;
    }
};
} // namespace

void firmwareUpdateEntry()
{
    Update update;
    require(!update.send(0, "data") && update.flash.written.empty(), "data before an accepted request is ignored");

    require(update.control(enter(1000)) && update.phase() == Phase::Waiting && !update.session.active(),
            "a request waits for the loop and does not enter update mode yet");
    require(!update.control(enter(2000), stranger) && update.received() == 0,
            "a second request cannot replace a pending one");
    require(update.session.poll(false, 0) && update.phase() == Phase::Idle && update.result() == Result::Busy &&
                !update.flash.began && !update.session.active(),
            "an unsettled machine refuses the update before touching flash");

    update.control(enter(1000));
    update.session.poll(true, 0);
    require(update.session.active() && update.flash.began && update.flash.size == 1000 &&
                update.flash.md5[0] == 0xa0 && update.flash.md5[15] == 0xaf,
            "a settled machine starts flashing with the requested size and MD5");
    require(update.session.status() == ota::Status{1, uint8_t(Phase::Receiving), 0, 0, 0, 0, 0, 0, 0xe8, 3, 0, 0},
            "status layout: version, phase, result, reserved, received, size");

    Update idle;
    require(!idle.control({ota::abortCommand}) && !idle.session.poll(true, 999999) && !idle.session.restartDue(999999),
            "without an update, abort, the stall check and the restart do nothing");
    idle.flash.failBegin = true;
    idle.control(enter(1000));
    require(idle.session.poll(true, 0) && idle.result() == Result::FlashError && !idle.session.active(),
            "a slot that cannot be prepared ends the request");

    Update malformed;
    auto wrongCommand = enter(1000);
    wrongCommand[0] = 3;
    require(malformed.control(wrongCommand) && malformed.result() == Result::BadRequest,
            "an unknown command of the right length is refused");
    require(malformed.control({3}) && malformed.result() == Result::BadRequest, "an unknown one-byte command is refused");
    auto shortRequest = enter(1000);
    shortRequest.pop_back();
    require(malformed.control(shortRequest) && malformed.result() == Result::BadRequest, "a short request is refused");
    require(malformed.control(enter(ota::targetOffset + ota::targetSize - 1)) &&
                malformed.result() == Result::BadRequest,
            "an image too small to hold the target field is refused");
    require(malformed.control(enter(capacity + 1)) && malformed.result() == Result::TooLarge &&
                malformed.phase() == Phase::Idle && !malformed.flash.began,
            "an image larger than the update slot is refused");
}

void firmwareUpdateTransfer()
{
    Update update;
    const std::string firmware = image();
    const std::string_view bytes = firmware;
    update.start();

    update.send(0, bytes.substr(0, 10));
    require(update.send(11, bytes.substr(11, 5)) && update.received() == 10 && update.flash.written.size() == 10,
            "a write at the wrong offset is ignored and the status names the expected offset");
    require(!update.send(10, bytes.substr(10, 5), 0, stranger) && update.received() == 10,
            "another connection cannot send data");
    require(update.send(10, std::string(bytes.size(), 'x')) && update.received() == 10,
            "data beyond the announced size is ignored");
    require(update.send(10, std::string(ota::maxPayload + 1, 'x')) && update.received() == 10,
            "a packet larger than the protocol allows is ignored");
    Update small;
    small.start(ota::targetOffset + ota::targetSize);
    require(small.send(0, image(target, ota::targetOffset + ota::targetSize + 1)) && small.received() == 0,
            "a packet that would run past a small image's end is ignored");
    require(!update.send(10, "") && update.received() == 10, "a packet without image bytes is ignored");

    for (size_t offset = 10; offset < bytes.size(); offset += 7)
        update.send(uint32_t(offset), bytes.substr(offset, 7), 5000);
    require(update.flash.written == bytes && update.flash.finished, "the whole image is written once, in order");
    require(update.phase() == Phase::Restarting && update.result() == Result::Installed && update.session.active(),
            "an installed image keeps update mode until the restart");
    require(!update.session.restartDue(5999) && update.session.restartDue(6000),
            "the restart waits one second for the final status to reach the app");
    require(!update.control({ota::abortCommand}) && !update.session.disconnected(phone) &&
                update.phase() == Phase::Restarting,
            "an installed image cannot be aborted any more");

    Update progress;
    progress.start(5000);
    const std::string large = image(target, 5000);
    for (uint32_t offset = 0; offset < 4500; offset += 500)
        require(progress.send(offset, std::string_view(large).substr(offset, 500)) == (offset == 4000),
                "progress is reported when a 4096-byte step is crossed, not per write");
}

void firmwareUpdateRejections()
{
    for (const char *field : {"BrewPilot image: machine=test pcb=0.31", "BrewPilot image: machine=other pcb=0.3", ""})
    {
        Update update;
        update.start();
        update.sendAll(image(field));
        require(update.result() == Result::WrongImage && update.flash.aborted && !update.flash.finished &&
                    update.flash.written.size() < ota::targetOffset + ota::targetSize && !update.session.active(),
                "an image for another target is refused as soon as its field arrives, before writing more");
    }
    {
        Update update;
        // The right text elsewhere in the image does not count; only the fixed field does.
        std::string misplaced = image("");
        misplaced.replace(0x40, std::strlen(target), target);
        update.start();
        update.sendAll(misplaced);
        require(update.result() == Result::WrongImage, "the target text only counts at its fixed offset");
    }
    {
        Update update;
        update.flash.finishResult = Result::ChecksumMismatch;
        update.start();
        update.sendAll(image());
        require(update.result() == Result::ChecksumMismatch && update.flash.aborted && !update.session.active(),
                "a checksum mismatch ends update mode without restarting");
    }
    {
        Update update;
        update.flash.failWrite = true;
        update.start();
        update.send(0, "abc");
        require(update.result() == Result::FlashError && update.flash.aborted && !update.session.active(),
                "a flash write error aborts the update");
    }
    {
        Update update;
        update.start(imageSize, 1000);
        update.send(0, "abc", 2000);
        require(!update.session.poll(true, 1999) && update.session.active(),
                "a loop clock read just before the latest write is not a stall");
        require(!update.session.poll(true, 32000) && update.session.active(), "exactly 30 s without data is not a stall");
        require(update.session.poll(true, 32001) && update.result() == Result::Timeout && update.flash.aborted &&
                    !update.session.active(),
                "more than 30 s after the last data the update is dropped");
    }
    {
        Update update;
        update.start();
        require(!update.session.disconnected(stranger) && !update.control({ota::abortCommand}, stranger) &&
                    update.session.active(),
                "other connections can neither abort nor end the update");
        require(update.session.disconnected(phone) && update.result() == Result::Disconnected &&
                    update.flash.aborted && !update.session.active(),
                "losing the phone's connection aborts the update");
    }
    {
        Update update;
        update.start();
        require(update.control({ota::abortCommand}) && update.result() == Result::Aborted && update.flash.aborted &&
                    !update.session.active(),
                "the app can abort its update");
        update.flash.began = false;
        update.control(enter(imageSize));
        require(update.session.disconnected(phone) && update.result() == Result::Disconnected && !update.flash.began,
                "a disconnect before the loop answered drops the request");
    }
}
