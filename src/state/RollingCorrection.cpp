#include "RollingCorrection.h"

#include <algorithm>

namespace
{
constexpr int maxCorrectionTenths = 50;
}

void RollingCorrection::record(int32_t settledTenths, uint16_t cutoffTenths)
{
    const int32_t cutoff = cutoffTenths;
    std::move(samples.begin() + 1, samples.end(), samples.begin());
    samples.back() = uint8_t(std::clamp(settledTenths, cutoff, cutoff + maxCorrectionTenths) - cutoff + 1);
}

bool RollingCorrection::valid() const
{
    const auto first = std::find_if(samples.begin(), samples.end(), [](uint8_t sample) { return sample != 0; });
    return std::all_of(first, samples.end(), [](uint8_t sample) {
        return sample > 0 && sample <= maxCorrectionTenths + 1;
    });
}

bool RollingCorrection::empty() const { return samples.back() == 0; }

int RollingCorrection::offsetTenths(uint16_t targetTenths) const
{
    const auto first = std::find_if(samples.begin(), samples.end(), [](uint8_t sample) { return sample != 0; });
    if (first == samples.end())
        return 0;

    int low = 1;
    int high = maxCorrectionTenths + 1;
    // With at least three samples, bound the extremes by their nearest neighbors
    // before weighting. A lone outlier cannot dominate even if it is the newest.
    if (samples.end() - first >= 3)
    {
        auto sorted = samples;
        std::sort(sorted.begin(), sorted.end());
        low = sorted[first - samples.begin() + 1];
        high = sorted[sorted.size() - 2];
    }

    int weightedSum = 0;
    int totalWeight = 0;
    for (auto it = first; it != samples.end(); ++it)
    {
        const int weight = int(it - first) + 1;
        weightedSum += weight * (std::clamp(int(*it), low, high) - 1);
        totalWeight += weight;
    }
    return std::min((weightedSum + totalWeight / 2) / totalWeight, targetTenths / 4);
}
