#pragma once

#include "domain/Shots.h"

namespace shots
{
struct Sample
{
    uint64_t elapsedMs;
    uint32_t pulses;
    int16_t weight = unknownWeight; // Tenths of a gram; set only from this group's valid scale sample.
};

// Machine-task owned. Read or copy from there when publishing to a transport task.
class LiveShot
{
public:
    static constexpr size_t capacity = 128;
    static constexpr uint32_t intervalMs = 250;

    void begin(Id id, int16_t weight);
    void sample(Sample value, bool closing);
    Id id() const;
    bool active() const;
    // Indices are relative to the shot, not the ring. A reader can detect an overwritten prefix.
    uint64_t firstIndex() const;
    uint64_t nextIndex() const;
    // Only valid for firstIndex() <= index < nextIndex().
    const Sample &at(uint64_t index) const;

private:
    std::array<Sample, capacity> samples{};
    Id shotId = 0;
    uint64_t next = 0;
    bool pouring = false;
};
} // namespace shots
