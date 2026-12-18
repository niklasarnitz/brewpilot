#include "state/ScaleControl.h"
#include "ble/ScaleClient.h"

#include <Arduino.h>
#include <algorithm>

namespace
{
uint16_t target(const scale::Request &request, unsigned index)
{
    return request[3 + index * 2] | (request[4 + index * 2] << 8);
}

bool valid(const scale::Request &request)
{
    if (request[0] != 1 || scale::Mode(request[2]) > scale::Mode::Program)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        if (target(request, i) < 10 || target(request, i) > 1000)
            return false;
    return true;
}
} // namespace

void ScaleControl::load(PreferenceHelper &preferences)
{
    scale::Request stored{};
    if (preferences.readScale(stored) && valid(stored))
    {
        mode = scale::Mode(stored[2]);
        for (unsigned i = 0; i < 4; ++i)
            targets[i] = target(stored, i);
    }
}

void ScaleControl::configure(const scale::Request &request, bool busy, PreferenceHelper &preferences)
{
    if (!request[1]) return;
    requestId = request[1];
    if (!valid(request))
        result = 3;
    else if (busy || owner)
        result = 1;
    else if (!preferences.writeScale(request))
        result = 2;
    else
    {
        learning = nullptr;
        mode = scale::Mode(request[2]);
        for (unsigned i = 0; i < 4; ++i)
        {
            if (targets[i] != target(request, i))
                correction[0][i] = correction[1][i] = 0;
            targets[i] = target(request, i);
        }
        result = 0;
    }
}

bool ScaleControl::enabled() const { return required(true); }
uint32_t ScaleControl::tareRequest() const { return taring ? tareId : 0; }

bool ScaleControl::required(bool programming) const
{
    return mode == scale::Mode::Brew || (mode == scale::Mode::Program && programming);
}

void ScaleControl::update(scale::Sample reading)
{
    sample = reading;
    if (!learning)
        return;
    // Observe after the valve closes without keeping the group busy. Reject
    // a removed cup, a changed connection or an implausible late addition.
    if (const auto elapsed = uint32_t(millis() - closedAt);
        link() != scale::Link::Ready || sample.tareId != tareId || elapsed >= 5000 ||
        sample.low < cutoff - 2 || sample.high > cutoff + 50)
    {
        learning = nullptr;
        return;
    }
    if (sample.tenths != stableWeight || sample.low != sample.high)
    {
        stableWeight = sample.tenths;
        stableAt = sample.at;
    }
    // Only fresh notifications can establish a plateau, never repeated polls.
    if (int32_t(sample.at - closedAt) >= 1500 && int32_t(sample.at - stableAt) >= 500)
    {
        *learning = (*learning + std::max(0, int(sample.tenths) - cutoff) + 1) / 2;
        learning = nullptr;
    }
}

scale::Link ScaleControl::link() const
{
    if (!enabled())
        return scale::Link::Off;
    if (sample.link == scale::Link::Ready && (!sample.current() || uint32_t(millis() - sample.at) >= scale::staleAfterMs))
        return scale::Link::Stale;
    return sample.link;
}

scale::Status ScaleControl::status() const
{
    const auto state = link();
    // Byte 5 is reserved.
    scale::Status bytes{1, requestId, result, uint8_t(mode), uint8_t(state), 0};
    for (unsigned i = 0; i < 4; ++i)
    {
        bytes[6 + 2 * i] = uint8_t(targets[i]);
        bytes[7 + 2 * i] = uint8_t(targets[i] >> 8);
    }
    if (state == scale::Link::Ready)
    {
        const uint32_t weight = sample.tenths;
        for (unsigned i = 0; i < 4; ++i)
            bytes[14 + i] = uint8_t(weight >> (8 * i));
    }
    return bytes;
}

bool ScaleControl::begin(int group)
{
    // A write without response cannot prove tare when the scale already reads zero.
    if (owner || link() != scale::Link::Ready || sample.low <= 1)
        return false;
    owner = group;
    learning = nullptr;
    ++tareId;
    taring = true;
    nearZero = false;
    started = millis();
    return true;
}

bool ScaleControl::owns(int group) const { return owner == group; }

bool ScaleControl::permitsWater(int group) const
{
    return !owns(group) || (!taring && sample.tareId == tareId && link() == scale::Link::Ready);
}

void ScaleControl::release(int group)
{
    if (owns(group))
    {
        if (taring) scale::cancelTare();
        owner = 0;
        taring = false;
    }
}

ScaleControl::Progress ScaleControl::progress(GroupHeadButtonEvent dose)
{
    const auto elapsed = uint32_t(millis() - started);
    if (link() != scale::Link::Ready || sample.low < -20)
        return Progress::Abort;
    if (taring)
    {
        if (elapsed >= 3000)
            return Progress::Abort;
        if (const bool zero = sample.tareId == tareId && sample.low >= -1 && sample.high <= 1;
            !zero || !nearZero)
        {
            nearZero = zero;
            zeroAt = sample.at;
            return Progress::Taring;
        }
        if (uint32_t(sample.at - zeroAt) < 100)
            return Progress::Taring;
        taring = false;
        started = millis();
        return Progress::Running;
    }
    if (sample.tareId != tareId || elapsed >= 90000)
        return Progress::Abort;
    if (dose == GroupHeadButtonEvent::CONTINUOUS)
        return Progress::Running;
    const auto index = unsigned(dose);
    int &offset = correction[owner - 1][index];
    cutoff = targets[index] - std::min(offset, targets[index] / 4);
    if (sample.high < cutoff)
        return Progress::Running;
    // Reject both the flow-meter dose and the correction on an implausible peak.
    if (sample.high > cutoff + 50 || sample.tenths < cutoff - 2)
        return Progress::Abort;
    learning = &offset;
    closedAt = stableAt = millis();
    stableWeight = sample.tenths;
    return Progress::Reached;
}
