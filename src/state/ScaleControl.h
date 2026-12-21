#pragma once

#include "ble/Doses.h"
#include "ble/Scale.h"
#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/PreferenceHelper.h"
#include <optional>

namespace diagnostics { enum class ScaleAbort : int32_t; }
class DoseControl;

class ScaleControl
{
public:
    // A settled session's pulse estimate until finishSession(), or pulses per litre for CONTINUOUS.
    // A nonzero group identifies the settled session even if no flow estimate was possible.
    struct Learned { GroupHeadButtonEvent dose; int group; uint32_t pulses; };
    enum class Progress { Taring, Running, Settling, Reached, Abort };

private:
    Programming &reservation;
    std::optional<scale::Identity> selection;
    std::optional<uint32_t> selectionSince;
    PreferenceHelper::Read selectionRead = PreferenceHelper::Read::Missing;
    uint32_t selectionLoadAttempt = 0;
    scale::Sample sample{};
    int owner = 0;
    uint32_t shotGeneration = 0;
    uint32_t tareId = 0;
    bool taring = false, nearZero = false;
    bool interrupted = false;
    uint32_t zeroAt = 0;
    uint32_t started = 0;
    struct CorrectionSlot
    {
        DoseControl &settings;
        unsigned group;
        unsigned dose;
    };
    std::optional<CorrectionSlot> learning;
    int cutoff = 0, stableWeight = 0;
    uint32_t closedAt = 0, stableAt = 0;
    uint32_t closedPulses = 0;
    struct Point { int weight; uint32_t pulses; };
    // One point per rising tenth of a gram covers the full 5 g correction window.
    std::array<Point, 52> history{};
    unsigned points = 0;
    uint32_t estimatePulses() const;
    // One app session at a time: program by weight teaches a dose key from one weighed shot; a calibration
    // pours a continuous shot into a bowl that stops at 200 g. Saving waits for the weight to settle and
    // the result to reach flash; a calibration has no Open state.
    bool calibration = false;
    bool calibrationReady = false;
    scale::Program session = scale::Program::Idle;
    uint32_t sessionAt = 0;
    // The program's weight in tenths of a gram, or the calibrated group.
    uint16_t sessionTarget = 0;
    // The running weight shot belongs to the session.
    bool sessionShot = false;
    Learned sessionResult{};
    // The latest shot's weight, its target and how early the valve closed, in tenths of a gram.
    int shotWeight = 0, shotCorrection = 0;
    uint16_t shotTarget = 0;
    enum class Plateau { Waiting, Stable, Invalid };
    Plateau plateau(uint32_t now);
    Progress abortShot(diagnostics::ScaleAbort cause) const;
    Progress settleSession(GroupHeadButtonEvent dose, uint32_t now);
    Progress progressPour(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now, DoseControl &settings);

    scale::Link link(uint32_t now) const;
    // Idle cancels a session of this kind, Open or Armed starts one; returns the BLE result code.
    uint8_t change(bool calibrating, scale::Program state, uint16_t weightOrGroup);

public:
    explicit ScaleControl(Programming &reservation);
    void loadSelection(PreferenceHelper &preferences);
    // Loop task only. Pass busy for active operations, OTA and the pass that stops them.
    uint8_t setScaleIdentity(const scale::Identity &identity, bool busy, PreferenceHelper &preferences);
    const std::optional<scale::Identity> &scaleIdentity() const;
    void poll(bool enabled);
    void recoverSelection(PreferenceHelper &preferences); // Call only when idle.
    uint16_t armedWeight() const;
    void invalidateCorrection(const std::array<bool, 4> &changed);
    void cancelCorrection();
    bool reservesProgramming() const;
    uint8_t activeGroup() const;
    scale::Phase phase() const;
    uint8_t program(scale::Program command, uint16_t weight);
    struct Reading { scale::Link link; scale::Program program; int32_t tenths; };
    Reading reading(bool enabled) const;
    void update(scale::Sample reading);
    bool enabled() const;
    uint32_t tareRequest() const;
    bool required(GroupHeadButtonEvent dose, int group) const;
    // A finished result for this group is waiting to be written to flash.
    bool savingForGroup(int group) const;
    // command 0 cancels, 1 arms the group; returns the BLE result code.
    uint8_t calibrate(uint8_t command, int group);
    doses::Calibration calibrationState() const;
    int calibrationTarget() const;
    Learned learned() const;
    void finishSession(bool saved);
    // Whether the running weight shot is the session's.
    bool calibrating() const;
    bool programming() const;
    // False until the weight after the latest shot settles or that wait ends.
    bool settled() const;
    int16_t lastShotWeight() const;
    uint16_t lastShotTarget() const;
    int16_t lastShotCorrection() const;
    bool begin(int group, GroupHeadButtonEvent dose, uint32_t now, bool byWeight);
    void release(int group);
    bool owns(int group) const;
    // Only a programming or calibration pour still needs the interlock after opening.
    bool requiresLiveScale() const;
    bool permitsWater() const;
    uint32_t sampleTime() const;
    void confirmClosure(uint32_t now, uint32_t pulses);
    Progress progress(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now, DoseControl &settings);
};
