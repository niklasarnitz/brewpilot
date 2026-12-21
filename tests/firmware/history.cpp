#include "StateMachineFixture.h"
#include "RelayInterlock.h"
#include "Scenarios.h"
#include "storage/Diagnostics.h"
#include <esp_system.h>
#include <esp_timer.h>
#include <string_view>

namespace
{
template <size_t N>
uint16_t le16(const std::array<uint8_t, N> &status, unsigned offset) { return status[offset] | (status[offset + 1] << 8); }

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

void doseSettings()
{
    StateMachineFixture m;
    auto &v = m.volumes;
    auto status = [&] { return v.doseStatus(); };
    require(status() == doses::Status{1}, "a new machine reports no doses and no calibration");
    v.configureDoses({1, 0, 10, 0}, false);
    require(status()[1] == 0, "ID 0 is reserved and ignored");
    for (auto [command, size] : {std::pair{1u, 10u}, {2u, 4u}, {3u, 18u}})
        require(doses::requestSize(command) == size, "BLE write length matches the dose command");
    v.configureDoses({1, 4}, false);
    require(status()[2] == 3 && !testBlobs.count("DOSE_CFG"), "reject a completely blank dose set");

    // Home Assistant sets one dose while the other three are still unset, and leaves the app's acknowledgement alone.
    v.setDose(2, 250, false);
    require(le16(status(), 9) == 250 && testStoredDose(2) == 250 && !testStoredDose(0) &&
                status()[1] == 4 && status()[2] == 3,
            "a Home Assistant dose is stored without the other doses and preserves the BLE acknowledgement");

    v.configureDoses({1, 5, 0, 0, 0, 0, 0x10, 0x27, 0, 0}, false);
    require(status()[2] == 0 && doses::statusSize(status()) == 17 && testStoredDose(2) == 10000 &&
                !testStoredDose(0) && !testStoredDose(1) && !testStoredDose(3), "BLE can leave unused buttons blank");
    v.configureDoses({1, 6, 0, 0, 0, 0, 250, 0, 0, 0}, false);

    // Left single 10, left double 300, right single 9999, right double 0x1234.
    const doses::Request set{1, 7, 10, 0, 44, 1, 15, 39, 0x34, 0x12};
    const auto previous = testBlobs.at("DOSE_CFG");
    const auto before = testBlobWrites;
    v.configureDoses(set, true);
    require(status()[1] == 7 && status()[2] == 1 && testBlobWrites == before, "a busy machine keeps its doses");
    testFailWrite = true;
    v.configureDoses(set, false);
    testFailWrite = false;
    require(status()[2] == 2 && !le16(status(), 5) && !le16(status(), 7) && le16(status(), 9) == 250 &&
                !le16(status(), 11) && testBlobs.at("DOSE_CFG") == previous && testBlobWrites == before + 1,
            "a failed write preserves all four doses in RAM and flash");
    v.configureDoses(set, false);
    require(status()[1] == 7 && status()[2] == 0 && le16(status(), 5) == 10 && le16(status(), 7) == 300 &&
                le16(status(), 9) == 9999 && le16(status(), 11) == 0x1234,
            "doses are reported little endian in button order");
    require(testBlobWrites == before + 2 && testStoredDose(0) == 10 && testStoredDose(1) == 300 &&
                testStoredDose(2) == 9999 && testStoredDose(3) == 0x1234,
            "all four buttons commit in one write");
    v.configureDoses({1, 8, 10, 0, 44, 1, 0, 0, 0x34, 0x12}, false);
    require(status()[2] == 3 && le16(status(), 9) == 9999, "a blank cannot erase a saved dose");
    testFailWrite = true;
    v.configureDoses({1, 9, 10, 0, 44, 1, 15, 39, 0x34, 0x12}, false);
    testFailWrite = false;
    require(status()[2] == 0, "unchanged doses need no write");
    for (const doses::Request bad : {doses::Request{4, 10}, doses::Request{2, 11, 2, 1}, doses::Request{2, 12, 1, 0},
                                     doses::Request{2, 13, 1, 3}})
    {
        v.configureDoses(bad, false);
        require(status()[1] == bad[1] && status()[2] == 3 && status()[3] == 0, "reject unknown versions, commands and groups");
    }
    v.configureDoses({2, 14, 1, 2}, false);
    require(status()[2] == (machineConfig.groupTwoActive ? 0 : 3) &&
                status()[4] == (machineConfig.groupTwoActive ? 2 : 0),
            "only an installed group can be calibrated");
    if constexpr (!machineConfig.groupTwoActive)
    {
        v.configureDoses({2, 14, 1, 1}, false);
        require(status()[2] == 0 && status()[4] == 1, "arm the sole installed group before testing legacy cancel");
    }
    require(status()[3] == uint8_t(doses::Calibration::Armed) && v.scaleEnabled(), "calibration is armed before cancel");
    v.configureDoses({2, 15, 0, 0}, true);
    require(status()[2] == 0 && status()[3] == uint8_t(doses::Calibration::Idle) && status()[4] == 0 && !v.scaleEnabled(),
            "legacy group-zero cancel disarms calibration and releases the scale even while busy");
    v.configureDoses({2, 16, 1, 1}, true);
    require(status()[2] == 1 && status()[3] == 0, "arming waits for an idle machine");

    // Home Assistant changes one value; the request ID and result stay the app's.
    v.setDose(2, 250, false);
    require(status()[1] == 16 && le16(status(), 9) == 250 && le16(status(), 5) == 10 && testStoredDose(2) == 250,
            "a Home Assistant dose changes only its button");
    v.setDose(0, 20, true);
    require(status()[1] == 16 && le16(status(), 5) == 10 && testStoredDose(0) == 10,
            "Home Assistant cannot change doses on a busy machine");
    require(v.setDose(0, 10000, false) == 0 && testStoredDose(0) == 10000, "accept five-digit doses");
    testFailWrite = true;
    require(v.setDose(4, 20, false) == 3 && v.setDose(0, 0, false) == 3 && v.setDose(2, 250, false) == 0,
            "an unknown button or zero pulses are invalid; an unchanged dose needs no flash write");
    require(v.setDose(2, 260, false) == 2 && le16(status(), 9) == 250 && testStoredDose(2) == 250,
            "a failed flash write keeps the previous dose");
    testFailWrite = false;
    v.configureDoses({3, 17, 0xff, 0xff, 0xff, 0xff, 0, 0, 1, 0, 250, 0, 0, 0, 0x70, 0x11, 1, 0}, false);
    require(status()[2] == 0 && doses::statusSize(status()) == 25 && doses::pulses(status(), 0) == UINT32_MAX &&
                doses::pulses(status(), 1) == 65536 && doses::pulses(status(), 3) == 70000,
            "extended doses preserve both words and button order");
    PreferenceHelper rebootPreferences;
    VolumetricsHelper reboot{rebootPreferences};
    testStorage["FM_PPL_1"] = 70000;
    testStorage["FM_PPL_2"] = 1990;
    reboot.setup();
    require(reboot.getFlowMeterSetting(Event::RIGHT_DOUBLE_ESPRESSO) == 70000, "flash preserves 32-bit learned doses");
    require(le16(reboot.doseStatus(), 9) == 250 && le16(reboot.doseStatus(), 13) == 0 && le16(reboot.doseStatus(), 15) == 1990,
            "doses and calibrations survive a reboot; an impossible calibration loads as none");

    require(v.dose.setMode(DoseMode::BrewByWeight, true, false) == 0, "confirm the mode first");
    require(v.dose.setWeightTarget(3, 425, false) == 0, "Home Assistant sets a target in the active mode");
    const auto scale = v.scaleStatus();
    require(scale[2] == 0 && scale[3] == 1 && le16(scale, 12) == 425 && scale[6] == 0,
            "setting one target keeps the other buttons unset and leaves the BLE result alone");
    require(v.dose.setWeightTarget(0, 200, true) == 1 && v.scaleStatus() == scale,
            "a busy machine keeps its scale targets and BLE status");
    require(v.dose.setWeightTarget(4, 200, false) == 3 && v.scaleStatus() == scale,
            "an unknown target index changes nothing");
}

void closureOrder()
{
    enum class Ending { Stable, LostDuringSettle, LostBeforeRelay };
    for (int number : activeGroups)
    for (auto ending : {Ending::Stable, Ending::LostDuringSettle, Ending::LostBeforeRelay})
    {
        StateMachineFixture m;
        m.history.load(m.preferences);
        auto &s = m.volumes.scale;
        m.volumes.configureScale({2, 1, 1}, false);
        m.volumes.configureScale({2, 2, 2, 181}, false);
        s.update({scale::Link::Ready, 50, millis()});
        const auto tick = [&](Event own, Event other) {
            m.tick(number == 1 ? own : other, number == 2 ? own : other, false, 0);
        };
        tick(Event::LEFT_SINGLE_ESPRESSO, Event::CONTINUOUS);
        const auto id = s.tareRequest();
        const auto weigh = [&](int value, unsigned dt, Event other = Event::NONE) {
            testMillis += dt;
            s.update({scale::Link::Ready, value, millis(), id});
            tick(Event::NONE, other);
        };
        weigh(0, 0);
        weigh(0, 100);
        for (int i = 0; i < 10; ++i) weigh(100, 500);
        m.pulses(number, 8);
        if (ending == Ending::LostBeforeRelay)
        {
            testMillis += 500;
            s.update({scale::Link::Ready, 110, millis(), id});
            m.handler.handleState();
            ++scale::Sample::generation;
            m.handler.applyOutputs(m.actor);
            m.save();
            require(shots::newest(m.history.entries()) == 1, "a veto records the abort on the closure pass");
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
    require(m.handler.persist(m.preferences) && !m.handler.persist(m.preferences) &&
                shots::newest(m.history.entries()) == 21 && m.history.entries().records[1].id == previousId,
            "recovery alone refreshes BLE history exactly once");
    require(journal.activeContexts(Code::HistoryUnreadable) == 0, "recovery clears the active error");

    ShotHistory history;
    testFailOpen = true;
    history.load(m.preferences);
    history.submit(shot, true, millis(), 1800000000);
    require(!history.commit({181, std::nullopt}) && !shots::newest(history.entries()), "no provisional IDs before loading the log");
    testMillis += 5000;
    require(!history.save(m.preferences), "an unavailable log stays queued across a failed retry");
    require(log.totals[unsigned(Code::HistoryUnreadable)].count == 2, "a retry does not duplicate the unreadable episode");
    history.submit(shot, true, millis());
    history.commit({362, std::nullopt});
    testFailOpen = false;
    testMillis += 4999;
    require(!history.save(m.preferences) && stored(21).seq == 21 && testStorage.at("BOOTS") == 4,
            "startup retries respect the flash backoff");
    history.submit(shot, true, millis()); // Still settling when the startup read succeeds.
    history.abortSettlement(2);
    ++testMillis;
    require(history.save(m.preferences) && shots::newest(history.entries()) == 23 && stored(21).seq == 21 &&
                stored(22).seq == 22 && stored(22).boot == 5 && stored(22).unixTime == 1800000000 &&
                stored(22).weight == 181 && history.entries().records[3].weight == 362,
            "recover the original log before assigning IDs, retaining each settled weight and cutoff time");
    require(history.commit({250, std::nullopt}) && !history.save(m.preferences) && stored(23).weight == 362 &&
                !history.save(m.preferences) && stored(24).weight == 250 && stored(24).outcome == uint8_t(shots::Outcome::Target) &&
                testStorage.at("BOOTS") == 5,
            "recovery publishes once and leaves the unsettled shot for the next commit");

    ShotHistory overlapping;
    overlapping.load(m.preferences);
    overlapping.submit(shot, true, millis());
    auto second = shot;
    second.group = 2;
    overlapping.submit(second, true, millis());
    require(!overlapping.commit({std::nullopt, 271}), "the second weight may settle before the first without publishing");
    overlapping.abortSettlement(2);
    overlapping.abortSettlement(1);
    require(overlapping.commit({180, 500}), "closing the first gap publishes both records");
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
    require(outage.save(m.preferences) && shots::newest(outage.entries()) == 44 && stored(25).pulses == 2 &&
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
    const unsigned bootBefore = testStorage.at("BOOTS");
    ShotHistory missingNewest;
    testFailReadKey = "SHOT04";
    missingNewest.load(m.preferences);
    require(log.size == 5 && log.events[4].code == Code::HistoryUnreadable && log.events[4].measurement == (1 << 4),
            "an unreadable shot records the affected slot in the error mask");
    shot.id = missingNewest.startShot();
    require(shot.id > UINT32_MAX && missingNewest.entries().records[3].id != shot.id,
            "a bad summary cannot block or recycle the independently reserved live ID");
    missingNewest.submit(shot, true, millis());
    require(missingNewest.storageFault() && shots::newest(missingNewest.entries()) == 43 && !missingNewest.commit({310, std::nullopt}),
            "keep readable history but never reuse the hidden seq 44");
    testMillis += 5000;
    require(!missingNewest.save(m.preferences) && testBlobs == beforeUnreadable && testStorage.at("BOOTS") == bootBefore,
            "a scan that still cannot read the newest slot does not write flash");
    testFailReadKey.clear();
    testStorage.erase("SHOT04");
    testBlobs.erase("SHOT04");
    testMillis += 5000;
    require(!missingNewest.save(m.preferences) && missingNewest.storageFault() && !testBlobs.count("SHOT04"),
            "a previously unreadable slot becoming absent does not authorize reuse");
    testStorage["SHOT04"] = beforeUnreadable.at("SHOT04").size();
    testBlobs["SHOT04"] = beforeUnreadable.at("SHOT04");
    testMillis += 5000;
    require(missingNewest.save(m.preferences) && !missingNewest.storageFault() && stored(44).weight == 221 &&
                stored(45).weight == 310 && stored(45).id == shot.id && testStorage.at("BOOTS") == bootBefore + 1,
            "the complete scan releases the queued shot with its original ID and seq 45");

    testFailReadKey = "SHOT04";
    testFailWriteKey = "SHOT_EPOCH";
    ShotHistory dualFault;
    dualFault.load(m.preferences);
    testMillis += 5000;
    require(!dualFault.save(m.preferences) && !dualFault.startShot() && dualFault.entries().records[5].id == shot.id,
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
    for (uint32_t serial = 1; serial <= ShotHistory::shotsPerEpoch; ++serial)
        require(renewal.startShot() == (0x300000000 | serial), "within a range IDs advance without writing flash");
    require(!renewal.startShot() && testStorage.at("SHOT_EPOCH") == 3, "a busy loop cannot cross the reservation fence");
    renewal.save(m.preferences);
    require(renewal.startShot() == 0x400000001, "the next idle pass reserves another range");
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
    const auto before = testBlobs;
    ShotHistory unsupported;
    unsupported.load(m.preferences);
    unsupported.submit(old, false, millis());
    unsupported.commit({});
    testMillis += 5000;
    require(!unsupported.save(m.preferences) && unsupported.storageFault() && !unsupported.startShot() &&
                !shots::newest(unsupported.entries()) && testBlobs == before && !testStorage.count("SHOT_EPOCH"),
            "a 30-byte slot is never assigned a synthetic ID, overwritten, or treated as evidence of a fresh ID space");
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
        require(m.handler.persist(m.preferences, false), "during OTA probation a finished shot is published in RAM");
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
    unsigned length = 0;
    const auto page = shots::page(m.history.entries(), seq - 1, length);
    const auto legacy = shots::encode(stored(seq));
    require(length == 38 && page[0] == 1 && page[7] == 1 && std::equal(legacy.begin(), legacy.end(), page.begin() + 8),
            "legacy BLE still sends exactly the v1 header and 30-byte summary");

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
    m.volumes.configureScale({2, 50, 1}, false);
    m.volumes.configureScale({2, 52, 2, 181}, false);
    control.update({scale::Link::Ready, 50, millis()});
    m.tick(Event::LEFT_SINGLE_ESPRESSO, Event::CONTINUOUS);
    const auto tare = control.tareRequest();
    const auto weigh = [&](int value, unsigned elapsed, Event other = Event::NONE) {
        testMillis += elapsed;
        control.update({scale::Link::Ready, value, millis(), tare});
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

void guardedValveTimeline()
{
    for (const int group : activeGroups)
    for (const uint32_t duration : {17u, 4999u, 5000u})
    {
        StateMachineFixture m;
        m.history.load(m.preferences);
        testMillis = 899; // Tare opens at 999 ms. The 5-second shot closes just before 6 s.
        auto &scale = m.volumes.scale;
        require(m.volumes.dose.setTargets(DoseMode::Volumetric, {0, 0, 50, 0}) == 0, "set an independent pulse dose");
        m.volumes.configureScale({2, 50, 1}, false);
        m.volumes.configureScale({2, 52, 2, 181}, false);
        const auto keys = [&](Event own, Event other = Event::NONE) {
            m.tick(group == 1 ? own : other, group == 2 ? own : other, false, 0);
        };
        scale.update({scale::Link::Ready, 500, millis()});
        keys(Event::LEFT_SINGLE_ESPRESSO);
        const auto tare = scale.tareRequest();
        scale.update({scale::Link::Ready, 0, millis(), tare});
        keys(Event::NONE);
        testMillis += 100;
        scale.update({scale::Link::Ready, 0, millis(), tare});
        keys(Event::NONE, Event::RIGHT_SINGLE_ESPRESSO);
        const auto &live = m.handler.liveShot(group);
        const auto id = live.id();
        require(id && live.active(), "the guarded valve opens and starts a shot after tare");

        testMillis += duration - 17;
        m.pulses(group, 2);
        scale.update({scale::Link::Ready, 137, millis(), tare});
        keys(Event::NONE);
        const auto &usage = m.handler.usageCounters().values();
        const auto &wear = usage.groups[group - 1];
        const auto valveMs = size_t(usage::Group::ValveMs), pulses = size_t(usage::Group::Pulses);
        const auto pumpMs = size_t(usage::Machine::PumpMs);
        const auto pumpBefore = usage.machine[pumpMs];
        m.pulses(group, 5);
        testMillis += 17;
        m.actor.scaleLost();
        require(!testPins[group == 1 ? 4 : 2] && testPins[5] == GROUP_TWO_ACTIVE,
                "the callback closes just the guarded valve and preserves any other pump demand");
        m.pulses(group, 11);
        testMillis += 13;
        m.actor.scaleLost(); // Repeated loss must not replace the first closing sample.
        testMillis += 37;
        scale.update({scale::Link::Ready, 811, millis(), tare}); // A fresh reading from the new generation.
        const bool closeOther = group == 2 && duration == 5000;
        if (duration == 17)
        {
            m.handler.applyOutputs(m.actor); // The stale open frame must not reopen the valve.
            m.save();
        }
        else
            keys(Event::NONE, closeOther ? Event::CONTINUOUS : Event::NONE);

        const auto closingIndex = live.nextIndex() - 1;
        const auto &closing = live.at(closingIndex);
        require(!live.active() && closing.elapsedMs == duration && closing.pulses == 7 && closing.weight == 137 &&
                    wear[valveMs] == duration && wear[pulses] == 7 &&
                    usage.machine[pumpMs] - pumpBefore == (GROUP_TWO_ACTIVE ? 67u : 17u),
                "at +67 ms reconcile the first cutoff, excluding post-cutoff pulses and reconnected weight");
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
                    "the callback closure precedes the other group's STOP in history, even when both reconcile together");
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
    scale.update({scale::Link::Ready, 73, millis(), tare});
    m.tick(Event::CONTINUOUS, Event::LEFT_SINGLE_ESPRESSO, false, 0);
    const auto &first = m.handler.liveShot(1);
    require(!first.active() && first.at(first.nextIndex() - 1).weight == 73 && stored(1).weight == 73 &&
                scale.owns(2) && !m.handler.liveShot(2).nextIndex(),
            "STOP keeps the releasing group's weight even when the other group claims the scale on the same pass");
}
} // namespace

void shotHistory()
{
    closureOrder();
    guardedValveTimeline();
    sharedScaleStopAndReclaim();
    startupHistoryRecovery();
    shotEpochPowerCuts();
    shotEpochFailureAndRecovery();
    shotEpochDamageWithoutHistory();
    shotHistoryOtaProbation();
    liveShotWindows();
    repeatedClosuresDuringProgramming();
    StateMachineFixture m;
    auto &history = m.history;
    m.volumes.writeFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO, 7);
    m.volumes.setup();
    history.load(m.preferences);
    require(history.entries().boot == 1 && testStorage.at("BOOTS") == 1, "the first power-on is boot 1");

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
    unsigned length = 0;
    auto page = shots::page(history.entries(), 0, length);
    require(length == 8 + 8 * 30 && page[0] == 1 && page[1] == 1 && page[2] == 0 && page[3] == 25 && page[7] == 8 &&
                page[8] == 6 && page[8 + 7 * 30] == 13,
            "a page holds the header and the eight oldest stored shots");
    page = shots::page(history.entries(), 20, length);
    require(length == 8 + 5 * 30 && page[7] == 5 && page[8] == 21, "the cursor skips shots the app already has");
    page = shots::page(history.entries(), 25, length);
    require(length == 8 && page[7] == 0, "nothing after the newest shot");
    for (uint32_t beyond : {26u, 0xFFFFFFFFu})
    {
        page = shots::page(history.entries(), beyond, length);
        require(length == 8 && page[3] == 25 && page[7] == 0, "a cursor past the newest shot gets the header alone");
    }
    shots::Log single{};
    single.records[1].seq = 1;
    page = shots::page(single, 0xFFFFFFFF, length);
    require(length == 8 && page[7] == 0, "the highest cursor does not wrap around to the empty slot 0");
    single.records[UINT32_MAX % shots::capacity].seq = UINT32_MAX;
    page = shots::page(single, UINT32_MAX - 1, length);
    require(length == 38 && page[7] == 1 && page[8] == 0xff, "a page including the highest sequence terminates");
    page = shots::page(shots::Log{}, 0, length);
    require(length == 8 && page[3] == 0 && page[7] == 0, "an empty log reports no shots");

    // A reboot keeps readable records and leaves damaged or misplaced slots alone.
    testBlobs["SHOT07"] = testBlobs.at("SHOT08");
    testBlobs["SHOT09"].resize(12);
    testBlobs["SHOT10"] = std::string(shots::StoredBytes{}.size(), '\0'); // A zero sequence is not a shot.
    // Keep the summary bytes valid, but damage the ID without touching another slot.
    testBlobs["SHOT17"].resize(shots::recordSize + 1);
    std::fill_n(testBlobs["SHOT18"].begin() + shots::recordSize + 4, 4, '\0');
    std::fill_n(testBlobs["SHOT19"].begin() + shots::recordSize, 4, '\0');
    const auto beforeReboot = testBlobs;
    PreferenceHelper rebootPreferences;
    ShotHistory reboot;
    reboot.load(rebootPreferences);
    const auto &log = reboot.entries();
    require(reboot.storageFault() && log.boot == 2 && testStorage.at("BOOTS") == 1 &&
                shots::newest(log) == 25 && log.records[8].seq == 8 &&
                !log.records[7].seq && !log.records[9].seq && !log.records[10].seq &&
                !log.records[17].seq && !log.records[18].seq && !log.records[19].seq,
            "the log survives reboot without damaged slots, including invalid ID extensions");
    require(testBlobs == beforeReboot, "startup never rewrites damaged or valid history slots");
    unsigned gapLength = 0;
    const auto gapPage = shots::page(log, 5, gapLength);
    require(gapLength == 8 + 8 * 30 && gapPage[7] == 8 && gapPage[8] == 6 && gapPage[8 + 30] == 8 &&
                gapPage[8 + 60] == 11 && gapPage[8 + 7 * 30] == 16,
            "a page skips the numbers whose slots did not survive");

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
    m.volumes.writeTeaWaterSetting(3000);
    m.tick(Event::NONE, Event::NONE, true);
    require(m.state.outputs().tea && testBlobWrites == attempts, "even an overdue retry waits for tea to stop");
    m.tick(Event::NONE, Event::NONE, true);
    require(stored(26).seq == 26 && testBlobWrites == attempts + 1, "an idle pass retries without a new shot");

    // So does a flash that cannot be opened at all.
    const auto slot7 = testBlobs.at("SHOT07");
    testFailOpen = true;
    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    testFailOpen = false;
    require(shots::newest(history.entries()) == 27 && history.entries().records[7].seq == 27 &&
                testBlobs.at("SHOT07") == slot7,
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
    v.queueLearnedDose(Event::LEFT_DOUBLE_ESPRESSO, 33);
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
    require(shots::newest(m.history.entries()) == 1 && v.getTeaWaterSetting() == 0,
            "the shot is in the log and the competing tea result is rejected");
    m.tick(Event::CONTINUOUS);
    require(testStoredDose(1) == 33 && !testStorage.count("T_M") && testBlobs.count("SHOT01") &&
                v.doseStatus()[1] == 0 && v.getFlowMeterSetting(Event::LEFT_DOUBLE_ESPRESSO) == 33,
            "all of it is written as soon as no valve is open");
    const auto written = testBlobWrites;
    m.save();
    require(testBlobWrites == written, "each write happens once");
    v.queueLearnedDose(Event::LEFT_DOUBLE_ESPRESSO, 44);
    testFailWrite = true;
    m.save();
    testFailWrite = false;
    m.save();
    require(testBlobWrites == written + 1 && testStoredDose(1) == 33 && v.getFlowMeterSetting(Event::LEFT_DOUBLE_ESPRESSO) == 33,
            "a failed dose write keeps the previous dose and is not retried");

    // The same through the machine: tea learning finishes while a group still pours.
    StateMachineFixture n;
    n.tick(Event::CONTINUOUS);
    n.tick(Event::NONE, Event::NONE, false, 2000, true);
    require(n.state.programming.keypad() == ProgrammingTarget::TEA, "tea programming is selected during the drink");
    n.tick(Event::NONE, Event::NONE, true);
    n.tick(Event::NONE, Event::NONE, true, 4100);
    require(n.state.programming.keypad() == ProgrammingTarget::NONE && n.state.groupValveOpen() &&
                !testStorage.count("T_M") && n.volumes.getTeaWaterSetting() == 4100,
            "the learned tea duration waits for the group valve");
    n.tick(Event::CONTINUOUS);
    require(!n.state.groupValveOpen() && testStorage.at("T_M") == 4100,
            "it is written in the loop pass that closes the last group valve");
}
