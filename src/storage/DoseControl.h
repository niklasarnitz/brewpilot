#pragma once

#include "domain/CommandResult.h"
#include "state/ScaleControl.h"
#include "state/State.h"
#include "storage/StoredRecord.h"
#include <optional>
#include <string_view>

class DoseControl
{
    PreferenceHelper &preferences;
    const Programming &reservation;
    ScaleControl &scale;
    DoseSettings doses{};
    StoredRecord record{diagnostics::Setting::Doses};
    uint32_t revision = 0;
    bool correctionDirty = false;
    std::optional<uint32_t> correctionWriteAt;
    struct LearnedTarget { Preset preset; DoseMode mode; uint64_t value; WeighedDose weighed; };
    std::optional<LearnedTarget> learnedTarget;

    CommandResult commit(DoseSettings next);
    bool editBlocked(bool busy) const;
    CommandResult updateTarget(Preset preset, DoseMode mode, uint32_t value, const WeighedDose &weighed);
    CommandResult saveLearnedTarget(const LearnedTarget &learned);
    void applySettings(const DoseSettings &next);

public:
    DoseControl(PreferenceHelper &preferences, const Programming &reservation, ScaleControl &scale);
    const DoseSettings &settings() const;
    bool ready() const;
    RecordState storage() const;
    DoseIntent intent() const;
    uint32_t editRevision() const;
    // The target and learned correction for one shot. Group is zero-based.
    ScaleControl::WeightDose weightDose(unsigned group, Preset preset) const;

    void load();
    void recover(); // Call only when idle.
    // ScaleControl reports only eligible settled shots.
    void recordCorrection(const ScaleControl::Correction &correction);
    void persistCorrection(); // Call only when idle.

    CommandResult setMode(DoseMode value, bool busy);
    CommandResult repair(const DoseSettings &next, bool busy);
    CommandResult setName(Preset preset, std::string_view name, bool busy);
    CommandResult setTarget(Preset preset, DoseMode mode, uint32_t value, bool busy);
    CommandResult clearTarget(Preset preset, bool busy);
    CommandResult setTargets(DoseMode mode, const DoseValues &values, bool busy = false);
    // Open, arm or cancel programming a dose by weight.
    CommandResult teach(scale::Program program, uint16_t weight, bool busy);
    // The keypad or teaching session owns the reservation until this write completes.
    // A dose learned on the keypad has no weight and drops the one an earlier shot taught.
    void queueLearnedTarget(Preset preset, uint64_t value, const WeighedDose &weighed = {});
    std::optional<CommandResult> persistLearnedTarget();
};
