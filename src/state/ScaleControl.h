#pragma once

#include "ble/Doses.h"
#include "ble/Scale.h"
#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/PreferenceHelper.h"
#include <optional>
#include <string_view>

namespace diagnostics { enum class ScaleAbort : int32_t; }

class ScaleControl
{
public:
    // Until finishSession(): pulses or milliseconds in the reserved mode, or pulses per litre for CONTINUOUS.
    struct Learned { GroupHeadButtonEvent dose; int group; uint32_t value; };
    enum class Progress { Taring, Running, Settling, Reached, Abort };

private:
    Programming &reservation;
    DoseSettings doses{};
    std::optional<scale::Identity> selection;
    std::optional<uint32_t> selectionSince;
    PreferenceHelper::Read selectionRead = PreferenceHelper::Read::Missing;
    uint32_t settingsRevision = 0;
    PreferenceHelper::Read settingsRead = PreferenceHelper::Read::Loaded;
    uint32_t settingsLoadAttempt = 0;
    uint8_t requestId = 0, result = 0;
    scale::Sample sample{};
    int owner = 0;
    uint32_t shotGeneration = 0;
    uint32_t tareId = 0;
    bool taring = false, nearZero = false;
    bool interrupted = false;
    uint32_t zeroAt = 0;
    uint32_t started = 0;
    struct CorrectionSlot { unsigned group, dose; };
    std::optional<CorrectionSlot> learning;
    bool correctionDirty = false;
    std::optional<uint32_t> correctionWriteAt;
    int cutoff = 0, stableWeight = 0;
    uint32_t closedAt = 0, stableAt = 0;
    uint32_t closedPulses = 0;
    uint64_t closedDurationMs = 0;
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
    Progress progressPour(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now);

    scale::Link link(uint32_t now) const;
    uint8_t command(const scale::Request &request, bool blockSession);
    // Idle cancels a session of this kind, Open or Armed starts one; returns the BLE result code.
    uint8_t change(bool calibrating, scale::Program state, uint16_t weightOrGroup);
    uint8_t save(const scale::Request &request, bool busy, PreferenceHelper &preferences);
    uint8_t commit(DoseSettings next, PreferenceHelper &preferences);
    void applySettings(const DoseSettings &next);

public:
    explicit ScaleControl(Programming &reservation);
    uint32_t doseIntent() const;
    void load(PreferenceHelper &preferences);
    void loadSelection(PreferenceHelper &preferences);
    // Loop task only. Pass busy for active operations, OTA and the pass that stops them.
    uint8_t setScaleIdentity(const scale::Identity &identity, bool busy, PreferenceHelper &preferences);
    const std::optional<scale::Identity> &scaleIdentity() const;
    void poll(bool paused);
    void storageUnavailable();
    void recoverSettings(PreferenceHelper &preferences); // Call only when idle.
    void persistCorrection(PreferenceHelper &preferences); // Call only when idle.
    bool dosingAllowed() const;
    bool reservesProgramming() const;
    uint8_t activeGroup() const;
    scale::Phase phase() const;
    void configure(const scale::Request &request, bool busy, PreferenceHelper &preferences, bool blockSession = false);
    // Only an explicit confirmation handler may set confirmed. Legacy callers always pass false.
    uint8_t setMode(scale::Mode value, bool confirmed, bool busy, PreferenceHelper &preferences);
    // Repair replaces the entire unreadable snapshot. Partial and legacy writes cannot repair it.
    uint8_t repairSettings(const DoseSettings &next, bool confirmed, bool busy, PreferenceHelper &preferences);
    uint8_t setTarget(unsigned index, uint16_t tenths, bool busy, PreferenceHelper &preferences);
    uint8_t setKeypadTargets(const DoseValues &values, bool timed, PreferenceHelper &preferences);
    uint8_t setDoseName(unsigned index, std::string_view name, bool busy, PreferenceHelper &preferences);
    const DoseSettings &doseSettings() const;
    bool unset(GroupHeadButtonEvent dose) const;
    scale::Status status() const;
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
    bool begin(int group, GroupHeadButtonEvent dose, uint32_t now);
    void release(int group);
    bool owns(int group) const;
    // Only a programming or calibration pour still needs the interlock after opening.
    bool requiresLiveScale() const;
    bool permitsWater() const;
    uint32_t sampleTime() const;
    void confirmClosure(uint32_t now, uint32_t pulses, uint64_t durationMs = 0);
    Progress progress(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now);
};
