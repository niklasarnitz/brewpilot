#pragma once

#include "domain/CommandResult.h"
#include "storage/StoredRecord.h"

// How long the hot water valve stays open.
class TeaControl
{
    PreferenceHelper &preferences;
    uint32_t savedMs = 0;
    uint32_t learnedMs = 0; // Waits in RAM until all water outputs are off.
    StoredRecord record{diagnostics::Setting::Tea};

public:
    explicit TeaControl(PreferenceHelper &preferences);
    void load();
    void recover(); // Call only when idle.

    // Milliseconds, zero while unset. A learned duration applies before it is saved.
    uint32_t duration() const;
    CommandResult setDuration(uint32_t milliseconds, bool busy);
    void queueLearned(uint32_t milliseconds);
    bool learnedPending() const;
    void persistLearned();
};
