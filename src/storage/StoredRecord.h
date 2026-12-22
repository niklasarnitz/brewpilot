#pragma once

#include "domain/RecordState.h"
#include "storage/Diagnostics.h"
#include "storage/PreferenceHelper.h"
#include "storage/RetryDelay.h"

// Whether one flash record can be trusted. An unavailable record is read again after a delay;
// an unreadable one stays until something replaces it.
class StoredRecord
{
    diagnostics::Setting setting;
    RecordState current = RecordState::Ready;
    RetryDelay retry;

public:
    explicit StoredRecord(diagnostics::Setting setting);
    RecordState state() const;
    bool ready() const;
    bool readDue() const;
    // After reading or replacing the record. A missing record is ready: its defaults apply.
    void loaded(PreferenceHelper::Read result);
    // A failed write may still have reached flash. Read it back before the next edit.
    void uncertain();
};
