#pragma once

#include "ble/Doses.h"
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
    // Flow-meter calibration: a continuous shot into a bowl that stops at 200 g.
    doses::Calibration calibration = doses::Calibration::Idle;
    int calibrationGroup = 0;
    uint32_t calibrationAt = 0;
    bool calibrationShot = false;
    uint16_t calibrated = 0;
    // The latest shot's weight, its target and how early the valve closed, in tenths of a gram.
    int shotWeight = 0, shotCorrection = 0;
    uint16_t shotTarget = 0;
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
    bool required(GroupHeadButtonEvent dose, int group) const;
    uint32_t learnedPulses() const;
    void finishProgram(bool saved);
    // command 0 cancels, 1 arms the group; returns the BLE result code.
    uint8_t calibrate(uint8_t command, int group);
    doses::Calibration calibrationState() const;
    int calibrationTarget() const;
    // Pulses per litre of a finished calibration, until finishCalibration().
    uint16_t calibratedPulsesPerLitre() const;
    void finishCalibration(bool saved);
    bool calibrating() const;
    // False until the weight after the latest shot settles or that wait ends.
    bool settled() const;
    int16_t lastShotWeight() const;
    uint16_t lastShotTarget() const;
    int16_t lastShotCorrection() const;
    bool begin(int group, GroupHeadButtonEvent dose);
    void release(int group);
    bool owns(int group) const;
    bool permitsWater(int group) const;
    enum class Progress { Taring, Running, Settling, Reached, Abort };
    Progress progress(GroupHeadButtonEvent dose, uint32_t pulses);
};
