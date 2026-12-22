#pragma once

#include <array>
#include <atomic>
#include <stdint.h>

namespace scale
{
// Stored in SCALE_ID. Keep the numeric IDs and address byte order stable.
enum class Driver : uint8_t { Acaia = 0, Bookoo = 1, Felicita = 2 };
struct Identity
{
    std::array<uint8_t, 6> address; // NimBLE getVal() order.
    uint8_t addressType;
    Driver driver;

    friend constexpr bool operator==(const Identity &left, const Identity &right)
    {
        return left.address == right.address && left.addressType == right.addressType && left.driver == right.driver;
    }
};

constexpr bool validIdentity(const Identity &identity)
{
    // Public, random and the two resolved identity address types.
    return identity.addressType <= 3 && identity.driver <= Driver::Felicita && identity.address != decltype(Identity::address){};
}

constexpr bool samePeer(const Identity &left, const Identity &right)
{
    return left.address == right.address && left.addressType == right.addressType;
}

// A supported scale heard during a search. The name is printable ASCII, padded with zeros.
struct Found
{
    Identity identity;
    std::array<char, 20> name;
};
struct SearchResults
{
    std::array<Found, 6> scales{};
    unsigned count = 0;
};
// Each client request keeps a search alive this long, so it ends by itself when the client leaves.
constexpr uint32_t searchLeaseMs = 5000;

constexpr uint32_t staleAfterMs = 1000;
constexpr int32_t minimumTenths = -20;
// A tare counts as done within this many tenths of zero, and a settling weight may jitter this much.
constexpr int32_t zeroTenths = 3;
constexpr int32_t settleTenths = 2;
enum class Link : uint8_t { Off, Scanning, Connecting, Ready, Stale };
enum class ClientSlot : uint8_t { Primary, Secondary };

struct ReadingValidity
{
    std::atomic<unsigned> pendingLosses{0};
    std::atomic<uint32_t> generation{0};
};

struct Sample
{
    Link link;
    int32_t tenths;
    uint32_t at;
    uint32_t tareId = 0;
    // Range of all notifications since the previous machine-loop poll.
    int32_t low = tenths;
    int32_t high = tenths;
    // The host and scale worker can both request a cutoff during a relay commit.
    inline static ReadingValidity primaryValidity;
    inline static ReadingValidity secondaryValidity;
    inline static auto &pendingLosses = primaryValidity.pendingLosses;
    inline static auto &generation = primaryValidity.generation;
    const ReadingValidity *validity = &primaryValidity;
    uint32_t receivedGeneration = validity->generation.load();
    // There was a gap or a lost load even if the newest reading is fresh.
    bool interrupted = false;
    bool current() const { return !validity->pendingLosses.load() && receivedGeneration == validity->generation.load(); }
};

inline ReadingValidity &readingValidity(ClientSlot slot)
{
    return slot == ClientSlot::Primary ? Sample::primaryValidity : Sample::secondaryValidity;
}

// A one-time program-by-weight session started from the app. It is never saved.
enum class Program : uint8_t { Idle, Open, Armed, Running, Saving, Saved, Failed };
// An open or armed session of program by weight or calibration (ble/Doses.h) ends unused after two minutes.
constexpr uint32_t sessionTimeoutMs = 120000;
enum class Result : uint8_t { Ok = 0, Busy = 1, StorageError = 2, Invalid = 3 };
enum class Phase : uint8_t { Idle, Taring, Running, Settling };

struct Observation
{
    Link link = Link::Off;
    Phase phase = Phase::Idle;
    int32_t tenths = 0;
};

struct Activity
{
    Program teaching = Program::Idle;
    uint8_t calibration = 0;
    uint8_t calibrationGroup = 0;
    std::array<uint16_t, 2> pulsesPerLitre{};
    std::array<Observation, 2> groups{};
};
} // namespace scale
