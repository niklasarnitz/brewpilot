#include "storage/StoredRecord.h"

using Read = PreferenceHelper::Read;

StoredRecord::StoredRecord(diagnostics::Setting setting) : setting(setting) {}

RecordState StoredRecord::state() const { return ready() ? RecordState::Ready : RecordState::Unavailable; }
bool StoredRecord::ready() const { return !retry.pending(); }
bool StoredRecord::readDue() const { return retry.due(); }

void StoredRecord::loaded(Read result)
{
    if (result == Read::Unavailable)
        uncertain();
    else
        retry.clear();
    diagnostics::journal.condition(diagnostics::Code::SettingsUnreadable, uint8_t(setting), !ready());
}

void StoredRecord::uncertain() { retry.start(); }
