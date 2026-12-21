#pragma once

#include "state/State.h"
#include <optional>
#include <string_view>

class PreferenceHelper;
class ScaleControl;

class DoseControl
{
public:
    enum Result : uint8_t { Ok, Busy, StorageError, Invalid };
    enum class StorageState : uint8_t { Loaded, Unreadable, Unavailable };

private:
    PreferenceHelper &preferences;
    const Programming &reservation;
    ScaleControl &scale;
    DoseSettings doses{};
    StorageState stored = StorageState::Loaded;
    uint32_t settingsLoadAttempt = 0;
    uint32_t revision = 0;
    bool correctionDirty = false;
    std::optional<uint32_t> correctionWriteAt;
    struct LearnedTarget { Preset preset; DoseMode mode; uint64_t value; };
    std::optional<LearnedTarget> learnedTarget;

    Result commit(DoseSettings next);
    bool editBlocked(bool busy) const;
    Result updateTarget(Preset preset, DoseMode mode, uint32_t value);
    Result saveLearnedTarget(Preset preset, DoseMode mode, uint64_t value);
    void applySettings(const DoseSettings &next);

public:
    DoseControl(PreferenceHelper &preferences, const Programming &reservation, ScaleControl &scale);
    const DoseSettings &settings() const;
    bool ready() const;
    StorageState storageState() const;
    DoseIntent intent() const;
    uint32_t editRevision() const;

    static bool validTargets(DoseMode mode, const DoseValues &targets);
    static void preserveCorrections(const DoseSettings &before, DoseSettings &next, bool repair);

    void load(); // The caller has opened preferences.
    void storageUnavailable();
    void recover(); // Call only when idle.
    // ScaleControl reports only eligible settled shots. Group is zero-based.
    void recordCorrection(unsigned group, Preset preset, int32_t settled, uint16_t cutoff);
    void persistCorrection(); // Call only when idle.

    Result setMode(DoseMode value, bool confirmed, bool busy);
    Result repair(const DoseSettings &next, bool confirmed, bool busy);
    Result setName(Preset preset, std::string_view name, bool busy);
    Result setTarget(Preset preset, DoseMode mode, uint32_t value, bool busy);
    Result clearTarget(Preset preset, bool busy);
    Result setTargets(DoseMode mode, const DoseValues &values, bool busy = false);
    // The keypad or teaching session owns the reservation until this write completes.
    void queueLearnedTarget(Preset preset, uint64_t value);
    std::optional<Result> persistLearnedTarget();
};
