#pragma once

#include "state/State.h"
#include "storage/PreferenceHelper.h"
#include <optional>
#include <string_view>

class ScaleControl;

class DoseControl
{
    PreferenceHelper &preferences;
    const Programming &reservation;
    ScaleControl &scale;
    DoseSettings doses{};
    PreferenceHelper::Read settingsRead = PreferenceHelper::Read::Loaded;
    uint32_t settingsLoadAttempt = 0;
    uint32_t revision = 0;
    bool correctionDirty = false;
    std::optional<uint32_t> correctionWriteAt;

    uint8_t commit(DoseSettings next);
    void applySettings(const DoseSettings &next);

public:
    enum class StorageState : uint8_t { Loaded, Unreadable, Unavailable };
    DoseControl(PreferenceHelper &preferences, const Programming &reservation, ScaleControl &scale);
    const DoseSettings &settings() const;
    bool ready() const;
    StorageState storageState() const;
    DoseIntent intent() const;

    void load(); // The caller has opened preferences.
    void storageUnavailable();
    void recover(); // Call only when idle.
    // ScaleControl reports only eligible settled shots. Group and dose are zero-based.
    void recordCorrection(unsigned group, unsigned dose, int32_t settled, uint16_t cutoff);
    void persistCorrection(); // Call only when idle.

    // Legacy callers cannot confirm a mode change or a full repair.
    uint8_t setMode(DoseMode value, bool confirmed, bool busy);
    uint8_t repair(const DoseSettings &next, bool confirmed, bool busy);
    uint8_t setName(unsigned index, std::string_view name, bool busy);
    uint8_t setWeightTarget(unsigned index, uint16_t tenths, bool busy);
    // Values are already validated in the caller's units. Never write a different mode's targets.
    uint8_t setTargets(DoseMode mode, const DoseValues &values);
};
