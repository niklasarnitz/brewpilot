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

private:
    std::array<int16_t, 5> samples{}; // Overshoot in tenths of a gram, oldest first.
    int count = 0;
};
