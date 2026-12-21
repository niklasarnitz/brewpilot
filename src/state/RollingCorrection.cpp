#include "RollingCorrection.h"

#include <algorithm>

namespace
{
constexpr int maxCorrectionTenths = 50;
}

void RollingCorrection::record(int32_t settledTenths, uint16_t cutoffTenths)
{
    if (count < int(samples.size()))
        ++count;
    else
        std::move(samples.begin() + 1, samples.end(), samples.begin());

    // ScaleControl accepts settled weights no more than 5 g above cutoff.
    const int32_t cutoff = cutoffTenths;
    samples[count - 1] = int16_t(std::clamp(settledTenths, cutoff, cutoff + maxCorrectionTenths) - cutoff);
}

int RollingCorrection::offsetTenths(uint16_t targetTenths) const
{
    if (!count)
        return 0;

    int low = 0;
    int high = maxCorrectionTenths;
    // With at least three samples, bound the extremes by their nearest neighbors
    // before weighting. A lone outlier cannot dominate even if it is the newest.
    if (count >= 3)
    {
        auto sorted = samples;
        std::sort(sorted.begin(), sorted.end());
        // Unused slots are zero and sort before the active range.
        low = sorted[sorted.size() - count + 1];
        high = sorted[sorted.size() - 2];
    }

    int weightedSum = 0;
    int totalWeight = 0;
    for (int i = 0; i < count; ++i)
    {
        const int weight = i + 1;
        weightedSum += weight * std::clamp(int(samples[i]), low, high);
        totalWeight += weight;
    }
    return std::min((weightedSum + totalWeight / 2) / totalWeight, targetTenths / 4);
}
