#pragma once

#include <array>
#include <cstdint>

// One weight-dose history. The caller owns shot eligibility and resets on target changes.
class RollingCorrection
{
public:
    // Pass the actual cutoff used for this eligible shot, not its uncorrected target.
    void record(int32_t settledTenths, uint16_t cutoffTenths);
    int offsetTenths(uint16_t targetTenths) const;
    bool valid() const;
    bool empty() const;

private:
    // Persisted as five bytes: zero for unused slots, overshoot + 1 otherwise.
    std::array<uint8_t, 5> samples{}; // Oldest first, unused slots at the front.
};
