#include "state/LiveShot.h"

namespace shots
{
void LiveShot::begin(Id id, int16_t weight)
{
    shotId = id;
    samples[0] = {0, 0, weight};
    next = 1;
    pouring = true;
}

void LiveShot::sample(Sample value, bool closing)
{
    if (!closing && value.elapsedMs - at(next - 1).elapsedMs < intervalMs)
        return;
    samples[next % capacity] = value;
    ++next;
    pouring = !closing;
}

Id LiveShot::id() const { return shotId; }
bool LiveShot::active() const { return pouring; }
uint64_t LiveShot::firstIndex() const { return next - std::min<uint64_t>(next, capacity); }
uint64_t LiveShot::nextIndex() const { return next; }
const Sample &LiveShot::at(uint64_t index) const { return samples[index % capacity]; }
} // namespace shots
