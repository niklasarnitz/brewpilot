#pragma once

#include "domain/CommandResult.h"
#include "storage/CleaningSettings.h"
#include "storage/StoredRecord.h"

// The automatic backflush program and its reminder interval.
class CleaningControl
{
    PreferenceHelper &preferences;
    cleaning::Settings current{};
    StoredRecord record{diagnostics::Setting::Backflush};

    CommandResult save(const cleaning::Settings &next);

public:
    explicit CleaningControl(PreferenceHelper &preferences);
    void load();
    void recover(); // Call only when idle.

    const cleaning::Settings &settings() const;
    RecordState storage() const;
    bool ready() const;
    // The mask selects cleaning::fields.
    CommandResult edit(uint8_t mask, const cleaning::Settings &values, bool busy);
    CommandResult repair(const cleaning::Settings &next, bool busy);
};
