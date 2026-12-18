#pragma once

#include <array>
#include <stdint.h>

// The last shots, kept in flash and read over BLE (docs/firmware.md).
namespace shots
{
constexpr unsigned capacity = 20;
constexpr unsigned perRead = 8;
constexpr unsigned recordSize = 30;
constexpr unsigned headerSize = 8;
// Shorter extractions are flushes, not shots.
constexpr uint32_t minimumMs = 5000;
constexpr int16_t unknownWeight = INT16_MIN;

enum class Outcome : uint8_t { Target, Stopped, Aborted };
enum Flags : uint8_t { ByWeight = 1, Programming = 2 };

struct Record
{
    uint32_t seq = 0; // Zero marks an empty slot.
    uint32_t unixTime = 0;
    uint16_t boot = 0;
    uint32_t uptime = 0;
    uint8_t group = 0, button = 0, outcome = 0, flags = 0;
    uint16_t tenths = 0, pulses = 0, targetPulses = 0, targetTenths = 0;
    int16_t weight = unknownWeight, correction = 0;
};

using Bytes = std::array<uint8_t, recordSize>;
using Page = std::array<uint8_t, headerSize + perRead * recordSize>;

// Slot seq % capacity holds each shot.
struct Log
{
    uint16_t boot = 0;
    std::array<Record, capacity> records{};
};
} // namespace shots
