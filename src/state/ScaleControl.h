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
    scale::Program program = scale::Program::Idle;
    uint16_t programTarget = 0;
    uint32_t programAt = 0;
    // The running weight shot belongs to the program session.
    bool programShot = false;
    struct Point { int weight; uint32_t pulses; };
    // One point per rising tenth of a gram covers the full 5 g correction window.
    std::array<Point, 52> history{};
    unsigned points = 0;
    uint32_t correctedPulses = 0;
    uint32_t estimatePulses() const;
    enum class Plateau { Waiting, Stable, Invalid };
    Plateau plateau();

    scale::Link link() const;
    uint8_t command(const scale::Request &request);

public:
    void load(PreferenceHelper &preferences);
    void configure(const scale::Request &request, bool busy, PreferenceHelper &preferences);
    scale::Status status() const;
    void update(scale::Sample reading);
    bool enabled() const;
    uint32_t tareRequest() const;
    bool required(GroupHeadButtonEvent dose) const;
    uint32_t learnedPulses() const;
    void finishProgram(bool saved);
    bool begin(int group);
    void release(int group);
    bool owns(int group) const;
    bool permitsWater(int group) const;
    enum class Progress { Taring, Running, Settling, Reached, Abort };
    Progress progress(GroupHeadButtonEvent dose, uint32_t pulses);
};
