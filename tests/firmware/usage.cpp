#include "Scenarios.h"
#include "StateMachineFixture.h"
#include "storage/Diagnostics.h"

namespace
{
using usage::Group;
using usage::Machine;

uint64_t count(const usage::Counters &counters, int group, Group counter)
{
    return counters.values().groups[group - 1][size_t(counter)];
}

uint64_t count(const usage::Counters &counters, Machine counter)
{
    return counters.values().machine[size_t(counter)];
}

void shortPour(StateMachineFixture &m)
{
    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 31);
}
} // namespace

void usageDispensing()
{
    StateMachineFixture m;
    auto &c = m.handler.usageCounters();
    c.load(m.preferences);
    m.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 5, false);
    m.volumes.dose.setTarget(Preset(Event::RIGHT_DOUBLE_ESPRESSO), DoseMode::Volumetric, 9, false);
    m.volumes.editCleaning(4, {10000, 5000, 2, 100}, false);
    m.volumes.queueLearnedTea(500);
    m.save();

    // A 150 ms dose overlaps an 80 ms stopped dose on the second group.
    m.pulses(1, 11); // Closed valve: do not mistake old pulses for this dose.
    m.tick(Event::LEFT_SINGLE_ESPRESSO, Event::NONE, true);
    m.tick(Event::NONE, GROUP_TWO_ACTIVE ? Event::RIGHT_DOUBLE_ESPRESSO : Event::NONE, false, 40);
    m.pulses(1, 3);
    if constexpr (GROUP_TWO_ACTIVE)
        m.pulses(2, 4);
    m.tick(Event::NONE, Event::CONTINUOUS, true, 80);
    m.pulses(1, 2);
    m.tick(Event::NONE, Event::NONE, false, 30);
    require(count(c, 1, Group::LeftSingle) == 1 && count(c, 1, Group::Extractions) == 1 &&
                count(c, 1, Group::Interrupted) == 0 && count(c, 1, Group::Pulses) == 5 &&
                count(c, 1, Group::ValveMs) == 150 && count(c, Machine::PumpMs) == 150 &&
                count(c, Machine::Tea) == 1 && shots::newest(m.history.entries()) == 0,
            "short doses count independently of history, and tea and overlapping doses do not add pump time");
    if constexpr (GROUP_TWO_ACTIVE)
        require(count(c, 2, Group::RightDouble) == 1 && count(c, 2, Group::Interrupted) == 1 &&
                    count(c, 2, Group::Pulses) == 4 && count(c, 2, Group::ValveMs) == 80,
                "stopped dose belongs to its own group and duration");

    m.tick(Event::CONTINUOUS);
    m.pulses(1, 7);
    m.tick(Event::CONTINUOUS_HELD, Event::NONE, false, 2000);
    m.tick(Event::RIGHT_DOUBLE_ESPRESSO);
    m.pulses(1, 13);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 91);
    shortPour(m);
    m.tick(Event::LEFT_SINGLE_ESPRESSO);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 61);
    require(count(c, 1, Group::Continuous) == 1 && count(c, 1, Group::LeftSingle) == 2 &&
                count(c, 1, Group::RightDouble) == 1 && count(c, 1, Group::Extractions) == 4 &&
                count(c, 1, Group::Interrupted) == 1 && count(c, 1, Group::Pulses) == 25 &&
                count(c, 1, Group::ValveMs) == 2333 && count(c, Machine::PumpMs) == 2333 &&
                m.volumes.getFlowMeterSetting(Event::RIGHT_DOUBLE_ESPRESSO) == 13,
            "entry flush counts only wear; dose learning and ordinary Continuous stops count as successful pours");

    m.tick(Event::AUTO_BACKFLUSH);
    m.pulses(1, 19);
    m.tick(Event::NONE, Event::NONE, false, 10000);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 100);
    require(count(c, 1, Group::Backflushes) == 0, "canceling in the pause does not complete a backflush");
    m.tick(Event::AUTO_BACKFLUSH);
    m.pulses(1, 23);
    m.tick(Event::NONE, Event::NONE, false, 10000);
    m.pulses(1, 29); // Pause.
    m.tick(Event::NONE, Event::NONE, false, 5000);
    m.pulses(1, 31);
    m.tick(Event::NONE, Event::NONE, false, 10000);
    require(count(c, 1, Group::Backflushes) == 1 && count(c, 1, Group::Extractions) == 4 &&
                count(c, 1, Group::Pulses) == 98 && count(c, 1, Group::ValveMs) == 32333 &&
                count(c, Machine::PumpMs) == 32333,
            "wash cycles add wear only when open; only program completion increments backflushes");

    m.tick(); // Complete the wet probe conversion started on the wash closure pass.
    testProbe = 1200;
    m.tick(Event::NONE, Event::NONE, false, 2001);
    require(!m.state.outputs().fill, "probe must settle before the fill starts");
    m.tick(Event::CONTINUOUS); // Starts the fill and group together.
    require(m.state.outputs().fill, "dry probe starts a fill");
    m.tick(Event::CONTINUOUS, Event::NONE, false, 260);
    testProbe = 0;
    m.tick(Event::NONE, Event::NONE, false, 1741);
    m.tick(); // Enter overfill.
    m.tick(Event::NONE, Event::NONE, false, 2001);
    m.tick(); // End overfill.
    require(count(c, Machine::Fills) == 1 && count(c, Machine::FillMs) == 4102 &&
                count(c, Machine::PumpMs) == 36435 && count(c, Machine::UptimeMs) == testMillis,
            "boiler fill includes overfill and overlapping brew does not double-count the pump");
}

void usageBatchAndResets()
{
    StateMachineFixture m;
    auto &c = m.handler.usageCounters();
    c.load(m.preferences);
    for (int i = 0; i < 9; ++i)
        shortPour(m);
    require(!testStorage.count("USAGE"), "nine closed pours do not write usage");
    constexpr auto other = GROUP_TWO_ACTIVE ? Event::CONTINUOUS : Event::NONE;
    m.volumes.queueLearnedTea(1500);
    m.save();
    m.tick(Event::CONTINUOUS, other, true);
    m.tick(Event::CONTINUOUS);
    require(!testStorage.count("USAGE"), "the tenth pour queues the batch but active water keeps flash idle");
    m.tick(Event::NONE, other, true);
    require(testStorage.count("USAGE"), "the extraction batch saves on the first idle pass");
    usage::Counters reboot;
    reboot.load(m.preferences);
    require(count(reboot, 1, Group::Continuous) == 10 && count(reboot, 1, Group::Extractions) == 10 &&
                count(reboot, Machine::Tea) == 1 && count(reboot, Machine::PumpMs) == (GROUP_TWO_ACTIVE ? 379u : 329u),
            "reload the complete batch across both scopes");

    const int absent = activeGroups.back() + 1;
    require(!c.reset(absent, Group::Continuous) && !c.reset(1, Group::Count) &&
                !c.reset(Machine::Count) && !c.resetGroup(absent), "reject invalid reset scopes");
    require(c.reset(1, Group::Continuous), "reset the named button");
    m.save();
    reboot.load(m.preferences);
    require(count(reboot, 1, Group::Continuous) == 0 && count(reboot, 1, Group::Extractions) == 10 &&
                count(reboot, 1, Group::ValveMs) == 329 && count(reboot, Machine::Tea) == 1,
            "a button reset persists without reconciling parent or sibling totals");
    require(c.reset(Machine::Tea) && c.resetGroup(1), "reset tea and group one independently");
    m.save();
    reboot.load(m.preferences);
    require(reboot.values().groups[0] == decltype(reboot.values().groups){}[0] &&
                count(reboot, 2, Group::Extractions) == GROUP_TWO_ACTIVE &&
                count(reboot, Machine::Tea) == 0 && count(reboot, Machine::PumpMs) > 0,
            "group reset leaves other groups and machine wear alone");
    c.resetAll();
    m.save();
    reboot.load(m.preferences);
    const usage::Totals zero{};
    require(reboot.values().groups == zero.groups && reboot.values().machine == zero.machine,
            "machine reset persists all scopes together");

    const auto saved = testBlobs.at("USAGE");
    m.tick(Event::NONE, Event::NONE, false, 299999);
    require(testBlobs.at("USAGE") == saved, "uptime alone does not write before five minutes");
    m.tick(Event::CONTINUOUS, Event::NONE, false, 1);
    m.tick(Event::CONTINUOUS_HELD, Event::NONE, false, 2000);
    require(testBlobs.at("USAGE") == saved, "programming selection also defers due writes");
    m.tick(Event::CONTINUOUS);
    reboot.load(m.preferences);
    require(count(reboot, Machine::UptimeMs) == 302050 && count(reboot, Machine::PumpMs) == 2000 &&
                count(reboot, 1, Group::Extractions) == 0,
            "the five-minute uptime batch includes usage through the first idle pass, without counting the flush");
}

void usageRecovery()
{
    StateMachineFixture m;
    auto &c = m.handler.usageCounters();
    c.load(m.preferences);
    testMillis = UINT32_MAX - 30;
    m.tick(Event::CONTINUOUS, Event::NONE, false, 0);
    m.pulses(1, 17);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 70);
    usage::Counters reboot;
    reboot.load(m.preferences);
    require(count(reboot, Machine::UptimeMs) == uint64_t(UINT32_MAX) + 40 &&
                count(reboot, Machine::PumpMs) == 70 && count(reboot, 1, Group::ValveMs) == 70 &&
                count(reboot, 1, Group::Pulses) == 17,
            "clock rollover preserves uptime and active interval deltas through reboot");

    for (int i = 0; i < 9; ++i)
        shortPour(m);
    const auto old = testBlobs.at("USAGE");
    testFailWriteKey = "USAGE";
    shortPour(m);
    using diagnostics::Code;
    using diagnostics::journal;
    using diagnostics::Setting;
    constexpr auto usageBit = uint32_t{1} << uint8_t(Setting::Usage);
    require(testBlobs.at("USAGE") == old && count(c, 1, Group::Extractions) == 11 &&
                (journal.activeContexts(Code::SettingsWrite) & usageBit) && !m.handler.cleaningStatus().countsReliable,
            "exhausted flash preserves the old batch, buffers new usage and raises a storage fault");
    const unsigned attempts = testBlobWrites;
    shortPour(m); // An already-due batch keeps collecting while flash is exhausted.
    m.tick(Event::NONE, Event::NONE, false, 4999 - 81);
    require(attempts == testBlobWrites, "a write failure throttles retries");
    testFailWriteKey.clear();
    testFailOpen = true;
    m.tick(Event::NONE, Event::NONE, false, 1);
    reboot.load(m.preferences);
    testFailOpen = false;
    require(testBlobs.at("USAGE") == old && !count(reboot, 1, Group::Extractions), "an unreadable store cannot fabricate totals");
    m.tick(Event::NONE, Event::NONE, false, 5000);
    reboot.load(m.preferences);
    require(count(reboot, 1, Group::Extractions) == 12 && count(reboot, Machine::PumpMs) == 411 &&
                !(journal.activeContexts(Code::SettingsWrite) & usageBit) && m.handler.cleaningStatus().countsReliable,
            "retry writes the latest snapshot once and resolves the storage fault");

    for (const auto cut : {PowerCut::BeforeCommit, PowerCut::AfterCommit})
    {
        c.resetAll();
        testPowerCutKey = "USAGE";
        testPowerCut = cut;
        bool interrupted = false;
        try { m.save(); }
        catch (PowerCut observed) { interrupted = observed == cut; }
        m.preferences.close(); // A reboot drops the interrupted writer's open handle.
        testPowerCutKey.clear();
        require(interrupted, "interrupt the reset at the NVS commit boundary");
        reboot.load(m.preferences);
        const bool committed = cut == PowerCut::AfterCommit;
        require(count(reboot, 1, Group::Extractions) == (committed ? 0u : 12u) &&
                    count(reboot, Machine::PumpMs) == (committed ? 0u : 411u),
                "a power cut recovers either the complete previous batch or the complete reset");
    }
    for (bool wrongVersion : {true, false})
    {
        auto corrupt = testBlobs.at("USAGE");
        if (wrongVersion)
            corrupt[0] = 42;
        else
            corrupt.resize(9);
        testBlobs.at("USAGE") = corrupt;
        c.load(m.preferences);
        shortPour(m);
        require(!c.reset(1, Group::Continuous) && !c.reset(Machine::UptimeMs) && !c.resetGroup(1) && !c.resetCleaning(1),
                "unreadable storage rejects all scoped resets");
        m.tick(Event::NONE, Event::NONE, false, 300000);
        m.save();
        require(testBlobs.at("USAGE") == corrupt && count(c, 1, Group::Continuous) == 1 &&
                    count(c, 1, Group::Extractions) == 1 && count(c, Machine::UptimeMs) == testMillis,
                "corruption neither prevents manual water nor allows reset or periodic save to overwrite the record");
        c.resetAll();
        m.save();
        reboot.load(m.preferences);
        require(testBlobs.at("USAGE").size() == 224 && count(reboot, 1, Group::Extractions) == 0,
                "only resetting all usage replaces an unreadable snapshot");
    }
}

void usageLoadRetry()
{
    StateMachineFixture m;
    auto &c = m.handler.usageCounters();
    for (unsigned i = 0; i < 10; ++i)
        shortPour(m);
    auto &blob = testBlobs.at("USAGE");
    require(blob.size() == 224 && blob.substr(208) == std::string(16, '\0'),
            "v1 reserves two 64-bit cleaning counters in physical order");
    blob[208] = 7;
    blob[216] = 19;
    constexpr std::array<uint64_t, 2> cleaningCounts{7, 19};
    const auto previousUptime = count(c, Machine::UptimeMs);

    // Reboot with the old snapshot intact but the blob itself temporarily inaccessible.
    const auto baseline = blob;
    testFailOpen = true;
    testMillis = 1;
    c.load(m.preferences);
    testFailOpen = false;
    testFailReadKey = "USAGE";
    for (unsigned i = 0; i < 10; ++i)
        shortPour(m);
    m.tick(Event::NONE, Event::NONE, false, 5000 - testMillis); // Retry while still unavailable.
    require(!c.countsReliable() && !c.reset(1, Group::Continuous) && !c.reset(Machine::UptimeMs) &&
                !c.resetGroup(1) && !c.resetCleaning(1) && testBlobs.at("USAGE") == baseline,
            "another failed read keeps the original record and rejects every partial reset");
    testFailReadKey.clear();
    m.tick(Event::CONTINUOUS, Event::NONE, false, 4999);
    m.tick(Event::NONE, Event::NONE, false, 1);
    usage::Counters reboot;
    reboot.load(m.preferences);
    require(count(reboot, Machine::UptimeMs) == previousUptime && reboot.values().sinceCleaning == cleaningCounts &&
                count(c, 1, Group::Extractions) == 10,
            "the open pour defers the due reload and write");
    m.tick(Event::CONTINUOUS, Event::NONE, false, 22);
    reboot.load(m.preferences);
    require(count(c, 1, Group::Continuous) == 21 && count(reboot, 1, Group::Extractions) == 21 &&
                count(reboot, Machine::PumpMs) == 643 && count(reboot, Machine::UptimeMs) == previousUptime + 10022,
            "idle retry merges durable totals and new increments exactly once, then commits the due batch");
    require(c.resetGroup(1), "scoped resets resume after the baseline loads");
    c.resetAll();
    m.save();
    reboot.load(m.preferences);
    require(reboot.values().sinceCleaning == cleaningCounts, "usage writes and resets preserve both cleaning counters");

    for (const bool resetAll : {false, true})
    {
        testBlobs["USAGE"] = baseline;
        testFailReadKey = "USAGE";
        c.load(m.preferences);
        c.extraction(1, uint8_t(Group::Continuous), false, 5000);
        if constexpr (GROUP_TWO_ACTIVE)
            c.extraction(2, uint8_t(Group::Continuous), false, 5000);
        if (resetAll)
            c.resetAll();
        c.backflush(1);
        c.extraction(1, uint8_t(Group::Continuous), false, 5000);
        c.sample(5000, false, false, 61);
        c.persist(m.preferences, true);
        require(!c.countsReliable() && testBlobs.at("USAGE") == baseline,
                "a wash and even a full usage reset wait for the stored cleaning baseline while NVS is unavailable");
        testFailReadKey.clear();
        c.sample(10000, false, false, 37);
        c.persist(m.preferences, true);
        reboot.load(m.preferences);
        require(c.countsReliable() && count(reboot, 1, Group::Extractions) == (resetAll ? 1u : 12u) &&
                    count(reboot, 2, Group::Extractions) == (!resetAll && GROUP_TWO_ACTIVE ? 1u : 0u) &&
                    count(reboot, 1, Group::Backflushes) == 1 && count(reboot, Machine::PumpMs) == (resetAll ? 98u : 408u) &&
                    reboot.values().sinceCleaning == std::array<uint64_t, 2>{1, 19u + GROUP_TWO_ACTIVE},
                "recover untouched cleaning and post-wash counts, and discard only pre-reset usage when requested");
    }

    auto unsupported = baseline;
    unsupported[0] = 2;
    testBlobs["USAGE"] = unsupported;
    testFailReadKey = "USAGE";
    c.load(m.preferences);
    c.extraction(1, uint8_t(Group::Continuous), false, 5000);
    c.sample(5000, false, true, 43);
    testFailReadKey.clear();
    c.persist(m.preferences, true);
    c.sample(300000, false, false, 0);
    c.persist(m.preferences, true);
    require(!c.countsReliable() && !c.resetCleaning(1) && testBlobs.at("USAGE") == unsupported,
            "a retry that uncovers an unsupported snapshot cannot replace it or accept a partial reset");
    c.resetAll();
    testFailWriteKey = "USAGE";
    c.persist(m.preferences, true);
    require(!c.countsReliable() && testBlobs.at("USAGE") == unsupported,
            "authorizing a full repair does not make counts reliable until the replacement commits");
    testFailWriteKey.clear();
    c.sample(305000, false, false, 0);
    c.persist(m.preferences, true);
    reboot.load(m.preferences);
    require(c.countsReliable() && count(reboot, 1, Group::Extractions) == 0 && count(reboot, Machine::Tea) == 0 &&
                reboot.values().sinceCleaning == std::array<uint64_t, 2>{1, 0},
            "repair drops invalid durable data and keeps the qualifying cleaning count collected in RAM");

    testBlobs["USAGE"] = unsupported;
    testFailReadKey = "USAGE";
    c.load(m.preferences);
    c.resetAll();
    c.extraction(1, uint8_t(Group::Continuous), false, 5000);
    testFailReadKey.clear();
    c.sample(5000, false, false, 0);
    c.persist(m.preferences, true);
    reboot.load(m.preferences);
    require(c.countsReliable() && count(reboot, 1, Group::Extractions) == 1 &&
                reboot.values().sinceCleaning == std::array<uint64_t, 2>{1, 0},
            "a full reset authorized before the retry repairs a corrupt baseline and keeps post-reset activity");
}

void usageWeightOutcomes()
{
    StateMachineFixture m;
    auto &control = m.volumes.scale;
    const auto &c = m.handler.usageCounters();
    constexpr int group = activeGroups.back();
    constexpr auto button = Event::RIGHT_SINGLE_ESPRESSO;
    const auto &head = group == 1 ? m.state.groupOne : m.state.groupTwo;
    const auto key = [&](Event event, uint32_t elapsed = 50) {
        m.tick(group == 1 ? event : Event::NONE, group == 2 ? event : Event::NONE, false, elapsed);
    };
    const auto expect = [&](uint64_t beverages, uint64_t interrupted, const char *message) {
        require(count(c, group, Group::RightSingle) == beverages && count(c, group, Group::Extractions) == beverages &&
                    count(c, group, Group::Interrupted) == interrupted && !count(c, group, Group::Continuous), message);
    };
    m.enableWeight({10, 361, 240, 1000});
    uint32_t tare = 0;
    const auto reading = [&](int tenths) { control.update({scale::Link::Ready, tenths, millis(), tare}); };
    const auto startTare = [&] {
        reading(500);
        key(button);
        tare = control.forGroup(group).tareRequest();
        require(tare && !head.open(), "a weight preset never dispenses during tare");
    };
    const auto readyToOpen = [&](bool alongsideWash = false) {
        startTare();
        if (alongsideWash)
            require(m.state.groupOne.washing() && !m.handler.cleaningStatus().concurrentBrewing,
                    "taring next to an active wash is not concurrent brewing");
        reading(0);
        m.tick(Event::NONE, Event::NONE, false, 0);
        testMillis += 100;
        reading(0);
        m.handler.handleState();
        require(head.open(), "a fresh tare prepares the wet frame");
    };
    const auto open = [&](bool alongsideWash = false) {
        readyToOpen(alongsideWash);
        m.handler.applyOutputs(m.actor);
        const auto pin = group == 1 ? pins::RELAY_GROUP_ONE : pins::RELAY_GROUP_TWO;
        const auto inverted = group == 1 ? machineConfig.relayConfig.groupOneInverted : machineConfig.relayConfig.groupTwoInverted;
        require(testPins[pin] != inverted, "a valid weight pour opens the physical valve");
    };
    const auto dropScale = [&] {
        control.update({scale::Link::Scanning, 0, millis()});
        m.tick();
        require(!head.open(), "scale state abort closes water");
    };

    startTare();
    key(Event::CONTINUOUS);
    expect(0, 0, "STOP during tare counts no beverage or interruption");

    readyToOpen();
    m.actor.scaleLost(); // Invalidate between state transition and relay application.
    m.handler.applyOutputs(m.actor);
    require(!head.open() && !count(c, Machine::PumpMs), "an interlock before opening must leave the pump off");
    require(!count(c, group, Group::ValveMs) && !count(c, group, Group::Pulses) &&
                !m.handler.liveShot(group).nextIndex(),
            "same-pass opening denial creates neither a wet interval nor a closing curve sample");
    expect(0, 0, "an interlock before opening counts no beverage or interruption");

    if constexpr (GROUP_TWO_ACTIVE)
        m.tick(Event::AUTO_BACKFLUSH);
    open(GROUP_TWO_ACTIVE);
    require(m.handler.cleaningStatus().concurrentBrewing == GROUP_TWO_ACTIVE, "warning starts when the weight pour opens");
    testMillis += 4999;
    reading(240);
    m.tick(Event::NONE, Event::NONE, false, 0);
    require(!head.open() && !control.settled(), "target closes the valve before weight settles");
    expect(1, 0, "a weight preset counts once at target closure");
    require(!m.handler.cleaningStatus().concurrentBrewing && !c.values().sinceCleaning[group - 1],
            "weight tare does not make 4,999 ms qualify, and settlement does not sustain the brewing warning");
    dropScale();
    expect(1, 0, "loss during post-close settlement neither recounts nor interrupts a beverage");
    require(!c.values().sinceCleaning[group - 1], "time spent settling does not count toward dispensing");
    if constexpr (GROUP_TWO_ACTIVE)
        m.tick(Event::CONTINUOUS);

    open();
    key(Event::CONTINUOUS, 5000);
    expect(2, 1, "manual STOP interrupts an open weight preset");
    require(c.values().sinceCleaning[group - 1] == 1, "a weight preset stopped at exactly 5,000 ms qualifies");

    open();
    control.update({scale::Link::Scanning, 0, millis()});
    key(Event::NONE);
    expect(2, 1, "scale loss does not close or count an open weight preset");
    key(Event::CONTINUOUS);
    expect(3, 2, "STOP interrupts an offline weight preset once");

    open();
    m.actor.scaleLost();
    // Apply the current open frame without letting the scale state machine process the loss first.
    m.handler.applyOutputs(m.actor);
    require(head.open(), "the output interlock leaves an already-open ordinary preset alone");
    key(Event::CONTINUOUS);
    expect(4, 3, "only STOP closes and counts this offline preset");

    require(m.volumes.dose.setMode(DoseMode::Volumetric, true, false) == 0, "program a volumetric dose by weight");
    const auto learn = [&](unsigned pulses) {
        m.volumes.teach(scale::Program::Open, 0, false);
        m.volumes.teach(scale::Program::Armed, 181, false);
        open();
        m.pulses(group, pulses);
        reading(181);
        m.tick();
        require(!head.open() && control.forGroup(group).phase() == scale::Phase::Settling, "program-by-weight closes at its own target");
    };
    learn(13);
    expect(5, 3, "program-by-weight dispenses a beverage without an interruption");
    testMillis += 1500;
    reading(181);
    m.tick(Event::NONE, Event::NONE, false, 0);
    require(m.volumes.getFlowMeterSetting(button) == 13, "learn the dispensed pulses after weight settles");
    expect(5, 3, "saving learned pulses does not recount a beverage");
    learn(8);
    expect(6, 3, "the second learning pour counts before settlement");
    dropScale();
    require(!control.owns(group) && m.volumes.getFlowMeterSetting(button) == 13, "a lost scale invalidates the pending result");
    expect(6, 3, "loss during program-by-weight settlement neither recounts nor interrupts the closed pour");
    if constexpr (GROUP_TWO_ACTIVE)
        require(!count(c, 1, Group::Extractions), "weight usage belongs only to the dispensing group");
}

void usageConcurrentOperations()
{
    if constexpr (GROUP_TWO_ACTIVE)
    {
        StateMachineFixture m;
        auto &c = m.handler.usageCounters();
        const usage::Record baseline{1, {{}, {}, {8, 13}}};
        require(m.preferences.writeUsage(baseline), "seed different counters for overlapping washes");
        c.load(m.preferences);
        m.volumes.editCleaning(4, {10000, 5000, 1, 100}, false);
        m.tick(Event::AUTO_BACKFLUSH);
        require(!m.handler.cleaningStatus().concurrentBrewing, "washing alone is not concurrent brewing");
        m.tick(Event::NONE, Event::AUTO_BACKFLUSH, false, 200);
        require(m.state.groupOne.open() && m.state.groupTwo.open() && !m.handler.cleaningStatus().concurrentBrewing,
                "both groups can wash in parallel without a brewing warning");
        m.tick(Event::NONE, Event::NONE, false, 9800);
        require(count(c, 1, Group::Backflushes) == 1 && !count(c, 2, Group::Backflushes) &&
                    m.handler.cleaningStatus().sinceCleaning == std::array<uint64_t, 2>{0, 13},
                "the first completed wash increments and clears only its own counters");
        usage::Counters reboot;
        reboot.load(m.preferences);
        require(reboot.values().sinceCleaning == baseline.totals.sinceCleaning,
                "the first completion waits for both washes before writing flash");
        m.tick(Event::NONE, Event::NONE, false, 200);
        reboot.load(m.preferences);
        require(count(c, 2, Group::Backflushes) == 1 && !count(c, 1, Group::Extractions) && !count(c, 2, Group::Extractions) &&
                    count(c, 1, Group::ValveMs) == 10000 && count(c, 2, Group::ValveMs) == 10000 &&
                    count(c, Machine::PumpMs) == 10200 && reboot.values().sinceCleaning == std::array<uint64_t, 2>{},
                "overlapping washes share pump time and persist both completed clears when idle");
    }
    {
        StateMachineFixture m;
        auto &c = m.handler.usageCounters();
        m.tick(Event::NONE, Event::NONE, true);
        require(!count(c, Machine::Tea), "an unprogrammed tea key never starts water");
        m.tick(Event::NONE, Event::NONE, false, 50, true);
        m.tick(Event::NONE, Event::NONE, true);
        require(m.state.outputs().tea && count(c, Machine::Tea) == 1, "tea learning counts at valve opening");
        m.tick();
        m.tick(Event::NONE, Event::NONE, true);
        require(!m.state.outputs().tea && count(c, Machine::Tea) == 1 && !count(c, Machine::PumpMs),
                "closing and saving the learning pour do not recount tea or run the pump");

        shortPour(m);
        require(c.reset(Machine::Tea), "queue a baseline snapshot");
        m.save();
        const auto saved = testBlobs.at("USAGE");
        m.tick(Event::CONTINUOUS);
        require(c.reset(1, Group::Continuous) && !count(c, 1, Group::Continuous) && count(c, 1, Group::Extractions) == 1,
                "an open pour does not prevent an immediate scoped RAM reset");
        m.tick();
        require(testBlobs.at("USAGE") == saved, "the reset waits for idle before writing flash");
        m.tick(Event::CONTINUOUS);
        usage::Counters reboot;
        reboot.load(m.preferences);
        require(count(reboot, 1, Group::Continuous) == 1 && count(reboot, 1, Group::Extractions) == 2,
                "the closing pour counts after the reset and persists in the same idle snapshot");
    }
    {
        StateMachineFixture m;
        const auto &c = m.handler.usageCounters();
        m.state.updatingFirmware = true;
        testProbe = 1200;
        m.tick(Event::NONE, Event::NONE, false, 299950);
        m.tick();
        require(m.state.outputs().fill && count(c, Machine::Fills) == 1 && !testBlobs.count("USAGE"),
                "fill starts and counts during update, but due usage cannot write");
        testProbe = 0;
        for (int i = 0; i < 2; ++i)
        {
            m.tick(Event::NONE, Event::NONE, false, 2001);
            m.tick();
        }
        require(!m.state.outputs().fill && !testBlobs.count("USAGE"), "ending the fill does not end update's write block");
        m.state.updatingFirmware = false;
        m.tick();
        usage::Counters reboot;
        reboot.load(m.preferences);
        require(count(reboot, Machine::Fills) == 1 && count(reboot, Machine::FillMs) == 4102 &&
                    count(reboot, Machine::PumpMs) == 4102, "the next idle snapshot remembers the entire fill during update");
    }
}
