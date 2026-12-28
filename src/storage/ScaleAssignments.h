#pragma once

#include "domain/Scale.h"
#include "storage/StoredRecord.h"
#include <optional>

// Which scales the groups use, as last confirmed in flash. Without a secondary, both groups share the primary.
class ScaleAssignments
{
public:
    struct Pair
    {
        std::optional<scale::Identity> primary, secondary;

        bool operator==(const Pair &other) const;
    };

    const Pair &current() const;
    bool ready() const;
    bool readDue() const;
    // Returns whether the pair changed.
    bool load(PreferenceHelper &preferences);
    // Call only when ready and with a valid pair. Without a primary, the record is removed. Returns whether it was saved.
    bool save(const Pair &next, PreferenceHelper &preferences);

private:
    Pair pair;
    StoredRecord record{diagnostics::Setting::Scale};
};
