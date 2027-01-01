#pragma once

#include "domain/CommandResult.h"
#include "domain/Scale.h"
#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/ScaleAssignments.h"
#include <functional>
#include <optional>

namespace diagnostics { enum class ScaleAbort : int32_t; }

class ScaleControl
{
public:
    // A settled session's dose until finishSession(): pulses or milliseconds that pour the taught weight.
    // A nonzero group identifies the settled session even if it measured no flow, which leaves amount at zero.
    struct Learned { int group; uint64_t amount; uint32_t tenths; uint32_t flow; };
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
        bool programming() const;
        bool settled() const;
        int16_t lastShotWeight() const;
        uint16_t lastShotTarget() const;
        int16_t lastShotCorrection() const;
        uint32_t tareRequest() const;
        bool confirmZero();
        int16_t liveWeight(uint32_t now) const;
        // Amounts are pulses, or milliseconds of open valve for a timed dose.
        void confirmClosure(uint32_t now, uint64_t amount);
        Progress progress(Preset preset, uint64_t amount, uint32_t now);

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
            uint64_t amount = 0;
        };
        Settlement settlement;
        bool sessionShot = false;
        // Where the second half of a program shot began. The start of the shot stands in until a reading reaches it.
        struct Point { int weight = 0; uint64_t amount = 0; };
        Point halfway;
        int stopWeight = 0;
        int shotWeight = 0, shotCorrection = 0;
        uint16_t shotTarget = 0;
        enum class Plateau { Waiting, Stable, Invalid };
        Plateau plateau(uint32_t now);
        int maxOvershootTenths() const;
        Progress abortShot(diagnostics::ScaleAbort cause) const;
        std::optional<diagnostics::ScaleAbort> zeroFailure() const;
        Progress settleSession(uint32_t now);
        Progress progressTare(uint32_t now);
        Progress progressPour(Preset preset, uint64_t amount, uint32_t now);
        Learned learnedDose() const;
        bool saving() const;
        scale::Link link(uint32_t now) const;
        void update(scale::Sample reading);
        bool begin(int group, GroupHeadButtonEvent button, uint32_t now, const std::optional<WeightDose> &dose);
        void release(int group);
    };

private:
    Programming &reservation;
    const CorrectionSink corrections;
    ScaleAssignments assignments;
    std::optional<uint32_t> selectionSince;
    std::optional<uint32_t> searchedAt;
    std::optional<uint32_t> openedAt;
    bool editBlocked(bool busy) const;
    CommandResult saveSelection(const ScaleAssignments::Pair &next, bool busy, PreferenceHelper &preferences);
    std::array<Channel, groupCount> channels;
    unsigned channelIndex(int group) const;
    scale::Observation observe(int group, uint32_t now, bool enabled) const;
    // Program by weight teaches a dose key from one weighed shot. Saving waits for the weight to settle
    // and the result to reach flash.
    scale::Program session = scale::Program::Idle;
    uint32_t sessionAt = 0;
    uint32_t sessionOwner = 0;
    uint16_t teachingTarget = 0; // Tenths of a gram.
    Learned sessionResult{};

public:
    ScaleControl(Programming &reservation, CorrectionSink corrections);
    void loadSelection(PreferenceHelper &preferences);
    void recover(PreferenceHelper &preferences); // Call only when idle.
    // Loop task only. Pass busy for active operations, OTA and the pass that stops them.
    CommandResult setScaleSlot(scale::ClientSlot slot, std::optional<scale::Identity> identity,
                               bool busy, PreferenceHelper &preferences);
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
    // Connect the scale to show its weight, or keep it connected. Reserves nothing and ends by itself.
    void open();
    void close();
    // Reserve programming for the next dose key, or change the target of the armed session.
    // The owner tells apart who armed: a number chosen by the app, 0 for Home Assistant.
    CommandResult arm(uint16_t weight, uint32_t owner = 0);
    // Ends an armed or running session.
    CommandResult cancel();
    // Ends only a session that waits for its dose key, and with an owner only one it armed.
    void disarm(std::optional<uint32_t> owner = std::nullopt);
    scale::Program teachingState() const;
    scale::Activity activity(bool enabled) const;
    bool enabled() const;
    bool startsArmedSession(GroupHeadButtonEvent dose) const;
    Learned learned() const;
    void finishSession(bool saved);
    // False until the weight after the latest shot settles or that wait ends.
    bool settled() const;
    // Without a dose, only an armed session can start.
    bool begin(int group, GroupHeadButtonEvent button, uint32_t now, const std::optional<WeightDose> &dose);
    void release(int group);
    bool owns(int group) const;
};
