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
    m.volumes.writeFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO, 5);
    m.volumes.writeFlowMeterSetting(Event::RIGHT_DOUBLE_ESPRESSO, 9);
    m.volumes.saveBackflushCycles(2, false);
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
                (journal.activeContexts(Code::SettingsWrite) & usageBit),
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
                !(journal.activeContexts(Code::SettingsWrite) & usageBit),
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
        auto &blob = testBlobs.at("USAGE");
        if (wrongVersion)
            blob[0] = 42;
        else
            blob.resize(9);
        const auto corrupt = blob;
        c.load(m.preferences);
        shortPour(m);
        require(!c.reset(1, Group::Continuous) && !c.reset(Machine::UptimeMs) && !c.resetGroup(1),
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
    const auto old = blob;
    const auto previousUptime = count(c, Machine::UptimeMs);

    // Reboot the usage owner with the old snapshot intact but Preferences unavailable.
    testFailOpen = true;
    testMillis = 1;
    c.load(m.preferences);
    for (unsigned i = 0; i < 10; ++i)
        shortPour(m);
    m.tick(Event::NONE, Event::NONE, false, 5000 - testMillis); // Retry while still unavailable.
    require(!c.reset(1, Group::Continuous) && !c.reset(Machine::UptimeMs) && !c.resetGroup(1),
            "partial totals do not accept scoped resets before their baseline is loaded");
    testFailOpen = false;
    m.tick(Event::CONTINUOUS, Event::NONE, false, 4999);
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(blob == old && count(c, 1, Group::Extractions) == 10,
            "the open pour defers the due reload and write");
    m.tick(Event::CONTINUOUS, Event::NONE, false, 22);
    usage::Counters reboot;
    reboot.load(m.preferences);
    require(count(c, 1, Group::Continuous) == 21 && count(reboot, 1, Group::Extractions) == 21 &&
                count(reboot, Machine::PumpMs) == 643 && count(reboot, Machine::UptimeMs) == previousUptime + 10022,
            "idle retry merges durable totals and new increments exactly once, then commits the due batch");
    require(c.resetGroup(1), "scoped resets resume after the baseline loads");
    c.resetAll();
    m.save();
    reboot.load(m.preferences);
    require(reboot.values().sinceCleaning == std::array<uint64_t, 2>{7, 19} && blob.substr(208) == old.substr(208),
            "usage writes and resets preserve both reserved cleaning counters");
}
