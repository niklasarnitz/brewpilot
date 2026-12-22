#include "storage/StoredRecord.h"

using Read = PreferenceHelper::Read;

StoredRecord::StoredRecord(diagnostics::Setting setting) : setting(setting) {}

RecordState StoredRecord::state() const { return current; }
bool StoredRecord::ready() const { return current == RecordState::Ready; }
bool StoredRecord::readDue() const { return current == RecordState::Unavailable && retry.due(); }

void StoredRecord::loaded(Read result)
{
    if (result == Read::Unavailable)
        uncertain();
    else
        current = result == Read::Unreadable ? RecordState::Unreadable : RecordState::Ready;
    diagnostics::journal.condition(diagnostics::Code::SettingsUnreadable, uint8_t(setting), !ready());
}

void StoredRecord::uncertain()
{
    current = RecordState::Unavailable;
    retry.start();
}
