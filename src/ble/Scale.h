#pragma once

#include <array>
#include <atomic>
#include <stdint.h>

namespace scale
{
constexpr uint32_t staleAfterMs = 1000;
enum class Link : uint8_t { Off, Scanning, Connecting, Ready, Stale };
struct Sample
{
    Link link;
    int32_t tenths;
    uint32_t at;
    uint32_t tareId = 0;
    // Range of all notifications since the previous machine-loop poll.
    int32_t low = tenths, high = tenths;
    // A disconnect can arrive after polling but before the group authorizes water.
    inline static std::atomic<uint32_t> generation{0};
    uint32_t receivedGeneration = generation.load();
    bool current() const { return receivedGeneration == generation.load(); }
};

enum class Mode : uint8_t { Off, Brew, Program };
using Request = std::array<uint8_t, 11>;
using Status = std::array<uint8_t, 18>;
} // namespace scale
