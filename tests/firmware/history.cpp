#include "StateMachineFixture.h"
#include "ScaleOpening.h"
#include "Scenarios.h"
#include "storage/Diagnostics.h"
#include <esp_system.h>
#include <esp_timer.h>
#include <string_view>

namespace
{

shots::Record stored(uint32_t seq)
{
    const auto &blob = testBlobs.at(seq % 20 < 10 ? "SHOT0" + std::to_string(seq % 20) : "SHOT" + std::to_string(seq % 20));
    shots::StoredBytes bytes{};
    require(blob.size() == bytes.size(), "a shot record matches the complete stored format");
    std::copy(blob.begin(), blob.end(), bytes.begin());
    shots::Record record;
    require(shots::decodeStored(bytes, seq % 20, record), "the flash slot holds its own shot");
    return record;
}
} // namespace


void closureOrder()
{
    enum class Ending { Stable, LostDuringSettle, LostWhilePouring };
    for (int number : activeGroups)
    for (auto ending : {Ending::Stable, Ending::LostDuringSettle, Ending::LostWhilePouring})
    {
        StateMachineFixture m;
        m.history.load(m.preferences);
        auto &s = m.volumes.scale;
        m.volumes.dose.teach(scale::Program::Open, 0, false);
        m.volumes.dose.teach(scale::Program::Armed, 181, false);
        reportScale(s, {scale::Link::Ready, 50, millis()});
        const auto tick = [&](Event own, Event other) {
            m.tick(number == 1 ? own : other, number == 2 ? own : other, false, 0);
        };
        tick(Event::LEFT_SINGLE_ESPRESSO, Event::CONTINUOUS);
        const auto id = s.forGroup(number).tareRequest();
        const auto weigh = [&](int value, unsigned dt, Event other = Event::NONE) {
            testMillis += dt;
            reportScale(s, {scale::Link::Ready, value, millis(), id});
            tick(Event::NONE, other);
        };
        weigh(0, 0);
        weigh(0, 100);
        for (int i = 0; i < 10; ++i) weigh(100, 500);
        m.pulses(number, 8);
        if (ending == Ending::LostWhilePouring)
        {
            testMillis += 500;
            reportScale(s, interruptedReading(110, id));
            tick(Event::NONE, Event::NONE);
            require(shots::newest(m.history.entries()) == 1, "a lost scale records the abort on the closure pass");
        }
        else
            weigh(181, 500); // Close at 5.601 s.
        m.pulses(number, 3);
        weigh(181, 500, Event::CONTINUOUS); // Other group closes at 6.101 s.
        weigh(ending == Ending::LostDuringSettle ? -100 : 181, 500);
        weigh(181, 500);
        const auto &log = m.history.entries();
        const auto &shot = log.records[1];
        require(shot.group == number && shot.uptime == 5 && shot.pulses == 8 && shot.durationTenths == 55 &&
                    shot.outcome == uint8_t(ending == Ending::Stable ? shots::Outcome::Target : shots::Outcome::Aborted),
                "preserve cutoff order, pulses and time while waiting for the final outcome");
        if constexpr (GROUP_TWO_ACTIVE)
            require(log.records[2].group == 3 - number && log.records[2].uptime == 6,
                    "the later volumetric shot follows the earlier weighed shot regardless of panel order");
    }
}

namespace
{
void delayedJournalRecovery()
{
    using namespace diagnostics;
    StateMachineFixture m;
    journal.begin(m.preferences, ESP_RST_POWERON, "previous");
    journal.setBoot(12);
    journal.persist(m.preferences, true);
    testStorage["SHOT_EPOCH"] = 3;
    testFailReadKey = "DIAG";
    journal.begin(m.preferences, ESP_RST_POWERON, "current");
    testFailReadKey.clear();
    m.history.load(m.preferences);
    require(!m.history.startShot() && testStorage.at("SHOT_EPOCH") == 3,
            "do not issue IDs before the previous journal can supply the boot number");
    testMillis += 5000;
    journal.persist(m.preferences, true);
    m.history.save(m.preferences);
    require(journal.entries().boot == 13 && journal.entries().events[0].at.boot == 13 &&
                testStorage.at("SHOT_EPOCH") == 13 && m.history.startShot() == (shots::Id(13) << 32) + 1,
            "a recovered journal and the first shot agree even when the journal was ahead");

    StateMachineFixture reverse;
    journal.begin(reverse.preferences, ESP_RST_POWERON, "previous");
    journal.setBoot(3);
    journal.record(Code::FlowSetup);
    journal.persist(reverse.preferences, true);
    testStorage["SHOT_EPOCH"] = 12;
    testFailReadKey = "DIAG";
    journal.begin(reverse.preferences, ESP_RST_POWERON, "current");
    testFailReadKey.clear();
    reverse.history.load(reverse.preferences);
    testMillis += 5000;
    journal.persist(reverse.preferences, true);
    Log disk{};
    require(reverse.preferences.readDiagnostics(disk) == PreferenceHelper::Read::Loaded && disk.boot == 4 &&
                disk.events[0].at.boot == 3 && disk.events[1].at.boot == 4 &&
                disk.totals[unsigned(Code::JournalUnreadable)].first.boot == 4,
            "journal recovery initially persists its own lower boot and fault stamp");
    reverse.history.save(reverse.preferences);
    const auto &total = journal.entries().totals[unsigned(Code::JournalUnreadable)];
    require(testStorage.at("SHOT_EPOCH") == 13 && journal.entries().boot == 13 &&
                journal.entries().events[1].at.boot == 13 && total.first.boot == 13 && total.last.boot == 13,
            "the higher shot epoch renumbers the recovered journal in memory");
    testMillis += 61000;
    journal.persist(reverse.preferences, true);
    require(reverse.preferences.readDiagnostics(disk) == PreferenceHelper::Read::Loaded && disk.boot == 13 &&
                disk.events[0].at.boot == 3 && disk.events[1].at.boot == 13 &&
                disk.totals[unsigned(Code::JournalUnreadable)].first.boot == 13 &&
                disk.totals[unsigned(Code::JournalUnreadable)].last.boot == 13,
            "the renumbered journal and fault stamps reach flash after batching");
    Journal reboot;
    reboot.begin(reverse.preferences, ESP_RST_POWERON, "reboot");
    require(reboot.entries().boot == 14 && reboot.entries().events[0].at.boot == 3 &&
                reboot.entries().events[1].at.boot == 13 && reboot.entries().totals[unsigned(Code::FlowSetup)].last.boot == 3 &&
                reboot.entries().totals[unsigned(Code::JournalUnreadable)].first.boot == 13 &&
                reboot.entries().totals[unsigned(Code::JournalUnreadable)].last.boot == 13,
            "reboot preserves the corrected historical stamps and advances the boot");
}

void failedInstallIsLoggedWithoutTotal()
{
    StateMachineFixture fixture;
    diagnostics::Journal reports;
    reports.begin(fixture.preferences, ESP_RST_POWERON, "current");
    const auto before = reports.entries();
    reports.record(diagnostics::Code::FirmwareInstall, 0, 4);
    const auto &log = reports.entries();
    require(log.size == before.size + 1 && log.events[log.size - 1].code == diagnostics::Code::FirmwareInstall &&
                log.events[log.size - 1].measurement == 4 &&
                !std::memcmp(&log.totals, &before.totals, sizeof(log.totals)),
            "a failed install is an event with its result and leaves the full totals alone");
}

void lastingHistoryFaultIsLoggedOnce()
{
    using namespace diagnostics;
    StateMachineFixture m;
    const auto count = [] { return journal.entries().totals[unsigned(Code::HistoryUnreadable)].count; };
    const auto reboot = [&] {
        testMillis += 61000;
        journal.persist(m.preferences, true);
        journal.begin(m.preferences, ESP_RST_POWERON, "test");
        ShotHistory history;
        history.load(m.preferences);
        require(history.storageFault() && journal.activeContexts(Code::HistoryUnreadable) == 1,
                "an unreadable slot stays an active fault on every boot");
    };
    journal.begin(m.preferences, ESP_RST_POWERON, "test");
    testStorage["SHOT_EPOCH"] = 1; // Its own fault would be logged on each boot.
    testFailReadKey = "SHOT04";
    for (int boot = 0; boot < 25; ++boot)
        reboot();
    require(count() == 1 && journal.entries().size == 1, "the same unreadable slot does not fill the journal boot by boot");
    testFailReadKey = "SHOT05";
    reboot();
    require(count() == 2 && journal.entries().events[1].measurement == (1 << 5), "a different unreadable slot is a new fault");
    testFailReadKey.clear();
    journal.lastingCondition(Code::HistoryUnreadable, 1, true, 1 << 5);
    require(count() == 3, "the same fault in another context is new");
    journal.lastingCondition(Code::HistoryUnreadable, 1, false, 0);
    journal.lastingCondition(Code::HistoryUnreadable, 1, true, 1 << 5);
    require(count() == 4, "a fault that clears and returns within one boot is recorded again");
}

void startupHistoryRecovery()
{
    using namespace diagnostics;
    StateMachineFixture m;
    journal.begin(m.preferences, ESP_RST_POWERON, "test");
    const auto &log = journal.entries();
    shots::Record shot;
    shot.group = 1;
    shot.flags = shots::ByWeight;
    shot.seq = 21;
    constexpr shots::Id previousId = 0x100000015;
    shot.id = previousId;
    testStorage["SHOT_EPOCH"] = 1;
    require(m.preferences.writeShot(1, shots::encodeStored(shot)), "seed a previous boot's newest slot");
    shot.id = 0;
    testStorage["BOOTS"] = 3;
    testFailOpen = true;
    m.history.load(m.preferences);
    require(log.size == 1 && log.events[0].code == Code::HistoryUnreadable && log.events[0].severity == Severity::Error &&
                journal.activeContexts(Code::HistoryUnreadable) == 1,
            "an unreadable history is an active storage error");
    testFailOpen = false;
    testMillis += 5000;
    m.handler.persist(m.preferences);
    require(shots::newest(m.history.entries()) == 21 && m.history.entries().records[1].id == previousId,
            "recovery restores the stored shots");
    require(journal.activeContexts(Code::HistoryUnreadable) == 0, "recovery clears the active error");
    const auto &total = log.totals[unsigned(Code::HistoryUnreadable)];
    require(testStorage.at("SHOT_EPOCH") == 4 && log.boot == 4 && log.events[0].at.boot == 4 &&
                total.first.boot == 4 && total.last.boot == 4,
            "shots and journal share one boot number above both older counters, including for earlier events of this boot");

    ShotHistory history;
    testFailOpen = true;
    history.load(m.preferences);
    history.submit(shot, true, millis(), 1800000000);
    history.commit({181, std::nullopt});
    require(!shots::newest(history.entries()), "no provisional IDs before loading the log");
    testMillis += 5000;
    history.save(m.preferences);
    require(!shots::newest(history.entries()), "an unavailable log stays queued across a failed retry");
    require(log.totals[unsigned(Code::HistoryUnreadable)].count == 2, "a retry does not duplicate the unreadable episode");
    history.submit(shot, true, millis());
    history.commit({362, std::nullopt});
    testFailOpen = false;
    testMillis += 4999;
    history.save(m.preferences);
    require(!shots::newest(history.entries()) && stored(21).seq == 21 && testStorage.at("SHOT_EPOCH") == 4,
            "startup retries respect the flash backoff");
    history.submit(shot, true, millis()); // Still settling when the startup read succeeds.
    history.abortSettlement(2);
    ++testMillis;
    history.save(m.preferences);
    require(shots::newest(history.entries()) == 23 && stored(21).seq == 21 &&
                stored(22).seq == 22 && stored(22).boot == 5 && stored(22).unixTime == 1800000000 &&
                stored(22).weight == 181 && history.entries().records[3].weight == 362,
            "recover the original log before assigning IDs, retaining each settled weight and cutoff time");
    history.commit({250, std::nullopt});
    history.save(m.preferences);
    history.save(m.preferences);
    require(shots::newest(history.entries()) == 24 && stored(23).weight == 362 && stored(24).weight == 250 && stored(24).outcome == uint8_t(shots::Outcome::Target) &&
                testStorage.at("SHOT_EPOCH") == 5 && testStorage.at("BOOTS") == 3,
            "recovery leaves the unsettled shot for the next commit");

    ShotHistory overlapping;
    overlapping.load(m.preferences);
    overlapping.submit(shot, true, millis());
    auto second = shot;
    second.group = 2;
    overlapping.submit(second, true, millis());
    const auto beforeFirst = shots::newest(overlapping.entries());
    overlapping.commit({std::nullopt, 271});
    require(shots::newest(overlapping.entries()) == beforeFirst, "the second weight may settle before the first without publishing");
    overlapping.abortSettlement(2);
    overlapping.abortSettlement(1);
    overlapping.commit({180, 500});
    require(shots::newest(overlapping.entries()) == beforeFirst + 2, "closing the first gap publishes both records");
    const auto &ended = overlapping.entries();
    const auto last = shots::newest(ended);
    require(ended.records[(last - 1) % shots::capacity].outcome == uint8_t(shots::Outcome::Aborted) &&
                ended.records[last % shots::capacity].outcome == uint8_t(shots::Outcome::Target) &&
                ended.records[last % shots::capacity].weight == 271,
            "a pending abort cannot change the weight or outcome of an already settled record");

    ShotHistory outage;
    testFailOpen = true;
    outage.load(m.preferences);
    for (unsigned i = 0; i < shots::capacity + 2; ++i)
    {
        shot.pulses = i;
        shot.flags = i >= shots::capacity ? shots::ByWeight : 0;
        outage.submit(shot, i >= shots::capacity, millis());
        if (i >= shots::capacity)
            outage.commit({int16_t(200 + i), std::nullopt});
    }
    testFailOpen = false;
    testMillis += 5000;
    const auto before = testBlobWrites;
    outage.save(m.preferences);
    require(shots::newest(outage.entries()) == 44 && stored(25).pulses == 2 &&
                testBlobWrites == before + 1, "recovery retains twenty shots but writes only the oldest on this pass");
    testFailWrite = true;
    outage.save(m.preferences);
    testFailWrite = false;
    require(testBlobWrites == before + 2, "a failed attempt uses up the idle pass");
    require(log.size == 4 && log.events[3].code == Code::HistoryWrite && log.events[3].context == 6 &&
                log.events[3].severity == Severity::Error && journal.activeContexts(Code::HistoryWrite) == (1u << 6),
            "a failed shot write latches an error on the affected slot");
    for (unsigned seq = 27; seq <= 44; ++seq)
    {
        outage.save(m.preferences);
        require(testBlobWrites == before + seq - 24 && stored(seq).seq == seq,
                "each idle pass drains one eligible shot in order across ring wrap");
    }
    testMillis += 5000;
    outage.save(m.preferences);
    outage.save(m.preferences);
    require(testBlobWrites == before + 21 && stored(26).seq == 26 && stored(43).weight == 220 && stored(44).weight == 221,
            "only the failed shot is retried and the final weight survives the backlog");
    require(log.totals[unsigned(Code::HistoryWrite)].count == 1 && journal.activeContexts(Code::HistoryWrite) == 0,
            "a successful retry clears the failed slot without recording a second error");

    const auto beforeUnreadable = testBlobs;
    ShotHistory missingNewest;
    testFailReadKey = "SHOT04";
    missingNewest.load(m.preferences);
    const unsigned boot = testStorage.at("SHOT_EPOCH");
    require(log.size == 5 && log.events[4].code == Code::HistoryUnreadable && log.events[4].measurement == (1 << 4),
            "an unreadable shot records the affected slot in the error mask");
    shot.id = missingNewest.startShot();
    require(shot.id > UINT32_MAX && missingNewest.entries().records[3].id != shot.id,
            "a bad summary cannot block or recycle the independently reserved live ID");
    missingNewest.submit(shot, true, millis());
    missingNewest.commit({310, std::nullopt});
    require(missingNewest.storageFault() && shots::newest(missingNewest.entries()) == 43,
            "keep readable history but never reuse the hidden seq 44");
    testMillis += 5000;
    missingNewest.save(m.preferences);
    require(testBlobs == beforeUnreadable && testStorage.at("SHOT_EPOCH") == boot,
            "a scan that still cannot read the newest slot does not write flash");
    testFailReadKey.clear();
    testStorage.erase("SHOT04");
    testBlobs.erase("SHOT04");
    testMillis += 5000;
    missingNewest.save(m.preferences);
    require(missingNewest.storageFault() && !testBlobs.count("SHOT04"),
            "a previously unreadable slot becoming absent does not authorize reuse");
    testStorage["SHOT04"] = beforeUnreadable.at("SHOT04").size();
    testBlobs["SHOT04"] = beforeUnreadable.at("SHOT04");
    testMillis += 5000;
    missingNewest.save(m.preferences);
    require(!missingNewest.storageFault() && stored(44).weight == 221 &&
                stored(45).weight == 310 && stored(45).id == shot.id && testStorage.at("SHOT_EPOCH") == boot && stored(45).boot == boot,
            "the complete scan releases the queued shot with its original ID and seq 45");

    testFailReadKey = "SHOT04";
    testFailWriteKey = "SHOT_EPOCH";
    ShotHistory dualFault;
    dualFault.load(m.preferences);
    testMillis += 5000;
    dualFault.save(m.preferences);
    require(!dualFault.startShot() && dualFault.entries().records[5].id == shot.id,
            "simultaneous failed epoch and slot retries leave readable history available");
    testFailReadKey.clear();
    testFailWriteKey.clear();
}

void shotEpochPowerCuts()
{
    for (const char *key : {"SHOT_EPOCH", "SHOT_EPOCH_SEEN"})
    for (auto cut : {PowerCut::BeforeCommit, PowerCut::AfterCommit})
    {
        StateMachineFixture m;
        const bool cuttingMarker = std::string_view(key) == "SHOT_EPOCH_SEEN";
        if (!cuttingMarker)
        {
            m.history.load(m.preferences);
            const auto startupBlobs = testBlobs;
            m.tick(Event::CONTINUOUS);
            require(m.handler.liveShot(1).id() == 0x100000001 && !shots::newest(m.history.entries()) && testBlobs == startupBlobs,
                    "the first live ID is reserved even when no history record exists");
        }
        testPowerCutKey = key;
        testPowerCut = cut;
        try
        {
            PreferenceHelper flash;
            ShotHistory interrupted;
            interrupted.load(flash);
            require(false, "the cut must reach its NVS write");
        }
        catch (PowerCut observed)
        {
            require(observed == cut, "cut at the requested commit boundary");
        }
        testPowerCutKey.clear();
        PreferenceHelper flash;
        ShotHistory reboot;
        reboot.load(flash);
        const shots::Id expectedEpoch = cuttingMarker || cut == PowerCut::BeforeCommit ? 2 : 3;
        require(reboot.startShot() == (expectedEpoch << 32 | 1) && !shots::newest(reboot.entries()),
                "boot after the cut skips every committed range even with no summaries");
    }
}

void shotEpochFailureAndRecovery()
{
    using diagnostics::Code;
    using diagnostics::journal;
    constexpr auto identity = uint32_t{1} << unsigned(diagnostics::Setting::ShotIdentity);
    StateMachineFixture m;
    testFailAckKey = "SHOT_EPOCH_SEEN";
    m.history.load(m.preferences);
    m.tick(Event::CONTINUOUS);
    require(m.state.groupOne.open() && m.handler.liveShot(1).id() == 0 && m.history.storageFault(),
            "an unconfirmed marker cannot release live IDs or block water");
    require((journal.activeContexts(Code::SettingsWrite) & identity) &&
                !(journal.activeContexts(Code::SettingsUnreadable) & identity),
            "an uncertain reservation reports a write fault");
    testFailOpen = true;
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    require(!shots::newest(m.history.entries()), "no summary with an unconfirmed ID leaves RAM");
    testFailAckKey.clear();
    testFailOpen = false;
    m.tick(Event::NONE, Event::NONE, false, 4999);
    require(!shots::newest(m.history.entries()), "an idle retry respects backoff after an open failure");
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(!m.history.storageFault() && stored(1).id == 0x200000001,
            "the queued summary receives an ID from a new confirmed epoch");

    testStorage.erase("SHOT_EPOCH");
    ShotHistory missing;
    missing.load(m.preferences);
    require(missing.storageFault() && !missing.startShot() && !testStorage.count("SHOT_EPOCH") &&
                missing.entries().records[1].id == 0x200000001,
            "a surviving marker prevents reuse of a lost epoch, without hiding readable history");
    require((journal.activeContexts(Code::SettingsUnreadable) & identity) &&
                !(journal.activeContexts(Code::SettingsWrite) & identity),
            "a lost epoch reports unreadable identity rather than a failed write");

    testStorage["SHOT_EPOCH"] = 2;
    for (const char *key : {"SHOT_EPOCH", "SHOT_EPOCH_SEEN"})
    {
        testBlobs[key] = "wrong type";
        ShotHistory wrongType;
        wrongType.load(m.preferences);
        require(!wrongType.startShot() && testBlobs.at(key) == "wrong type", "a wrong-type epoch or marker blocks reservation");
        testBlobs.erase(key);
        testFailReadKey = key;
        ShotHistory unavailable;
        unavailable.load(m.preferences);
        require(unavailable.storageFault() && !unavailable.startShot() && testStorage.at("SHOT_EPOCH") == 2 &&
                    (journal.activeContexts(Code::SettingsWrite) & identity) &&
                    !(journal.activeContexts(Code::SettingsUnreadable) & identity),
                "failed access to either epoch key is retryable and preserves the counter");
        testFailReadKey.clear();
        testBlobs[key] = "wrong type";
        ShotHistory corrupt;
        corrupt.load(m.preferences);
        require(corrupt.storageFault() && !corrupt.startShot() && testBlobs.at(key) == "wrong type" &&
                    (journal.activeContexts(Code::SettingsUnreadable) & identity) &&
                    !(journal.activeContexts(Code::SettingsWrite) & identity),
                "an epoch counter or marker with the wrong type is corrupt and never overwritten");
        testBlobs.erase(key);
    }
    for (uint32_t invalid : {1u, UINT32_MAX})
    {
        testStorage["SHOT_EPOCH"] = invalid;
        ShotHistory exhausted;
        exhausted.load(m.preferences);
        require(exhausted.storageFault() && !exhausted.startShot() && testStorage.at("SHOT_EPOCH") == invalid,
                "an invalid or exhausted counter never starts again at epoch one");
    }

    testStorage["SHOT_EPOCH"] = 2;
    testStorage["SHOT_EPOCH_SEEN"] = 9;
    ShotHistory corruptMarker;
    corruptMarker.load(m.preferences);
    require(!corruptMarker.startShot() && (journal.activeContexts(Code::SettingsUnreadable) & identity),
            "a malformed first-use marker blocks new IDs");
    testStorage["SHOT_EPOCH_SEEN"] = 1;

    testFailWriteKey = "SHOT_EPOCH";
    ShotHistory renewal;
    renewal.load(m.preferences);
    require(renewal.storageFault() && !renewal.startShot(), "an uncommitted reservation cannot release IDs");
    testFailWriteKey.clear();
    testMillis += 5000;
    renewal.save(m.preferences);
    for (uint32_t serial = 1; serial <= 0x10001; ++serial)
        require(renewal.startShot() == (0x300000000 | serial), "within a boot IDs advance without writing flash");
    require(testStorage.at("SHOT_EPOCH") == 3, "one boot keeps one number");
}

void shotEpochDamageWithoutHistory()
{
    StateMachineFixture m;
    testStorage["SHOT_EPOCH"] = 0;
    m.history.load(m.preferences);
    require(!m.history.startShot() && testStorage.at("SHOT_EPOCH") == 0,
            "an explicitly stored zero epoch is damage even without summaries or an epoch marker");
    testStorage.erase("SHOT_EPOCH");
    testStorage["SHOT_EPOCH_SEEN"] = 1;
    ShotHistory reboot;
    reboot.load(m.preferences);
    require(!reboot.startShot() && !testStorage.count("SHOT_EPOCH"),
            "the marker by itself fences off IDs even when no shot was stored");

    testStorage.erase("SHOT_EPOCH_SEEN");
    shots::Record old{};
    old.seq = 1;
    old.group = 1;
    const auto retired = shots::encode(old);
    testStorage["SHOT01"] = retired.size();
    testBlobs["SHOT01"].assign(retired.begin(), retired.end());
    testFailWriteKey = "SHOT01";
    ShotHistory undeletable;
    undeletable.load(m.preferences);
    testFailWriteKey.clear();
    require(undeletable.storageFault() && testBlobs.count("SHOT01"),
            "an invalid slot that cannot be deleted keeps blocking new slot writes");
    ShotHistory unsupported;
    unsupported.load(m.preferences);
    require(!testBlobs.count("SHOT01") && !unsupported.entries().records[1].seq,
            "a 30-byte slot from older firmware is deleted, not given a synthetic ID");
    old.id = unsupported.startShot();
    unsupported.submit(old, false, millis());
    unsupported.commit({});
    testMillis += 5000;
    unsupported.save(m.preferences);
    require(!unsupported.storageFault() && old.id && shots::newest(unsupported.entries()) == 1 && testBlobs.count("SHOT01"),
            "history records again after the invalid slot is gone");
}

void shotHistoryOtaProbation()
{
    StateMachineFixture m;
    shots::Record shot{};
    shot.group = 1;
    shot.seq = 1;
    shot.pulses = 73;
    shot.id = 0x100000001;
    const auto durable = shots::encodeStored(shot);
    testStorage["SHOT_EPOCH"] = 1;
    require(m.preferences.writeShot(1, durable), "seed the slot the queued history will wrap onto");
    shot.id = 0;
    m.history.load(m.preferences);
    for (unsigned i = 0; i < shots::capacity; ++i)
    {
        shot.pulses = uint16_t(i + 100);
        m.history.submit(shot, false, millis());
        m.handler.persist(m.preferences, false);
        require(shots::newest(m.history.entries()) == i + 2, "during OTA probation a finished shot is published in RAM");
    }
    const auto &slot = testBlobs.at("SHOT01");
    require(slot == std::string_view(reinterpret_cast<const char *>(durable.data()), durable.size()) &&
                stored(1).id == 0x100000001 && stored(1).pulses == 73,
            "before confirmation a rollback can still read the unchanged prior record and ID");
    require(!testBlobs.count("SHOT02") && !testBlobs.count("SHOT00") && shots::newest(m.history.entries()) == 21,
            "new slots stay in RAM, even when there was no prior record in the slot");
    for (unsigned i = 0; i < shots::capacity; ++i)
        m.handler.persist(m.preferences, true);
    require(testBlobs.at("SHOT01").size() == shots::StoredBytes{}.size() && stored(21).pulses == 119 &&
                stored(2).pulses == 100,
            "after confirmation idle saves flush the entire queued window as atomic records");
}

void liveShotWindows()
{
    StateMachineFixture m;
    m.history.load(m.preferences);
    const auto startupBlobs = testBlobs;
    const auto &one = m.handler.liveShot(1);
    require(!one.id() && !one.active() && !one.nextIndex(), "a boot starts with no live samples");
    m.pulses(1, 13); // Before the valve opens.
    m.tick(Event::CONTINUOUS);
    const auto firstId = one.id();
    require(firstId > UINT32_MAX && one.active() && one.nextIndex() == 1 && !one.at(0).pulses,
            "the applied opening assigns a live ID and a zero baseline");
    m.tick(Event::NONE, Event::CONTINUOUS, false, 249);
    require(one.nextIndex() == 1, "a sample cannot be taken before the cadence");
    m.pulses(1, 3);
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(one.nextIndex() == 2 && one.at(1).elapsedMs == 250 && one.at(1).pulses == 3 &&
                one.at(1).weight == shots::unknownWeight,
            "a flow sample uses group-relative time and pulses, without borrowing a weight");
    if constexpr (GROUP_TWO_ACTIVE)
    {
        const auto &two = m.handler.liveShot(2);
        const auto secondId = two.id();
        require(two.active() && secondId > UINT32_MAX && secondId != firstId && two.nextIndex() == 1,
                "the second group has its own ID and time base");
        m.pulses(2, 19);
        m.tick(Event::NONE, Event::CONTINUOUS, false, 5000);
        require(!two.active() && two.at(1).elapsedMs == 5001 && two.at(1).pulses == 19 && one.active() &&
                    one.at(2).pulses == 3 && m.history.entries().records[1].id == secondId && testBlobs == startupBlobs,
                "closing one group freezes its curve and queues its summary without touching flash during the other pour");
    }
    const auto before = one.nextIndex();
    for (unsigned i = 1; i <= shots::LiveShot::capacity + 3; ++i)
    {
        m.pulses(1, 2);
        m.tick(Event::NONE, Event::NONE, false, 250);
    }
    require(one.id() == firstId && one.firstIndex() == before + 3 &&
                one.nextIndex() - one.firstIndex() == shots::LiveShot::capacity && one.at(one.firstIndex()).pulses == 11,
            "a long pour keeps the newest bounded samples and signals the lost prefix");
    m.pulses(1, 5);
    const auto last = one.at(one.nextIndex() - 1);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 7);
    const auto &closing = one.at(one.nextIndex() - 1);
    require(!one.active() && one.id() == firstId && closing.elapsedMs == last.elapsedMs + 7 && closing.pulses == last.pulses + 5,
            "closure captures the last pulses even inside a sample interval");
    m.tick(); // Drain the second slot if both groups poured.
    const auto seq = GROUP_TWO_ACTIVE ? 2u : 1u;
    require(stored(seq).id == firstId && stored(seq).pulses == closing.pulses,
            "the summary retains the live ID and the final pulse count");

    m.tick(Event::CONTINUOUS);
    const auto shortId = one.id();
    m.tick(Event::CONTINUOUS, Event::NONE, false, 4999);
    require(shortId != firstId && one.nextIndex() == 2 && shots::newest(m.history.entries()) == seq,
            "the next shot resets the window, and closing below five seconds leaves no summary");
    ShotHistory reboot;
    reboot.load(m.preferences);
    require(reboot.entries().records[seq].id == firstId && reboot.startShot() > shortId,
            "restart reloads the committed ID and never reuses a live-only ID");
}

void repeatedClosuresDuringProgramming()
{
    if constexpr (!GROUP_TWO_ACTIVE)
        return;
    StateMachineFixture m;
    m.history.load(m.preferences);
    auto &control = m.volumes.scale;
    m.volumes.dose.teach(scale::Program::Open, 0, false);
    m.volumes.dose.teach(scale::Program::Armed, 181, false);
    reportScale(control, {scale::Link::Ready, 50, millis()});
    m.tick(Event::LEFT_SINGLE_ESPRESSO, Event::CONTINUOUS);
    const auto tare = control.forGroup(1).tareRequest();
    const auto weigh = [&](int value, unsigned elapsed, Event other = Event::NONE) {
        testMillis += elapsed;
        reportScale(control, {scale::Link::Ready, value, millis(), tare});
        m.tick(Event::NONE, other, false, 0);
    };
    weigh(0, 0);
    weigh(0, 100);
    for (int i = 0; i < 5; ++i)
        weigh(100, 1000);
    m.pulses(1, 9);
    m.pulses(2, 12);
    weigh(181, 100);
    weigh(181, 100, Event::CONTINUOUS); // Close during settlement.
    weigh(181, 100, Event::CONTINUOUS); // Reopen before the program can save.
    weigh(181, 1500);
    require(!control.settled() && m.state.groupTwo.open(), "the program waits for the second G2 drink");
    m.pulses(2, 24);
    weigh(181, 3500, Event::CONTINUOUS);
    m.tick();
    m.tick();
    require(shots::newest(m.history.entries()) == 3 && stored(1).group == 1 && stored(1).weight == 181 &&
                stored(2).group == 2 && stored(2).pulses == 12 && stored(2).weight == shots::unknownWeight &&
                stored(3).group == 2 && stored(3).pulses == 24 && stored(3).weight == shots::unknownWeight,
            "both G2 shots follow the program in cutoff order without borrowing its weight");
}

void interruptedLearningTimeline()
{
    for (const int group : activeGroups)
    for (const uint32_t duration : {17u, 4999u, 5000u})
    {
        StateMachineFixture m;
        m.history.load(m.preferences);
        testMillis = 899; // Tare opens at 999 ms. The 5-second shot closes just before 6 s.
        auto &scale = m.volumes.scale;
        require(m.volumes.dose.setTargets(DoseMode::Volumetric, {0, 0, 50, 0}) == CommandResult::Ok, "set an independent pulse dose");
        m.volumes.dose.teach(scale::Program::Open, 0, false);
        m.volumes.dose.teach(scale::Program::Armed, 181, false);
        const auto keys = [&](Event own, Event other = Event::NONE) {
            m.tick(group == 1 ? own : other, group == 2 ? own : other, false, 0);
        };
        reportScale(scale, {scale::Link::Ready, 500, millis()});
        keys(Event::LEFT_SINGLE_ESPRESSO);
        const auto tare = scale.forGroup(group).tareRequest();
        reportScale(scale, {scale::Link::Ready, 0, millis(), tare});
        keys(Event::NONE);
        testMillis += 100;
        reportScale(scale, {scale::Link::Ready, 0, millis(), tare});
        keys(Event::NONE, Event::RIGHT_SINGLE_ESPRESSO);
        const auto &live = m.handler.liveShot(group);
        const auto id = live.id();
        require(id && live.active(), "the valve opens and starts a shot after tare");

        testMillis += duration - 17;
        m.pulses(group, 2);
        reportScale(scale, {scale::Link::Ready, 137, millis(), tare});
        keys(Event::NONE);
        const auto &usage = m.handler.usageCounters().values();
        const auto &wear = usage.groups[group - 1];
        const auto valveMs = size_t(usage::Group::ValveMs), pulses = size_t(usage::Group::Pulses);
        const auto pumpMs = size_t(usage::Machine::PumpMs);
        const auto pumpBefore = usage.machine[pumpMs];
        m.pulses(group, 5);
        testMillis += 17;
        reportScale(scale, interruptedReading(137, tare));
        keys(Event::NONE);
        require(!testPins[group == 1 ? 4 : 2] && testPins[5] == GROUP_TWO_ACTIVE,
                "a lost scale closes just its own valve and preserves any other pump demand");
        m.pulses(group, 11);
        testMillis += 50;
        reportScale(scale, {scale::Link::Ready, 811, millis(), tare}); // A fresh reading after the reconnect.
        const bool closeOther = group == 2 && duration == 5000;
        keys(Event::NONE, closeOther ? Event::CONTINUOUS : Event::NONE);

        const auto closingIndex = live.nextIndex() - 1;
        const auto &closing = live.at(closingIndex);
        require(!live.active() && closing.elapsedMs == duration && closing.pulses == 7 && closing.weight == 137 &&
                    wear[valveMs] == duration && wear[pulses] == 7 &&
                    usage.machine[pumpMs] - pumpBefore == (GROUP_TWO_ACTIVE ? 67u : 17u),
                "keep the cutoff, excluding post-cutoff pulses and reconnected weight");
        const bool qualifies = duration == 5000;
        const auto &log = m.history.entries();
        const unsigned expectedShots = unsigned(qualifies) + unsigned(closeOther);
        require(shots::newest(log) == expectedShots && usage.sinceCleaning[group - 1] == unsigned(qualifies),
                "history and cleaning use the physical five-second threshold");
        if (qualifies)
        {
            const auto &shot = log.records[1];
            require(shot.id == id && shot.group == group && shot.uptime == 5 && shot.durationTenths == 50 &&
                        shot.pulses == 7 && shot.weight == 137 && shot.outcome == uint8_t(shots::Outcome::Aborted),
                    "the durable summary uses the closing uptime, duration, count and owned weight");
        }
        if (closeOther)
            require(log.records[2].group == 1 && log.records[2].uptime == 6 && log.records[2].weight == shots::unknownWeight,
                    "the aborted shot precedes the other group's STOP in history");
        if constexpr (GROUP_TWO_ACTIVE)
        {
            const auto &other = m.handler.liveShot(3 - group);
            require(other.active() != closeOther && other.at(other.nextIndex() - 1).weight == shots::unknownWeight &&
                        usage.groups[2 - group][valveMs] == duration + 50,
                    "the other group keeps its own wear, curve and pump demand without borrowing the shared weight");
        }

        keys(Event::CONTINUOUS);
        require(live.active() && live.id() != id && live.nextIndex() == 1 && live.at(0).weight == shots::unknownWeight,
                "a fresh manual pour can start on the next pass without the old cutoff or weight");
        m.pulses(group, 3);
        testMillis += 23;
        keys(Event::CONTINUOUS);
        require(!live.active() && live.at(1).elapsedMs == 23 && live.at(1).pulses == 3 &&
                    wear[valveMs] == duration + 23 && wear[pulses] == 10 && shots::newest(log) == expectedShots,
                "restart gets a clean baseline and consumes the old closing sample once");
        if (qualifies)
        {
            if (GROUP_TWO_ACTIVE && !closeOther) keys(Event::NONE, Event::CONTINUOUS);
            ShotHistory reboot;
            reboot.load(m.preferences);
            const auto &saved = reboot.entries().records[1];
            require(saved.id == id && saved.weight == 137 && saved.pulses == 7 && saved.durationTenths == 50,
                    "reloading flash keeps the original cutoff despite the subsequent pour");
        }
    }
}

void sharedScaleStopAndReclaim()
{
    if constexpr (!GROUP_TWO_ACTIVE) return;
    StateMachineFixture m;
    m.history.load(m.preferences);
    const auto tare = prepareScaleOpening(m, 1, false);
    m.handler.applyOutputs(m.actor);
    testMillis += 5100;
    auto &scale = m.volumes.scale;
    reportScale(scale, {scale::Link::Ready, 73, millis(), tare});
    m.tick(Event::CONTINUOUS, Event::LEFT_SINGLE_ESPRESSO, false, 0);
    const auto &first = m.handler.liveShot(1);
    require(!first.active() && first.at(first.nextIndex() - 1).weight == 73 && stored(1).weight == 73 &&
                scale.owns(2) && !m.handler.liveShot(2).nextIndex(),
            "STOP keeps the releasing group's weight even when the other group claims the scale on the same pass");
}
} // namespace

void shotHistoryRecords()
{
    closureOrder();
    interruptedLearningTimeline();
    sharedScaleStopAndReclaim();
    delayedJournalRecovery();
    startupHistoryRecovery();
    failedInstallIsLoggedWithoutTotal();
    lastingHistoryFaultIsLoggedOnce();
    shotEpochPowerCuts();
    shotEpochFailureAndRecovery();
    shotEpochDamageWithoutHistory();
    shotHistoryOtaProbation();
    liveShotWindows();
    repeatedClosuresDuringProgramming();
    StateMachineFixture m;
    auto &history = m.history;
    m.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 7, false);
    m.volumes.setup();
    history.load(m.preferences);
    require(testStorage.at("SHOT_EPOCH") == 1 && !testStorage.count("BOOTS"), "the first power-on is boot 1");

    // A dose that reaches its target after 6.04 s.
    const time_t before = time(nullptr);
    m.tick(Event::LEFT_SINGLE_ESPRESSO);
    m.tick(Event::NONE, Event::NONE, false, 6000);
    m.pulses(1, 7);
    m.tick(Event::NONE, Event::NONE, false, 40);
    auto record = stored(1);
    require(record.group == 1 && record.button == 0 && record.outcome == 0 && record.flags == 0 && record.durationTenths == 60 &&
                record.pulses == 7 && record.targetPulses == 7 && record.weight == shots::unknownWeight &&
                record.unixTime >= before && record.unixTime <= time(nullptr) && record.boot == 1 && record.uptime == 6,
            "a finished dose records its group, button, time, pulses and target");

    // Too short, backflush and STOP.
    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 4949);
    m.tick(Event::AUTO_BACKFLUSH);
    for (int i = 0; i < 20; ++i)
        m.tick(Event::NONE, Event::NONE, false, 5000);
    require(!m.state.groupOne.open() && shots::newest(history.entries()) == 1, "flushes and backflush are not shots");
    m.tick(Event::CONTINUOUS);
    m.pulses(1, 300);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    record = stored(2);
    require(record.button == 4 && record.outcome == 1 && record.durationTenths == 50 && record.pulses == 300 && !record.targetPulses,
            "STOP after 5 s records a stopped continuous shot");

    // Keypad learning is a shot flagged as programming, with no target.
    m.selectProgramming();
    m.tick(Event::RIGHT_DOUBLE_ESPRESSO);
    m.pulses(1, 40);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 8000);
    record = stored(3);
    require(record.button == 3 && record.flags == shots::Programming && !record.targetPulses && record.pulses == 40,
            "learning records a programming shot");

    // 22 more shots overwrite the oldest slots; the page returns the oldest after the cursor.
    for (int i = 0; i < 22; ++i)
    {
        m.tick(Event::CONTINUOUS);
        m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    }
    require(shots::newest(history.entries()) == 25 && stored(25).seq == 25 && stored(6).seq == 6, "the ring keeps 20 shots");

    // A reboot keeps readable records and leaves damaged or misplaced slots alone.
    testBlobs["SHOT07"] = testBlobs.at("SHOT08");
    testBlobs["SHOT09"].resize(12);
    testBlobs["SHOT10"] = std::string(shots::StoredBytes{}.size(), '\0'); // A zero sequence is not a shot.
    // Keep the summary bytes valid, but damage the ID without touching another slot.
    testBlobs["SHOT17"].resize(shots::recordSize + 1);
    std::fill_n(testBlobs["SHOT18"].begin() + shots::recordSize + 4, 4, '\0');
    std::fill_n(testBlobs["SHOT19"].begin() + shots::recordSize, 4, '\0');
    // Startup deletes the invalid slots and leaves the valid ones byte for byte.
    auto kept = testBlobs;
    for (const auto *key : {"SHOT07", "SHOT09", "SHOT10", "SHOT17", "SHOT18", "SHOT19"})
        kept.erase(key);
    PreferenceHelper rebootPreferences;
    ShotHistory reboot;
    reboot.load(rebootPreferences);
    const auto &log = reboot.entries();
    require(!reboot.storageFault() && testStorage.at("SHOT_EPOCH") == 2 &&
                shots::newest(log) == 25 && log.records[8].seq == 8 &&
                !log.records[7].seq && !log.records[9].seq && !log.records[10].seq &&
                !log.records[17].seq && !log.records[18].seq && !log.records[19].seq,
            "the log survives reboot without damaged slots, including invalid ID extensions");
    require(testBlobs == kept, "startup deletes invalid slots and never rewrites valid ones");
    // A failed flash write keeps the shot in RAM.
    testFailWrite = true;
    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    testFailWrite = false;
    require(shots::newest(history.entries()) == 26 && stored(6).seq == 6, "a failed write keeps the old flash slot");
    const auto attempts = testBlobWrites;
    testMillis += 4999;
    m.save();
    require(testBlobWrites == attempts, "an idle pass before the retry deadline does not hammer flash");
    ++testMillis;
    m.volumes.tea.setDuration(3000, false);
    m.tick(Event::NONE, Event::NONE, true);
    require(m.state.outputs().tea && testBlobWrites == attempts, "even an overdue retry waits for tea to stop");
    m.tick(Event::NONE, Event::NONE, true);
    require(stored(26).seq == 26 && testBlobWrites == attempts + 1, "an idle pass retries without a new shot");

    // So does a flash that cannot be opened at all.
    const auto slot7 = testBlobs.count("SHOT07");
    testFailOpen = true;
    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    testFailOpen = false;
    require(shots::newest(history.entries()) == 27 && history.entries().records[7].seq == 27 &&
                testBlobs.count("SHOT07") == slot7,
            "when flash cannot be opened the shot stays in the log in RAM only");
    testMillis += 5000;
    m.save();
    require(stored(27).seq == 27 && testBlobWrites == attempts + 2, "opening is retried without rewriting saved slots");

    // A wall clock before 2023-11-14 is not a date: shots then carry no time. The limit itself is not a date.
    const auto stamp = [&](time_t clock) {
        shots::Record record;
        record.group = 1;
        record.durationTenths = 100;
        history.submit(record, false, uint64_t(esp_timer_get_time() / 1000), clock);
        history.commit({});
        history.save(m.preferences);
        const auto &log = history.entries();
        return log.records[shots::newest(log) % shots::capacity].unixTime;
    };
    require(stamp(1700000000) == 0 && stamp(1700000001) == 1700000001 && stamp(86400) == 0 &&
                stamp(1800000000) == 1800000000,
            "only a clock after 1700000000 stamps shots with a time");
}

void flashWritesWaitForClosedValves()
{
    StateMachineFixture m;
    m.history.load(m.preferences);
    const auto before = testStorage;
    const auto startupBlobs = testBlobs;
    const auto startupWrites = testBlobWrites;
    auto &v = m.volumes;
    // A learned dose reserves the write. No competing result may displace it.
    v.queueLearnedDose(Preset::LeftDouble, 33);
    v.queueLearnedTea(4200);
    shots::Record shot;
    shot.group = 1;
    shot.durationTenths = 100;
    shot.pulses = 5;
    m.history.submit(shot, false, millis());
    m.tick(Event::CONTINUOUS);
    for (int pass = 0; pass < 2; ++pass)
    {
        m.save();
        require(testStorage == before && testBlobs == startupBlobs && testBlobWrites == startupWrites,
                "nothing is written to flash while a group valve is open");
    }
    require(shots::newest(m.history.entries()) == 1 && v.tea.duration() == 0,
            "the shot is in the log and the competing tea result is rejected");
    m.tick(Event::CONTINUOUS);
    require(testStoredDose(1) == 33 && !testStorage.count("T_M") && testBlobs.count("SHOT01") &&
                pulseTarget(v, Event::LEFT_DOUBLE_ESPRESSO) == 33,
            "all of it is written as soon as no valve is open");
    const auto written = testBlobWrites;
    m.save();
    require(testBlobWrites == written, "each write happens once");
    v.queueLearnedDose(Preset::LeftDouble, 44);
    testFailWrite = true;
    m.save();
    testFailWrite = false;
    m.save();
    require(testBlobWrites == written + 1 && testStoredDose(1) == 33 && pulseTarget(v, Event::LEFT_DOUBLE_ESPRESSO) == 33,
            "a failed dose write keeps the previous dose and is not retried");

    // The same through the machine: tea learning finishes while a group still pours.
    StateMachineFixture n;
    n.tick(Event::CONTINUOUS);
    n.tick(Event::NONE, Event::NONE, false, 2000, true);
    require(n.state.programming.keypad() == ProgrammingTarget::TEA, "tea programming is selected during the drink");
    n.tick(Event::NONE, Event::NONE, true);
    n.tick(Event::NONE, Event::NONE, true, 4100);
    require(n.state.programming.keypad() == ProgrammingTarget::NONE && n.state.groupValveOpen() &&
                !testStorage.count("T_M") && n.volumes.tea.duration() == 4100,
            "the learned tea duration waits for the group valve");
    n.tick(Event::CONTINUOUS);
    require(!n.state.groupValveOpen() && testStorage.at("T_M") == 4100,
            "it is written in the loop pass that closes the last group valve");
}
