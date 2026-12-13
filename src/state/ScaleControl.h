#pragma once

#include "ble/Scale.h"
#include "input/ButtonEvents.h"
#include "storage/PreferenceHelper.h"

class ScaleControl
{
    scale::Mode mode = scale::Mode::Off;
    uint16_t targets[4] = {180, 360, 240, 480};
    uint8_t requestId = 0, result = 0;
    scale::Sample sample{};
    int owner = 0;
    uint32_t tareId = 0;
    bool taring = false, nearZero = false;
    uint32_t zeroAt = 0;
    uint32_t started = 0;
    // Tenths of a gram, learned separately for each group and dose.
    int correction[2][4]{};
    int *learning = nullptr;
    int cutoff = 0, stableWeight = 0;
    uint32_t closedAt = 0, stableAt = 0;

    scale::Link link() const;

public:
    void load(PreferenceHelper &preferences);
    void configure(const scale::Request &request, bool busy, PreferenceHelper &preferences);
    scale::Status status() const;
    void update(scale::Sample reading);
    bool enabled() const;
    uint32_t tareRequest() const;
    bool required(bool programming) const;
    bool begin(int group);
    void release(int group);
    bool owns(int group) const;
    bool permitsWater(int group) const;
    enum class Progress { Taring, Running, Reached, Abort };
    Progress progress(GroupHeadButtonEvent dose);
};
