#include "Scenarios.h"
#include "StateMachineFixture.h"

namespace
{
using usage::Group;

void pour(StateMachineFixture &m, uint32_t duration, int group = 1)
{
    const auto one = group == 1 ? Event::CONTINUOUS : Event::NONE;
    const auto two = group == 2 ? Event::CONTINUOUS : Event::NONE;
    m.tick(one, two);
    m.tick(one, two, false, duration);
}
} // namespace

void cleaningSettings()
{
    StateMachineFixture m;
    auto &v = m.volumes;
    auto &store = m.preferences;
    constexpr cleaning::Settings custom{8000, 123, 17, 12};
    constexpr cleaning::Settings newer{33, 240, 2, 0};
    const auto expect = [](const MachineSettings &volumes, const cleaning::Settings &expected) {
        const auto &actual = volumes.cleaning.settings();
        require(actual.pumpMs == expected.pumpMs && actual.pauseMs == expected.pauseMs &&
                    actual.cycles == expected.cycles && actual.reminderEvery == expected.reminderEvery,
                "cleaning settings must agree as a single record");
    };
    v.setup();
    expect(v, {});
    require(v.cleaning.storage() == RecordState::Ready && !testBlobs.count("CLEANING"), "a confirmed absent record uses defaults without saving");
    for (const auto invalid : {cleaning::Settings{0, 123, 17, 12}, {8000, 123, 0, 12}, {8000, 123, 256, 12}})
        require(v.cleaning.edit(15, invalid, false) == CommandResult::Invalid, "invalid pump time or cycle count does not save");
    require(v.cleaning.edit(15, custom, true) == CommandResult::Busy && !testBlobs.count("CLEANING"),
            "busy and invalid writes do not create a record");
    require(v.cleaning.edit(15, custom, false) == CommandResult::Ok, "firmware saves the complete set of changed fields");
    const auto original = testBlobs.at("CLEANING");
    const auto writes = testBlobWrites;
    require(v.cleaning.edit(15, custom, false) == CommandResult::Ok && testBlobWrites == writes, "unchanged values avoid a flash write");
    testFailAckKey = "CLEANING";
    require(v.cleaning.edit(15, newer, false) == CommandResult::StorageError && testBlobs.at("CLEANING") != original,
            "a replacement can reach flash without a successful acknowledgement");
    expect(v, custom);
    testFailAckKey.clear();
    require(v.cleaning.storage() == RecordState::Unavailable && v.cleaning.edit(4, custom, false) == CommandResult::StorageError,
            "an uncertain commit blocks edits against stale RAM siblings");
    testMillis += 5000;
    v.maintain();
    expect(v, newer);
    require(v.cleaning.edit(15, custom, false) == CommandResult::Ok && testBlobs.at("CLEANING") == original,
            "edits resume after reading the actual committed record");

    for (const auto cut : {PowerCut::BeforeCommit, PowerCut::AfterCommit})
    {
        testPowerCutKey = "CLEANING";
        testPowerCut = cut;
        bool interrupted = false;
        try { v.cleaning.edit(15, newer, false); }
        catch (PowerCut observed) { interrupted = observed == cut; }
        store.close();
        testPowerCutKey.clear();
        require(interrupted, "interrupt settings around the single atomic commit");
        MachineSettings reboot{store};
        reboot.setup();
        expect(reboot, cut == PowerCut::BeforeCommit ? custom : newer);
    }

    testBlobs.at("CLEANING") = original;
    MachineSettings reboot{store};
    testFailReadKey = "CLEANING"; // Namespace opens, but the key cannot be read.
    reboot.setup();
    expect(reboot, {});
    require(reboot.cleaning.storage() == RecordState::Unavailable && reboot.cleaning.edit(4, newer, false) == CommandResult::StorageError &&
                reboot.cleaning.repair(newer, false) == CommandResult::StorageError && testBlobs.at("CLEANING") == original,
            "an inaccessible blob permits neither edits nor repair");
    testMillis += 4999;
    reboot.maintain();
    expect(reboot, {});
    ++testMillis;
    testMissingBlobKey = "CLEANING"; // A typed miss also cannot establish absence when the key lookup fails.
    reboot.maintain(); // Still unavailable; wait another five seconds.
    require(reboot.cleaning.storage() == RecordState::Unavailable && testBlobs.at("CLEANING") == original,
            "a failed existence check does not make a typed miss authoritative");
    testMissingBlobKey.clear();
    testFailReadKey.clear();
    testMillis += 4999;
    reboot.maintain();
    expect(reboot, {});
    ++testMillis;
    reboot.maintain();
    expect(reboot, custom);
    require(reboot.cleaning.storage() == RecordState::Ready && reboot.cleaning.edit(4, newer, false) == CommandResult::Ok,
            "an edit merges with recovered settings");
    reboot.setup();
    expect(reboot, {8000, 123, 2, 12});
    require(reboot.cleaning.repair(newer, false) == CommandResult::Invalid, "repair cannot replace a readable record");

    for (auto damaged : {std::string(1, '\0'), original + '\0', std::string(4, '\0') + original.substr(4),
                         original.substr(0, 4) + std::string(4, '\0') + original.substr(8), std::string{}})
    {
        testBlobs["CLEANING"] = damaged;
        if (damaged.empty()) testBlobs.erase("CLEANING"); // The NVS key still exists, with scalar type.
        MachineSettings corrupt{store};
        corrupt.setup();
        expect(corrupt, {});
        const auto before = testBlobWrites;
        require(corrupt.cleaning.storage() == RecordState::Unreadable && corrupt.cleaning.edit(4, newer, false) == CommandResult::StorageError &&
                    corrupt.cleaning.repair(newer, true) == CommandResult::Busy && testBlobWrites == before,
                "corrupt settings never let a partial or busy write erase siblings");
        require(corrupt.cleaning.repair(newer, false) == CommandResult::Ok, "a complete replacement repairs the record");
        corrupt.setup();
        expect(corrupt, newer);
    }

    testBlobs.erase("CLEANING"); // A scalar under the same key can also look absent to a blob read.
    testMissingBlobKey = "CLEANING";
    v.setup();
    testMissingBlobKey.clear();
    require(v.cleaning.storage() == RecordState::Unreadable && !testBlobs.count("CLEANING"),
            "an existing wrong-type key is repairable and never treated as a fresh store");
    m.tick(Event::AUTO_BACKFLUSH);
    require(!m.state.groupOne.washing() && !m.state.outputs().pump(), "an unreadable recipe cannot start a wash");
}

void cleaningPausedRecovery()
{
    StateMachineFixture m;
    auto &v = m.volumes;
    require(m.preferences.writeCleaning({23, 10000, 7, 12}), "seed settings that differ from the defaults");
    testFailOpen = true;
    v.setup();
    m.handler.usageCounters().load(m.preferences);
    require(v.cleaning.settings().cycles == 5 && v.cleaning.storage() == RecordState::Unavailable,
            "default readback during a boot outage must not claim a successful load");

    m.tick(Event::AUTO_BACKFLUSH);
    require(!m.state.groupOne.washing() && !m.state.outputs().pump(), "a boot outage cannot start the fallback wash");
    testFailOpen = false;
    testFailReadKey = "USAGE"; // Settings recover while the counters are still unavailable.
    m.tick(Event::NONE, Event::NONE, false, 5000);
    testFailReadKey.clear();
    require(!m.state.groupOne.washing() && v.cleaning.storage() == RecordState::Ready && v.cleaning.settings().pumpMs == 23,
            "the idle retry loads the recipe without replaying the refused chord");

    m.tick(Event::AUTO_BACKFLUSH);
    require(m.state.groupOne.open(), "a fresh chord starts the recovered wash");
    m.tick(Event::NONE, Event::NONE, false, 23);
    m.tick(Event::NONE, Event::NONE, false, 5000);
    require(m.state.groupOne.washing() && !m.state.outputs().pump() &&
                !m.handler.cleaningStatus().countsReliable,
            "a pump-off pause still blocks the due counter read");
    require(v.cleaning.edit(4, {10000, 5000, 2, 100}, m.state.settingsBlockedByOperation()) == CommandResult::Busy,
            "the real pause busy gate rejects cleaning writes");

    m.tick(Event::CONTINUOUS);
    require(!m.state.groupOne.washing() && m.handler.cleaningStatus().countsReliable &&
                v.cleaning.settings().pumpMs == 23 && v.cleaning.settings().cycles == 7 && v.cleaning.storage() == RecordState::Ready,
            "the counter retry runs after STOP, and the refused edit never changes the recovered recipe");
}

void cleaningTiming()
{
    StateMachineFixture m;
    auto &c = m.handler.usageCounters();
    require(m.volumes.cleaning.edit(15, {UINT32_MAX, UINT32_MAX, 2, 100}, false) == CommandResult::Ok,
            "both phases accept the full millisecond range independently");
    m.tick(Event::AUTO_BACKFLUSH);
    m.tick(Event::NONE, Event::NONE, false, UINT32_MAX - 1);
    require(m.state.groupOne.open(), "maximum pump time has not elapsed yet");
    m.tick(Event::NONE, Event::NONE, false, 2);
    require(!m.state.groupOne.open() && m.state.groupOne.washing(), "pump deadline is crossed even past clock rollover");
    m.tick(Event::NONE, Event::NONE, false, UINT32_MAX - 1);
    require(!m.state.groupOne.open(), "maximum pause has not elapsed yet");
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(m.state.groupOne.open() && m.handler.snapshot().one.cycle == 2, "pause ends exactly at the maximum duration");
    m.tick(Event::CONTINUOUS, Event::NONE, false, UINT32_MAX);
    require(!m.state.groupOne.washing() && c.values().groups[0][size_t(Group::Backflushes)] == 0,
            "STOP wins even on the last cycle's deadline");

    require(m.volumes.cleaning.edit(15, {1, 0, UINT8_MAX, UINT32_MAX}, false) == CommandResult::Ok,
            "minimum wet interval, zero pause and maximum cycle and reminder values are representable");
    m.tick(Event::AUTO_BACKFLUSH);
    for (unsigned cycle = 1; cycle <= UINT8_MAX; ++cycle)
    {
        const auto frame = m.handler.snapshot();
        require(m.state.groupOne.open() && frame.one.cycle == cycle, "internal cycle telemetry never wraps early");
        require(telemetry::encode(frame, 0)[5] == cycle, "status reports every wash cycle");
        m.tick(Event::NONE, Event::NONE, false, 1);
        require(!m.state.groupOne.open(), "minimum pump time still applies an off frame between cycles");
        if (cycle < UINT8_MAX)
            m.tick(Event::NONE, Event::NONE, false, 0);
    }
    require(!m.state.groupOne.washing() && c.values().groups[0][size_t(Group::Backflushes)] == 1 &&
                m.handler.snapshot().one.cycle == 0, "cycle 255 completes once with no trailing pause");

    require(m.volumes.cleaning.edit(15, {11, 7, 2, 100}, false) == CommandResult::Ok, "configure a two-cycle wash");
    m.tick(Event::AUTO_BACKFLUSH);
    m.tick(Event::NONE, Event::NONE, false, 11);
    m.tick(Event::NONE, Event::NONE, false, 7);
    require(m.handler.snapshot().one.cycle == 2, "reach the second cycle");
    // Deliberately bypass the admission flag, as a future caller might.
    require(m.volumes.cleaning.edit(15, {1, 2, 1, 100}, false) == CommandResult::Ok, "replace settings mid-program");
    m.tick(Event::NONE, Event::NONE, false, 11);
    require(!m.state.groupOne.washing() && c.values().groups[0][size_t(Group::Backflushes)] == 2,
            "lowering the live cycle limit below the active cycle never extends the running wash");
}

void cleaningReminders()
{
    StateMachineFixture m;
    auto &c = m.handler.usageCounters();
    pour(m, 4999);
    require(m.handler.cleaningStatus().sinceCleaning[0] == 0, "4,999 ms does not qualify");
    for (int n = 0; n < 99; ++n)
        pour(m, 5000);
    auto status = m.handler.cleaningStatus();
    require(status.reminderEvery == 100 && status.sinceCleaning[0] == 99 && !status.reminder[0],
            "the first 99 qualifying pours do not raise a warning");
    pour(m, 5000);
    status = m.handler.cleaningStatus();
    require(status.sinceCleaning[0] == 100 && status.reminder[0] && !status.reminder[1],
            "only the dispensing group warns at its 100th qualifying pour");
    const auto durable = testBlobs.at("USAGE");
    require(m.volumes.cleaning.edit(15, {6, 4, 2, 0}, false) == CommandResult::Ok, "disable reminders");
    pour(m, 5000);
    status = m.handler.cleaningStatus();
    require(status.sinceCleaning[0] == 101 && !status.reminder[0], "disabling a warning preserves and still counts usage");
    require(m.volumes.cleaning.edit(8, {6, 4, 2, 1}, false) == CommandResult::Ok && m.handler.cleaningStatus().reminder[0],
            "lowering the threshold applies immediately to the existing count");
    m.tick(Event::AUTO_BACKFLUSH);
    m.tick(Event::NONE, Event::NONE, false, 6);
    require(!m.state.groupOne.open() && m.state.groupOne.washing(), "custom pump time ends in a pause");
    m.tick(Event::CONTINUOUS, Event::NONE, false, 4);
    require(!m.state.groupOne.washing() && m.handler.cleaningStatus().sinceCleaning[0] == 101 &&
                !c.values().groups[0][size_t(Group::Backflushes)] && testBlobs.at("USAGE") == durable,
            "STOP on the pause deadline cancels the wash without clearing or persisting a count");

    if constexpr (GROUP_TWO_ACTIVE)
    {
        m.tick(Event::AUTO_BACKFLUSH, Event::CONTINUOUS);
        require(m.handler.cleaningStatus().concurrentBrewing, "group one can wash while group two brews");
        m.tick(Event::NONE, Event::NONE, false, 6);
        require(m.handler.cleaningStatus().concurrentBrewing && !m.state.groupOne.open() && m.state.outputs().pump(),
                "the warning remains in the pause and brewing keeps the shared pump on");
        m.tick(Event::CONTINUOUS, Event::CONTINUOUS);
        m.tick(Event::CONTINUOUS, Event::AUTO_BACKFLUSH);
        require(m.handler.cleaningStatus().concurrentBrewing, "group two can wash while group one brews");
        m.tick(Event::CONTINUOUS, Event::CONTINUOUS);
        require(!m.handler.cleaningStatus().concurrentBrewing, "stopping both clears the concurrent warning");
    }

    require(c.reset(1, Group::Extractions) && c.resetGroup(1), "ordinary resets are still accepted");
    c.resetAll();
    require(m.handler.cleaningStatus().reminder[0], "ordinary counter resets leave the reminder active");
    if constexpr (GROUP_TWO_ACTIVE)
        pour(m, 6000, 2);
    require(!c.resetCleaning(activeGroups.back() + 1) && c.resetCleaning(1), "cleaning reset requires an installed group");
    m.save();
    usage::Counters reboot;
    reboot.load(m.preferences);
    require(reboot.values().sinceCleaning[0] == 0 && reboot.values().sinceCleaning[1] == GROUP_TWO_ACTIVE &&
                reboot.values().groups[1][size_t(Group::Extractions)] == GROUP_TWO_ACTIVE,
            "explicit cleaning reset persists without changing other groups or usage");
    require(m.handler.cleaningStatus().reminder == std::array<bool, 2>{false, GROUP_TWO_ACTIVE},
            "only group two warns after qualifying on its own and resetting group one");

    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS_HELD, Event::NONE, false, 5200);
    require(m.state.programming.keypad() == ProgrammingTarget::GROUP_ONE && !c.values().sinceCleaning[0],
            "a long programming-entry flush is not a qualifying beverage");
    m.tick(Event::LEFT_SINGLE_ESPRESSO);
    m.pulses(1, 7);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    require(c.values().sinceCleaning[0] == 1 && pulseTarget(m.volumes, Event::LEFT_SINGLE_ESPRESSO) == 7,
            "a dose-learning pour qualifies at the same boundary as an ordinary beverage");
    for (uint32_t elapsed : {4999u, 5000u})
    {
        m.tick(Event::LEFT_SINGLE_ESPRESSO);
        m.tick(Event::CONTINUOUS, Event::NONE, false, elapsed);
        require(c.values().sinceCleaning[0] == (elapsed == 4999 ? 1u : 2u), "stopped presets qualify at exactly five seconds");
    }
}

void cleaningLoadRetry()
{
    StateMachineFixture m;
    auto &c = m.handler.usageCounters();
    require(m.volumes.cleaning.edit(15, {100, 25, 1, 1}, false) == CommandResult::Ok, "configure one short cycle");
    usage::Record stored{1, {}};
    stored.totals.sinceCleaning = {7, 19};
    stored.totals.groups[0][size_t(Group::Extractions)] = 8;
    require(m.preferences.writeUsage(stored), "seed both physical slots before storage disappears");
    testFailOpen = true;
    c.load(m.preferences);
    require(!c.resetCleaning(1), "scoped reset must wait for storage recovery");
    pour(m, 5123);
    m.tick(Event::AUTO_BACKFLUSH);
    m.tick(Event::NONE, Event::NONE, false, 100);
    pour(m, 5300);
    require(c.values().sinceCleaning[0] == 1 && c.values().groups[0][size_t(Group::Backflushes)] == 1,
            "a completed wash during the outage clears only the earlier pours");
    testFailOpen = false;
    m.tick(Event::NONE, Event::NONE, false, 4999);
    usage::Counters reboot;
    reboot.load(m.preferences);
    require(reboot.values().sinceCleaning == stored.totals.sinceCleaning, "failed reloads stay five seconds apart");
    m.tick(Event::NONE, Event::NONE, false, 1);
    reboot.load(m.preferences);
    require(reboot.values().sinceCleaning == std::array<uint64_t, 2>{1, 19} &&
                reboot.values().groups[0][size_t(Group::Extractions)] == 10,
            "recovery merges ordinary usage and never resurrects the washed group's stale count");

    require(m.preferences.writeUsage(stored), "restore an asymmetric baseline");
    testFailOpen = true;
    c.load(m.preferences);
    c.resetAll();
    pour(m, 5555);
    testFailOpen = false;
    m.tick(Event::NONE, Event::NONE, false, 5000);
    reboot.load(m.preferences);
    require(reboot.values().sinceCleaning == std::array<uint64_t, 2>{8, 19} &&
                reboot.values().groups[0][size_t(Group::Extractions)] == 1,
            "an ordinary reset while offline still restores both cleaning baselines, plus new qualifying pours");

    testBlobs.at("USAGE")[0] = 42;
    testFailOpen = true;
    c.load(m.preferences);
    c.resetAll();
    testFailOpen = false;
    m.tick(Event::NONE, Event::NONE, false, 5000);
    reboot.load(m.preferences);
    require(testBlobs.at("USAGE")[0] == 1 && reboot.values().sinceCleaning[0] == 0,
            "an explicit full reset can repair a baseline later found unreadable without inventing cleaning counts");

    testBlobs.at("USAGE")[0] = 42;
    c.load(m.preferences);
    pour(m, 5000);
    const auto degraded = m.handler.cleaningStatus();
    require(!degraded.countsReliable && degraded.sinceCleaning[0] == 1 && degraded.reminder[0] && !c.resetCleaning(1) &&
                testBlobs.at("USAGE")[0] == 42, "an unreadable snapshot stays protected while RAM counts remain visible");
    c.resetAll();
    require(!m.handler.cleaningStatus().countsReliable, "authorized repair remains degraded until it saves");
    m.save();
    reboot.load(m.preferences);
    require(m.handler.cleaningStatus().countsReliable && reboot.values().sinceCleaning[0] == 1 &&
                reboot.values().groups[0][size_t(Group::Extractions)] == 0,
            "explicit full repair keeps qualifying RAM counts but clears ordinary usage");
}
