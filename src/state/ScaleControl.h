#pragma once

#include "ble/Scale.h"
#include "input/ButtonEvents.h"
#include "storage/PreferenceHelper.h"

class ScaleControl
{
public:
    // A finished session's result until finishSession(): the dose key's pulses.
    struct Learned { GroupHeadButtonEvent dose; int group; uint32_t pulses; };

private:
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
    struct Point { int weight; uint32_t pulses; };
    // One point per rising tenth of a gram covers the full 5 g correction window.
    std::array<Point, 52> history{};
    unsigned points = 0;
    uint32_t estimatePulses() const;
    // A program-by-weight session from the app teaches a dose key from one weighed shot. Saving waits for
    // the weight to settle and the result to reach flash.
    scale::Program session = scale::Program::Idle;
    uint32_t sessionAt = 0;
    // The program's weight in tenths of a gram.
    uint16_t sessionTarget = 0;
    // The running weight shot belongs to the session.
    bool sessionShot = false;
    Learned sessionResult{};
    enum class Plateau { Waiting, Stable, Invalid };
    Plateau plateau();

    scale::Link link() const;
    uint8_t command(const scale::Request &request);
    // Idle cancels the session, Open or Armed starts one; returns the BLE result code.
    uint8_t change(scale::Program state, uint16_t weight);
    uint8_t save(const scale::Request &settings, bool busy, PreferenceHelper &preferences);

public:
    void load(PreferenceHelper &preferences);
    void configure(const scale::Request &request, bool busy, PreferenceHelper &preferences);
    scale::Status status() const;
    void update(scale::Sample reading);
    bool enabled() const;
    uint32_t tareRequest() const;
    bool required(GroupHeadButtonEvent dose, int group) const;
    Learned learned() const;
    void finishSession(bool saved);
    bool begin(int group, GroupHeadButtonEvent dose);
    void release(int group);
    bool owns(int group) const;
    bool permitsWater(int group) const;
    enum class Progress { Taring, Running, Settling, Reached, Abort };
    Progress progress(GroupHeadButtonEvent dose, uint32_t pulses);
};
