#pragma once

#include <array>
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
// A settled weight holds within settleTenths this long, at least settleAfterMs after the valve closed.
// Program by weight waits longer, since its drip becomes a saved dose.
constexpr uint32_t settleHoldMs = 500, programSettleHoldMs = 1000, settleAfterMs = 1500;
// Measured above the programmed target, including overshoot at valve closure.
constexpr int32_t programOvershootTenths = 100;
enum class Link : uint8_t { Off, Scanning, Connecting, Ready, Stale };
enum class ClientSlot : uint8_t { Primary, Secondary };

struct Sample
{
    Link link;
    int32_t tenths;
    uint32_t at;
    uint32_t tareId = 0;
    // Range of all notifications since the previous machine-loop poll.
    int32_t low = tenths;
    int32_t high = tenths;
    // There was a gap or a lost load even if the newest reading is fresh.
    bool interrupted = false;
};

// A one-time program-by-weight session. It is never saved.
enum class Program : uint8_t { Idle, Armed, Running, Saving, Saved, Failed };
// An armed session ends unused after two minutes.
constexpr uint32_t sessionTimeoutMs = 120000;
// The app's page repeats its request while it is open. The scale stays connected this long after the last one,
// which outlasts a short Bluetooth dropout.
constexpr uint32_t openLeaseMs = 10000;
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
    std::array<Observation, 2> groups{};
    // The number the app armed with, 0 for Home Assistant. It stays until the next arm.
    uint32_t owner = 0;
};
} // namespace scale
