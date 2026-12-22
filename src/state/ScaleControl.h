#pragma once

#include "domain/CommandResult.h"
#include "domain/Doses.h"
#include "domain/Scale.h"
#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/StoredRecord.h"
#include <functional>
#include <optional>

namespace diagnostics { enum class ScaleAbort : int32_t; }

class ScaleControl
{
public:
    // A settled session's pulse estimate until finishSession(), or pulses per litre for CONTINUOUS.
    // A nonzero group identifies the settled session even if no flow estimate was possible.
    struct Learned { Preset preset; int group; uint32_t pulses; };
    // One shot's target and the overshoot learned for it, in tenths of a gram.
    struct WeightDose { uint16_t target; int correction; };
    // What a settled weight dose teaches about its overshoot. Group is zero-based.
    struct Correction { unsigned group; Preset preset; int32_t settled; uint16_t cutoff; };
    using CorrectionSink = std::function<void(const Correction &)>;
    enum class Progress { Taring, Running, Settling, Reached, Abort };

    class Channel
    {
    public:
        Channel(ScaleControl &control, scale::ClientSlot slot);
        bool owns(int group) const;
        uint8_t activeGroup() const;
        scale::Phase phase() const;
        bool calibrating() const;
        bool programming() const;
        bool settled() const;
        int16_t lastShotWeight() const;
        uint16_t lastShotTarget() const;
        int16_t lastShotCorrection() const;
        uint32_t tareRequest() const;
        bool confirmZero();
        int16_t liveWeight(uint32_t now) const;
        void confirmClosure(uint32_t now, uint32_t pulses);
        Progress progress(Preset preset, uint32_t pulses, uint32_t now);

    private:
        friend class ScaleControl;
        ScaleControl &control;
        const scale::ClientSlot slot;
        scale::Sample sample{};
        int owner = 0;
        uint32_t tareId = 0;
        bool taring = false, nearZero = false;
        bool interrupted = false;
        uint32_t zeroAt = 0;
        uint32_t started = 0;
        struct CorrectionSlot
        {
            unsigned group;
            Preset preset;
        };
        std::optional<CorrectionSlot> learning;
        int cutoff = 0;
        struct Settlement
        {
            int stableWeight = 0;
            uint32_t closedAt = 0;
            uint32_t stableAt = 0;
            uint32_t pulses = 0;
        };
        Settlement settlement;
        bool sessionShot = false;
        int shotWeight = 0, shotCorrection = 0;
        uint16_t shotTarget = 0;
        enum class Plateau { Waiting, Stable, Invalid };
        Plateau plateau(uint32_t now);
        int maxOvershootTenths() const;
        Progress abortShot(diagnostics::ScaleAbort cause) const;
        std::optional<diagnostics::ScaleAbort> zeroFailure() const;
        Progress settleSession(Preset preset, uint32_t now);
        Progress progressTare(uint32_t now);
        Progress progressPour(Preset preset, uint32_t pulses, uint32_t now);
        uint32_t estimatePulses() const;
        bool saving() const;
        scale::Link link(uint32_t now) const;
        void update(scale::Sample reading);
        bool begin(int group, GroupHeadButtonEvent button, uint32_t now, const std::optional<WeightDose> &dose);
        void release(int group);
    };

private:
    Programming &reservation;
    const CorrectionSink corrections;
    std::optional<scale::Identity> selection;
    std::optional<scale::Identity> secondarySelection;
    std::optional<uint32_t> selectionSince;
    std::optional<uint32_t> searchedAt;
    bool editBlocked(bool busy) const;
    StoredRecord selectionRecord{diagnostics::Setting::Scale};
    std::array<Channel, groupCount> channels;
    unsigned channelIndex(int group) const;
    scale::Observation observe(int group, uint32_t now, bool enabled) const;
    struct Point { int weight; uint32_t pulses; };
    // One point per rising tenth of a gram covers the full program correction window.
    std::array<Point, scale::programOvershootTenths + 2> history{};
    unsigned points = 0;
    // One app session at a time: program by weight teaches a dose key from one weighed shot; a calibration
    // pours a continuous shot into a bowl that stops at 200 g. Saving waits for the weight to settle and
    // the result to reach flash; a calibration has no Open state.
    bool calibrationReady = false;
    scale::Program session = scale::Program::Idle;
    uint32_t sessionAt = 0;
    uint16_t teachingTarget = 0; // Tenths of a gram.
    uint8_t calibrationGroup = 0;
    Learned sessionResult{};
    std::array<uint16_t, 2> pulsesPerLitre{};
    std::array<StoredRecord, 2> calibrationRecords{StoredRecord{diagnostics::Setting::CalibrationOne},
                                                   StoredRecord{diagnostics::Setting::CalibrationTwo}};
    void readCalibration(PreferenceHelper &preferences, unsigned index);

    bool startsArmedSession(GroupHeadButtonEvent dose, int group) const;
    void updateSession(const Channel &channel, uint32_t now);
    // Idle cancels a session of this kind, Open or Armed starts one.
    CommandResult change(scale::Program state, uint16_t targetWeight, int targetGroup);

public:
    ScaleControl(Programming &reservation, CorrectionSink corrections);
    void loadSelection(PreferenceHelper &preferences);
    void loadCalibration(PreferenceHelper &preferences);
    void recover(PreferenceHelper &preferences); // Call only when idle.
    // Loop task only. Pass busy for active operations, OTA and the pass that stops them.
    CommandResult setScaleAssignments(const scale::Identity &primary, std::optional<scale::Identity> secondary,
                                      bool busy, PreferenceHelper &preferences);
    // Forgets every assigned scale.
    CommandResult clearScaleAssignments(bool busy, PreferenceHelper &preferences);
    // Start a search or keep it running. The assigned scales stay disconnected until it ends.
    CommandResult search(bool busy);
    void endSearch();
    const std::optional<scale::Identity> &scaleIdentity() const;
    const std::optional<scale::Identity> &secondaryIdentity() const;
    Channel &forGroup(int group);
    const Channel &forGroup(int group) const;
    void poll(bool enabled);
    uint16_t armedWeight() const;
    void invalidateCorrection(const std::array<bool, 4> &changed);
    void cancelCorrection();
    bool reservesProgramming() const;
    bool anyActive() const;
    void saveCalibration(PreferenceHelper &preferences, const Learned &learned);
    CommandResult program(scale::Program command, uint16_t weight);
    scale::Program teachingState() const;
    void disarmTeaching();
    void disarmCalibration(int group);
    scale::Activity activity(bool enabled) const;
    bool enabled() const;
    bool required(GroupHeadButtonEvent dose, int group) const;
    // A finished result for this group is waiting to be written to flash.
    bool savingForGroup(int group) const;
    // Arms the group, or cancels its session.
    CommandResult calibrate(bool arm, int group);
    doses::Calibration calibrationState() const;
    int calibrationTarget() const;
    int armedCalibrationGroup() const;
    Learned learned() const;
    void finishSession(bool saved);
    // False until the weight after the latest shot settles or that wait ends.
    bool settled() const;
    // Without a dose, only an armed session can start.
    bool begin(int group, GroupHeadButtonEvent button, uint32_t now, const std::optional<WeightDose> &dose);
    void release(int group);
    bool owns(int group) const;
};
